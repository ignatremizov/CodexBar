import Foundation

/// A fresh, identity-scoped read; a cached dashboard value is not permission to consume quota.
public struct NativeWarmupQuota: Sendable {
    public let binding: NativeWarmupBinding
    public let usage: UsageSnapshot
    public let sessionDisabled: Bool
    public let weeklyUnstarted: Bool
    public let sessionUnstarted: Bool
    public let separateArgonPresent: Bool

    public init(
        binding: NativeWarmupBinding,
        usage: UsageSnapshot,
        sessionDisabled: Bool = false,
        weeklyUnstarted: Bool = false,
        sessionUnstarted: Bool = false,
        separateArgonPresent: Bool = true)
    {
        self.binding = binding
        self.usage = usage
        self.sessionDisabled = sessionDisabled
        self.weeklyUnstarted = weeklyUnstarted
        self.sessionUnstarted = sessionUnstarted
        self.separateArgonPresent = separateArgonPresent
    }

    public init(binding: NativeWarmupBinding, quota: CodexNamedQuota) {
        self.init(binding: binding, usage: UsageSnapshot(
            primary: quota.session,
            secondary: quota.weekly,
            extraRateWindows: quota.extra,
            updatedAt: quota.fetchedAt))
    }

    public var windows: [RateWindow] {
        [self.usage.primary, self.usage.secondary, self.usage.tertiary].compactMap(\.self)
            + (self.usage.extraRateWindows ?? []).map(\.window)
    }

    public var weekly: RateWindow? {
        self.uniqueWindow(minutes: 10080)
    }

    public var session: RateWindow? {
        self.uniqueWindow(minutes: 300)
    }

    public func isFresh(at now: Date) -> Bool {
        let age = now.timeIntervalSince(self.usage.updatedAt)
        guard age >= 0, age <= 60, let weekly = self.weekly, !self.windows.isEmpty,
              !(self.usage.extraRateWindows ?? []).contains(where: { !$0.usageKnown })
        else { return false }
        if self.binding.provider == .antigravity, self.binding.pool.supportsDailySchedule {
            if self.session == nil {
                guard self.sessionDisabled, weekly.usedPercent.isFinite, weekly.usedPercent >= 100 else {
                    return false
                }
            }
        }
        return self.windows.allSatisfy { window in
            guard !window.isSyntheticPlaceholder, window.usedPercent.isFinite,
                  (0...100).contains(window.usedPercent),
                  let minutes = window.windowMinutes, minutes > 0
            else { return false }
            let isUnstarted = (minutes == 10080 && self.weeklyUnstarted) || (minutes == 300 && self.sessionUnstarted)
            if isUnstarted {
                return window.usedPercent == 0 && window.resetsAt == nil
            }
            guard let reset = window.resetsAt, reset.timeIntervalSince1970.isFinite,
                  reset.timeIntervalSince1970 > 0,
                  reset <= now.addingTimeInterval(Double(minutes) * 60 + 3600)
            else { return false }
            return true
        }
    }

    public func preflight(permit: NativeWarmupPermit, now: Date) -> NativeWarmupStatus? {
        guard self.binding == permit.binding else { return .quotaUnknown }
        if self.binding.pool == .geminiArgon, !self.separateArgonPresent { return .quotaUnknown }
        guard self.isFresh(at: now) else { return .quotaUnknown }
        if self.sessionDisabled || self.windows.contains(where: { $0.usedPercent >= 100 }) { return .skippedExhausted }
        if self.binding.provider == .codex || permit.occurrence.kind == .weekly {
            guard self.weekly?.usedPercent == 0 else { return .skippedActive }
        }
        if self.binding.provider == .antigravity, self.binding.pool.supportsDailySchedule,
           permit.occurrence.kind != .weekly
        {
            if let previous = permit.previousSessionReset, previous > now { return .skippedActive }
            guard let session = self.session, session.usedPercent == 0 else { return .skippedActive }
            if !self.sessionUnstarted {
                guard let reset = session.resetsAt,
                      abs(reset.timeIntervalSince(now) - NativeWarmupPolicy.session) <= 120
                else { return .skippedActive }
            }
        }
        return nil
    }

    public func verifies(permit: NativeWarmupPermit, sentAt: Date, now: Date) -> Bool {
        guard self.binding == permit.binding, self.isFresh(at: now),
              !self.sessionDisabled, !self.weeklyUnstarted, !self.sessionUnstarted,
              self.usage.updatedAt >= sentAt, let reset = self.weekly?.resetsAt, reset > now
        else { return false }
        if permit.occurrence.kind == .weekly, let baseline = permit.occurrence.reset,
           reset <= baseline.addingTimeInterval(NativeWarmupPolicy.grace) { return false }
        if self.binding.provider == .antigravity, self.binding.pool.supportsDailySchedule {
            guard let sessionReset = self.session?.resetsAt, sessionReset > now else { return false }
            if permit.occurrence.kind == .daily || permit.occurrence.kind == .followup {
                return abs(sessionReset.timeIntervalSince(sentAt) - NativeWarmupPolicy.session) <= 120
            }
        }
        return true
    }

