import CodexBarCore
import Foundation

/// Plan-to-color mapping matching Linux `Shared/Usage.js` (`codexPlanStyle`, light surface).
struct CodexPlanStyle: Equatable, Sendable {
    let label: String?
    let color: UInt32

    static let defaultInk: UInt32 = 0x203148

    init(plan: String?) {
        let key = (plan ?? "").trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        switch key {
        case "guest":
            self.label = "Guest"
            self.color = 0x58677A
        case "free":
            self.label = "Free"
            self.color = 0x58677A
        case "free_workspace":
            self.label = "Free workspace"
            self.color = 0x58677A
        case "go":
            self.label = "Go"
            self.color = 0x3C6094
        case "plus":
            self.label = "Plus"
            self.color = 0x3C6094
        case "pro":
            self.label = "Pro"
            self.color = 0x285A85
        case "promax", "pro_max":
            self.label = "Pro Max"
            self.color = 0x285A85
        case "prolite", "pro_lite":
            self.label = "Pro Lite"
            self.color = 0x285A85
        case "team":
            self.label = "Team"
            self.color = 0x326774
        case "business":
            self.label = "Business"
            self.color = 0x326774
        case "enterprise":
            self.label = "Enterprise"
            self.color = 0x326774
        case "education", "edu", "k12":
            self.label = "Education"
            self.color = 0x326774
        default:
            self.label = nil
            self.color = Self.defaultInk
        }
    }
}

struct NamedQuotaPopupWarmupControl: Equatable, Sendable {
    let pool: NativeWarmupPool
    let accountID: String?
    let isMorning: Bool
    let toggleLabel: String
    let isEnabled: Bool
    let isPaused: Bool
    let canPing: Bool
    let canToggle: Bool
    let pingHelp: String
    let toggleHelp: String
    let showsFollowup: Bool
    let followupLabel: String
    let followupEnabled: Bool
    let canToggleFollowup: Bool
    let followupHelp: String
}

struct NamedQuotaPopupAntigravityInput: Sendable {
    var snapshot: UsageSnapshot?
    var error: String?
    var refreshing = false
    var warmups: [NativeWarmupPool: NativeWarmupRecord] = [:]
    var warmupConfigured: [NativeWarmupPool: Bool] = [:]
    var warmupModels: [NativeWarmupPool: String] = [:]
    var warmupBusy = false
}

struct NamedQuotaAntigravityCard: Identifiable, Sendable {
    let id: String
    let title: String
    let pool: NativeWarmupPool?
    let isMorningWindow: Bool
    let remaining: Int?
    let barFillFraction: CGFloat?
    let valueText: String
    let valueHelp: String
    let note: String
    let paceLine: NamedQuotaPace.Line?
    let warmupLines: [String]
    let warmupControl: NamedQuotaPopupWarmupControl?
    let help: String
    let showUsed: Bool

    var palette: NamedQuotaPopupPresentation.Palette {
        .quota(self.remaining)
    }

    var estimatedHeight: CGFloat {
        let noteLines = max(1, self.note.split(separator: "\n").count)
        let extraLines = (self.paceLine != nil ? 1 : 0) + self.warmupLines.count
        let followupHeight: CGFloat = self.warmupControl?.showsFollowup == true ? 22 : 0
        let barHeight: CGFloat = self.barFillFraction != nil ? 9 : 0
        return max(76, 44 + barHeight + CGFloat((noteLines + extraLines) * 16) + followupHeight)
    }

    var accessibilityLabel: String {
        let mode = self.showUsed ? "used" : "remaining"
        let parts = [
            "\(self.title), \(self.valueText) \(mode)",
            self.note,
            self.paceLine?.text,
        ].compactMap(\.self) + self.warmupLines
        return parts.joined(separator: ", ")
    }
}

struct NamedQuotaAntigravitySection: Sendable {
    let cards: [NamedQuotaAntigravityCard]
    let metricCount: Int
    let canRefresh: Bool
    let refreshing: Bool

    var countLabel: String {
        "\(self.metricCount) \(self.metricCount == 1 ? "metric" : "metrics")"
    }
}

enum NamedQuotaAntigravityPresentation {
    /// Keep near-full and near-empty quotas truthful without crowding compact cards.
    static func percentText(usedPercent: Double?, showUsed: Bool) -> String {
        guard let usedPercent, usedPercent.isFinite else { return "—" }
        let raw = showUsed ? usedPercent : 100 - usedPercent
        let clamped = min(100, max(0, raw))
        let rounded = Int(clamped.rounded())
        if clamped > 0, rounded == 0 { return "<1%" }
        if clamped < 100, rounded == 100 { return ">99%" }
        return "\(rounded)%"
    }