    private func uniqueWindow(minutes: Int) -> RateWindow? {
        // Model-specific supplemental windows do not replace the account's primary session/weekly lanes.
        // They still participate in freshness/exhaustion checks above.
        let matches = [self.usage.primary, self.usage.secondary, self.usage.tertiary]
            .compactMap(\.self).filter { $0.windowMinutes == minutes }
        return matches.count == 1 ? matches.first : nil
    }
}

/// Native agy >= 1.1.11 zero-turn `/usage` contract, as used by the recovered Linux frontend.
/// No plugin summary, inferred quota, synthetic meter, or paid-credit fallback is accepted.
public enum NativeWarmupAntigravityQuotaParser {
    public static func parse(
        _ data: Data,
        binding: NativeWarmupBinding,
        now: Date) throws -> NativeWarmupQuota
    {
        guard binding.isValid, binding.provider == .antigravity, data.count <= 1_048_576,
              let root = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              root["error"] == nil,
              let report = try? JSONDecoder().decode(Report.self, from: data),
              report.status == "SUCCESS", report.num_turns == 0,
              report.command.name == "usage", report.command.data.groups.count <= 16
        else { throw NativeWarmupError.invalidQuota }
        let supportedIDs = [
            "gemini-weekly", "gemini-5h", "gemini-argon-wtu-weekly", "3p-weekly", "3p-5h",
        ]
        var buckets: [String: (window: RateWindow, unstarted: Bool)] = [:]
        var disabledIDs = Set<String>()
        var seen = Set<String>()
        for group in report.command.data.groups {
            guard group.buckets.count <= 32 else { throw NativeWarmupError.invalidQuota }
            for bucket in group.buckets {
                guard supportedIDs.contains(bucket.id) else { continue }
                guard seen.insert(bucket.id).inserted else { throw NativeWarmupError.invalidQuota }
                if bucket.disabled == true {
                    disabledIDs.insert(bucket.id)
                    continue
                }
                guard let fraction = bucket.remaining_fraction,
                      fraction.isFinite, (0...1).contains(fraction)
                else { continue }
                let reportedReset = bucket.reset_time.flatMap { self.date($0) }
                // agy 1.5.18 reports epoch zero; agy 1.5.28+ omits reset_time on unstarted full windows.
                let unstarted = fraction == 1 && (
                    bucket.reset_time == nil || reportedReset?.timeIntervalSince1970 == 0)
                if !unstarted {
                    guard let reportedReset, reportedReset.timeIntervalSince1970 > 0 else { continue }
                }
                let reset = unstarted ? nil : reportedReset
                buckets[bucket.id] = (
                    RateWindow(
                        usedPercent: (1 - fraction) * 100,
                        windowMinutes: bucket.id.hasSuffix("weekly") ? 10080 : 300,
                        resetsAt: reset,
                        resetDescription: unstarted ? "Quota available · timer starts on use" : nil),
                    unstarted)
            }
        }
        let separateArgonPresent = seen.contains("gemini-argon-wtu-weekly")
        if binding.pool == .geminiArgon, !separateArgonPresent {
            // Standalone Argon bucket was merged into shared Gemini: return valid missing-pool marker
            // so weekly monitoring suspends the obsolete schedule instead of treating it as a failure.
            return NativeWarmupQuota(
                binding: binding,
                usage: UsageSnapshot(primary: nil, secondary: nil, updatedAt: now),
                separateArgonPresent: false)
        }
        let weeklyID = switch binding.pool {
        case .gemini: "gemini-weekly"
        case .geminiArgon: "gemini-argon-wtu-weekly"
        case .thirdParty: "3p-weekly"
        case .codex: ""
        }
        let sessionID = switch binding.pool {
        case .gemini: "gemini-5h"
        case .thirdParty: "3p-5h"
        case .geminiArgon, .codex: ""
        }
        let weekly = buckets[weeklyID]
        let session = buckets[sessionID]
        let sessionDisabled = !sessionID.isEmpty && disabledIDs.contains(sessionID)
        let quota = NativeWarmupQuota(
            binding: binding,
            usage: UsageSnapshot(
                primary: session?.window,
                secondary: weekly?.window,
                updatedAt: now),
            sessionDisabled: sessionDisabled,
            weeklyUnstarted: weekly?.unstarted ?? false,
            sessionUnstarted: session?.unstarted ?? false,
            separateArgonPresent: separateArgonPresent)
        guard quota.isFresh(at: now) else { throw NativeWarmupError.invalidQuota }
        return quota
    }

    static func date(_ text: String) -> Date? {
        let formatter = ISO8601DateFormatter()
        if let date = formatter.date(from: text) { return date }
        formatter.formatOptions = [.withInternetDateTime, .withFractionalSeconds]
        return formatter.date(from: text)
    }

    private struct Report: Decodable {
        let status: String
        let num_turns: Int
        let command: Command
    }

    private struct Command: Decodable {
        let name: String
        let data: Groups
    }

    private struct Groups: Decodable {
        let groups: [Group]
    }

    private struct Group: Decodable {
        let buckets: [Bucket]
    }

    private struct Bucket: Decodable {
        let id: String
        let disabled: Bool?
        let remaining_fraction: Double?
        let reset_time: String?
    }
}