    static func pool(forWindowID id: String) -> NativeWarmupPool? {
        switch id {
        case "antigravity-quota-summary-gemini-argon-wtu-weekly":
            .geminiArgon
        case "antigravity-quota-summary-gemini-weekly", "antigravity-quota-summary-gemini-5h":
            .gemini
        case "antigravity-quota-summary-3p-weekly", "antigravity-quota-summary-3p-5h":
            .thirdParty
        default:
            nil
        }
    }

    static func isMorningWindow(id: String) -> Bool {
        id == "antigravity-quota-summary-gemini-5h" || id == "antigravity-quota-summary-3p-5h"
    }

    static func build(
        input: NamedQuotaPopupAntigravityInput,
        showUsed: Bool,
        showPace: Bool,
        now: Date,
        calendar: Calendar = .current) -> NamedQuotaAntigravitySection
    {
        let windows = Self.visibleWindows(from: input.snapshot)
        let metricCount = windows.count
        let cards: [NamedQuotaAntigravityCard]
        if windows.isEmpty {
            let note = input.refreshing ? "Checking…" :
                input.error != nil ? "Check failed · retry" :
                input.snapshot != nil ? "No visible quota windows" : "Not checked"
            cards = [NamedQuotaAntigravityCard(
                id: "antigravity:pending",
                title: "Waiting for quota",
                pool: nil,
                isMorningWindow: false,
                remaining: nil,
                barFillFraction: nil,
                valueText: "—",
                valueHelp: showUsed ? "Quota used" : "Quota remaining",
                note: note,
                paceLine: nil,
                warmupLines: [],
                warmupControl: nil,
                help: input.error ?? note,
                showUsed: showUsed)]
        } else {
            let options = BuildOptions(showUsed: showUsed, showPace: showPace, now: now, calendar: calendar)
            cards = windows.map { entry in
                Self.card(entry: entry, input: input, options: options)
            }
        }
        return NamedQuotaAntigravitySection(
            cards: cards,
            metricCount: metricCount,
            canRefresh: !input.refreshing && !input.warmupBusy,
            refreshing: input.refreshing)
    }

    private static func visibleWindows(from snapshot: UsageSnapshot?) -> [NamedRateWindow] {
        guard let snapshot else { return [] }
        let extras = (snapshot.extraRateWindows ?? []).filter {
            $0.usageKnown && !$0.window.isSyntheticPlaceholder && $0.window.usedPercent.isFinite
        }
        if !extras.isEmpty { return extras }
        let fallbacks: [(id: String, title: String, window: RateWindow?)] = [
            ("antigravity-primary", "Gemini Models", snapshot.primary),
            ("antigravity-secondary", "Claude/GPT", snapshot.secondary),
            ("antigravity-tertiary", "Additional", snapshot.tertiary),
        ]
        return fallbacks.compactMap { item in
            guard let window = item.window, !window.isSyntheticPlaceholder, window.usedPercent.isFinite else {
                return nil
            }
            return NamedRateWindow(id: item.id, title: item.title, window: window, usageKnown: true)
        }
    }

    private struct BuildOptions {
        let showUsed: Bool
        let showPace: Bool
        let now: Date
        let calendar: Calendar
    }

    private static func card(
        entry: NamedRateWindow,
        input: NamedQuotaPopupAntigravityInput,
        options: BuildOptions) -> NamedQuotaAntigravityCard
    {
        let window = entry.window
        let showUsed = options.showUsed
        let now = options.now
        let calendar = options.calendar
        let remainingFraction = min(100, max(0, 100 - window.usedPercent))
        let remaining = Int(remainingFraction.rounded())
        let fillFraction = CGFloat((showUsed ? 100 - remainingFraction : remainingFraction) / 100)
        let valueText = Self.percentText(usedPercent: window.usedPercent, showUsed: showUsed)
        let exact = showUsed ? min(100, max(0, window.usedPercent)) : remainingFraction
        let valueHelp = String(
            format: "Reported %@: %.4f%%\nQuota readings are separate from confirmed ping history.",
            showUsed ? "used" : "remaining",
            exact)
        let reset = NamedQuotaPopupPresentation.reset(
            window.resetsAt,
            description: window.resetDescription,
            now: now)
        var notes: [String] = []
        if input.refreshing {
            notes.append("Checking… · \(reset)")
        } else if input.error != nil {
            notes.append("Check failed · last-known reading")
        } else {
            notes.append(reset)
        }
        if let updatedAt = input.snapshot?.updatedAt {
            let age = NamedQuotaPopupPresentation.age(updatedAt, now: now)
            notes.append((input.error == nil ? "Quota checked · " : "Last success ") + age)
        }
        let paceLine = input.snapshot.flatMap { snapshot in
            NamedQuotaPace.antigravityLine(
                entry: entry,
                observedAt: snapshot.updatedAt,
                visible: options.showPace,
                now: now)
        }
        let pool = Self.pool(forWindowID: entry.id)
        let isMorning = Self.isMorningWindow(id: entry.id)
        let record = pool.flatMap { input.warmups[$0] }
        let configured = pool.flatMap { input.warmupConfigured[$0] } ?? false
        let modelName = pool.flatMap { input.warmupModels[$0] } ?? ""
        let warmupLines = pool.map {
            NamedQuotaWarmupPresentation.antigravityLines(
                pool: $0,
                record: record,
                isMorning: isMorning,
                now: now,
                calendar: calendar)
        } ?? []
        let control = pool.map {
            NamedQuotaWarmupPresentation.antigravityControl(
                .init(
                    pool: $0,
                    isMorning: isMorning,
                    record: record,
                    configured: configured,
                    model: modelName,
                    busy: input.refreshing || input.warmupBusy,
                    now: now,
                    calendar: calendar))
        }
        return NamedQuotaAntigravityCard(
            id: entry.id,
            title: entry.title,
            pool: pool,
            isMorningWindow: isMorning,
            remaining: remaining,
            barFillFraction: fillFraction,
            valueText: valueText,
            valueHelp: valueHelp,
            note: notes.joined(separator: "\n"),
            paceLine: paceLine,
            warmupLines: warmupLines,
            warmupControl: control,
            help: input.error ?? notes.joined(separator: " · "),
            showUsed: showUsed)
    }
}

enum NamedQuotaWarmupPresentation {
    static func antigravityLines(
        pool: NativeWarmupPool,
        record: NativeWarmupRecord?,
        isMorning: Bool,
        now: Date,
        calendar: Calendar) -> [String]
    {
        let paused = record?.paused == true
        var lines: [String] = []
        if isMorning {
            lines.append(Self.morningSummary(record: record, paused: paused, now: now, calendar: calendar))
            lines.append(Self.followupSummary(record: record, paused: paused, now: now, calendar: calendar))
        } else {
            lines.append(Self.weeklySummary(record: record, paused: paused, now: now, calendar: calendar))
        }
        if let lastPing = Self.lastPingText(record: record, calendar: calendar) {
            lines.append(lastPing)
        }
        if paused, let status = record?.status, status != .off, status != .ready {
            let detail = Self.shortStatus(status)
            if !detail.isEmpty { lines.append(detail) }
        }
        return lines
    }

    struct AntigravityControlInput {
        let pool: NativeWarmupPool
        let isMorning: Bool
        let record: NativeWarmupRecord?
        let configured: Bool
        let model: String
        let busy: Bool
        let now: Date
        let calendar: Calendar
    }

    struct CodexControlInput {
        let accountID: String
        let title: String
        let record: NativeWarmupRecord?
        let configured: Bool
        let busy: Bool
        let calendar: Calendar
    }

    static func antigravityControl(_ input: AntigravityControlInput) -> NamedQuotaPopupWarmupControl {
        let record = input.record
        let isMorning = input.isMorning
        let dailyTime = record?.preferences.dailyTime ?? "06:30"
        let paused = record?.paused == true
        let enabled = isMorning ? (record?.preferences.dailyEnabled == true && !paused) :
            (record?.preferences.weeklyEnabled == true && !paused)
        let followupEnabled = record?.preferences.followupEnabled == true && !paused
        let hasAnySchedule = isMorning ? (record?.preferences.dailyEnabled == true) :
            (record?.preferences.weeklyEnabled == true)
        let effectiveModel = input.model.isEmpty ? Self.defaultModel(for: input.pool) : input.model
        let followupTime = Self.followupClockLabel(dailyTime: dailyTime, now: input.now, calendar: input.calendar)
        let pingHelp = input.configured ?
            "Ping the agy CLI account using \(effectiveModel); paid AI credits disabled" :
            "Configure the native agy credential file and model in Settings > Antigravity first"
        let toggleHelp = if isMorning {
            "agy CLI account · Daily \(dailyTime) local time; targets a reset five hours later. " +
                "Change the time in Settings. Skips an active session."
        } else {
            "agy CLI account · " +
                Self.weeklySummary(record: record, paused: paused, now: input.now, calendar: input.calendar) +
                "\nQuota is checked before sending; weekly monitoring is hourly."
        }
        let followupHelp = "Requires the daily warm-up. Sends once after its confirmed reset + 1 minute; " +
            "no repeating five-hour cycle. Disabling the daily warm-up also disables this follow-up."
        return NamedQuotaPopupWarmupControl(
            pool: input.pool,
            accountID: nil,
            isMorning: isMorning,
            toggleLabel: isMorning ? dailyTime : "Auto",
            isEnabled: enabled,
            isPaused: paused,
            canPing: !input.busy && input.configured,
            canToggle: !input.busy && (input.configured || hasAnySchedule),
            pingHelp: pingHelp,
            toggleHelp: toggleHelp,
            showsFollowup: isMorning,
            followupLabel: "After-reset ping (~\(followupTime))",
            followupEnabled: followupEnabled,
            canToggleFollowup: !input.busy && (followupEnabled || (enabled && input.configured)),
            followupHelp: followupHelp)
    }

    static func codexControl(_ input: CodexControlInput) -> NamedQuotaPopupWarmupControl {
        let record = input.record
        let paused = record?.paused == true
        let enabled = record?.preferences.weeklyEnabled == true && !paused
        let toggleHelp = if enabled, let reset = record?.observedWeeklyReset {
            "Auto-ping scheduled for \(Self.shortStamp(reset.addingTimeInterval(60), calendar: input.calendar))"
        } else if enabled {
            "Auto-ping enabled; waiting for a known weekly reset"
        } else {
            "Automatically send one ephemeral ping shortly after the known weekly reset"
        }
        let pingHelp = input.configured ?
            "Send a ping to \(input.title) (uses quota, no saved rollout)" :
            "Configure an explicit Codex warm-up model in Settings > Codex first"
        return NamedQuotaPopupWarmupControl(
            pool: .codex,
            accountID: input.accountID,
            isMorning: false,
            toggleLabel: "Auto",
            isEnabled: enabled,
            isPaused: paused,
            canPing: !input.busy && input.configured,
            canToggle: !input.busy && (input.configured || record?.preferences.weeklyEnabled == true),
            pingHelp: pingHelp,
            toggleHelp: toggleHelp,
            showsFollowup: false,
            followupLabel: "",
            followupEnabled: false,
            canToggleFollowup: false,
            followupHelp: "")
    }

    static func codexNote(record: NativeWarmupRecord?, calendar: Calendar) -> String? {
        guard let record else { return nil }
        if record.paused { return "Auto-ping paused" }
        guard record.preferences.weeklyEnabled else { return nil }
        if let reset = record.observedWeeklyReset {
            return "Auto-ping · \(Self.shortStamp(reset.addingTimeInterval(60), calendar: calendar)) " +
                "· hourly reset monitor"
        }
        return "Auto-ping · waiting for weekly reset time · hourly reset monitor"
    }

    static func weeklySummary(
        record: NativeWarmupRecord?,
        paused: Bool,
        now: Date,
        calendar: Calendar) -> String
    {
        if record?.poolMissing == true {
            return "Weekly auto: inactive · separate Argon quota not reported"
        }
        guard record?.preferences.weeklyEnabled == true else { return "Weekly auto: off" }
        if paused { return "Weekly auto: paused" }
        guard let reset = record?.observedWeeklyReset else {
            return "Weekly auto: on · waiting for first use; ▶ starts timer"
        }
        let nextCheck = reset.addingTimeInterval(NativeWarmupPolicy.grace)
        if nextCheck <= now {
            return "Weekly auto: on · due; waiting for eligible quota"
        }
        return "Weekly auto: on · next reset check \(Self.fullStamp(nextCheck, calendar: calendar)) local"
    }

    static func morningSummary(
        record: NativeWarmupRecord?,
        paused: Bool,
        now: Date,
        calendar: Calendar) -> String
    {
        guard record?.preferences.dailyEnabled == true else { return "Morning ping: off" }
        if paused { return "Morning ping: paused" }
        guard let next = nextMorningTarget(record: record, now: now, calendar: calendar) else {
            return "Morning ping: on · waiting for a valid local time"
        }
        return "Next morning ping: \(Self.fullStamp(next, calendar: calendar)) local"
    }

    static func followupSummary(
        record: NativeWarmupRecord?,
        paused: Bool,
        now: Date,
        calendar: Calendar) -> String
    {
        guard record?.preferences.followupEnabled == true else { return "After-reset ping: off" }
        if paused { return "After-reset ping: paused" }
        if let reset = record?.verifiedMorningReset {
            let target = reset.addingTimeInterval(NativeWarmupPolicy.grace)
            if record?.claimedFollowupReset.map({ $0 < reset }) ?? true,
               target.addingTimeInterval(NativeWarmupPolicy.catchup) > now
            {
                return "After-reset ping: \(Self.fullStamp(target, calendar: calendar)) local · quota check first"
            }
        }
        if let nextMorning = Self.nextMorningTarget(record: record, now: now, calendar: calendar) {
            let estimate = nextMorning.addingTimeInterval(NativeWarmupPolicy.session + NativeWarmupPolicy.grace)
            return "After-reset ping: ~\(Self.fullStamp(estimate, calendar: calendar)) local · after morning succeeds"
        }
        return "After-reset ping: on · waiting for a verified morning ping"
    }

    static func lastPingText(record: NativeWarmupRecord?, calendar: Calendar) -> String? {
        guard let at = record?.lastSuccessAt, let kind = record?.lastSuccessKind else { return nil }
        let kindLabel = switch kind {
        case .followup: "after-reset"
        case .daily: "morning"
        case .weekly: "weekly"
        case .manual: "manual"
        }
        return "Last confirmed ping: \(Self.fullStamp(at, calendar: calendar)) · \(kindLabel)"
    }

    static func nextMorningTarget(record: NativeWarmupRecord?, now: Date, calendar: Calendar) -> Date? {
        guard let record, record.preferences.dailyEnabled else { return nil }
        let time = record.preferences.dailyTime
        if let today = NativeWarmupPolicy.dailyTarget(time: time, day: now, calendar: calendar) {
            let dayParts = calendar.dateComponents([.year, .month, .day], from: now)
            let dayKey = String(format: "%04d-%02d-%02d", dayParts.year ?? 0, dayParts.month ?? 0, dayParts.day ?? 0)
            let handledToday = record.handledLocalDay.map { $0 >= dayKey } ?? false
            if !handledToday, now < today.addingTimeInterval(NativeWarmupPolicy.catchup) {
                return today
            }
        }
        for offset in 1...7 {
            guard let candidateDay = calendar.date(byAdding: .day, value: offset, to: now),
                  let target = NativeWarmupPolicy.dailyTarget(time: time, day: candidateDay, calendar: calendar)
            else { continue }
            return target
        }
        return nil
    }

    private static func followupClockLabel(dailyTime: String, now: Date, calendar: Calendar) -> String {
        guard let base = NativeWarmupPolicy.dailyTarget(time: dailyTime, day: now, calendar: calendar) else {
            return "11:31"
        }
        let target = base.addingTimeInterval(NativeWarmupPolicy.session + NativeWarmupPolicy.grace)
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "HH:mm"
        return formatter.string(from: target)
    }

    private static func defaultModel(for pool: NativeWarmupPool) -> String {
        switch pool {
        case .gemini: "gemini-4-hydrogen-low"
        case .geminiArgon: "gemini-4-argon-low"
        case .thirdParty: "claude-sonnet-5-5-low"
        case .codex: "gpt-5.6-luna"
        }
    }

    private static func fullStamp(_ date: Date, calendar: Calendar) -> String {
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "EEE d MMM HH:mm"
        return formatter.string(from: date)
    }

    private static func shortStamp(_ date: Date, calendar: Calendar) -> String {
        let formatter = DateFormatter()
        formatter.calendar = calendar
        formatter.timeZone = calendar.timeZone
        formatter.locale = Locale(identifier: "en_US_POSIX")
        formatter.dateFormat = "EEE HH:mm"
        return formatter.string(from: date)
    }

    private static func shortStatus(_ status: NativeWarmupStatus) -> String {
        switch status {
        case .bindingChanged: "Account, CLI or model changed; reconfirm"
        case .ambiguous: "Uncertain ping; paused without retry"
        case .verificationFailed: "Reset verification failed; paused"
        case .credentialsUnavailable: "Native agy credentials unavailable"
        case .unsupportedCLI: "agy CLI unsupported for warm-up"
        case .preflightFailed: "Quota check failed; no ping sent"
        case .quotaUnknown: "Quota unknown; paused"
        case .interrupted: "Interrupted attempt; paused"
        case .cleanupFailed: "Private workspace cleanup failed"
        case .persistenceFailed: "State save failed; nothing sent"
        default: ""
        }
    }
}
