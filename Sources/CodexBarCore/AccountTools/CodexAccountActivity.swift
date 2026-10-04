import Foundation

/// Provider-reported history, never inferred from local rollouts or list-price estimates.
public struct CodexAccountActivity: Codable, Equatable, Sendable {
    public static let maximumExactCount: Int64 = 9_007_199_254_740_991

    private struct ExactCount: Decodable {
        let value: Int64

        init(from decoder: any Decoder) throws {
            let container = try decoder.singleValueContainer()
            let decimal = try container.decode(Decimal.self)
            let value = try container.decode(Int64.self)
            // Some decoders accept a rounded Double as an integer. Compare against decimal precision too.
            guard decimal == Decimal(value) else { throw CodexAccountActivityError.invalidActivity }
            try CodexAccountActivity.validateCount(value)
            self.value = value
        }
    }

    public struct Summary: Codable, Equatable, Sendable {
        public let lifetimeTokens: Int64?
        public let peakDailyTokens: Int64?
        public let longestRunningTurnSec: Int64?
        public let currentStreakDays: Int64?
        public let longestStreakDays: Int64?

        public init(
            lifetimeTokens: Int64? = nil,
            peakDailyTokens: Int64? = nil,
            longestRunningTurnSec: Int64? = nil,
            currentStreakDays: Int64? = nil,
            longestStreakDays: Int64? = nil) throws
        {
            for value in [
                lifetimeTokens,
                peakDailyTokens,
                longestRunningTurnSec,
                currentStreakDays,
                longestStreakDays,
            ].compactMap(\.self) {
                try CodexAccountActivity.validateCount(value)
            }
            self.lifetimeTokens = lifetimeTokens
            self.peakDailyTokens = peakDailyTokens
            self.longestRunningTurnSec = longestRunningTurnSec
            self.currentStreakDays = currentStreakDays
            self.longestStreakDays = longestStreakDays
        }

        public init(from decoder: any Decoder) throws {
            let values = try decoder.container(keyedBy: CodingKeys.self)
            try self.init(
                lifetimeTokens: values.decodeIfPresent(ExactCount.self, forKey: .lifetimeTokens)?.value,
                peakDailyTokens: values.decodeIfPresent(ExactCount.self, forKey: .peakDailyTokens)?.value,
                longestRunningTurnSec: values.decodeIfPresent(ExactCount.self, forKey: .longestRunningTurnSec)?.value,
                currentStreakDays: values.decodeIfPresent(ExactCount.self, forKey: .currentStreakDays)?.value,
                longestStreakDays: values.decodeIfPresent(ExactCount.self, forKey: .longestStreakDays)?.value)
        }
    }

    public struct DailyUsageBucket: Codable, Equatable, Sendable {
        public let startDate: String
        public let tokens: Int64

        public init(startDate: String, tokens: Int64) throws {
            guard CodexAccountActivity.utcDate(startDate) != nil else {
                throw CodexAccountActivityError.invalidActivity
            }
            try CodexAccountActivity.validateCount(tokens)
            self.startDate = startDate
            self.tokens = tokens
        }

        public init(from decoder: any Decoder) throws {
            let values = try decoder.container(keyedBy: CodingKeys.self)
            try self.init(
                startDate: values.decode(String.self, forKey: .startDate),
                tokens: values.decode(ExactCount.self, forKey: .tokens).value)
        }
    }

    public enum Aggregation: Sendable {
        case daily
        case weekly
        case cumulative
    }

    /// The RPC requires a summary object; each of its fields may be absent/null.
    public let summary: Summary
    /// `nil` means not supplied; an empty array means supplied with no daily history.
    public let dailyUsageBuckets: [DailyUsageBucket]?

    public init(summary: Summary, dailyUsageBuckets: [DailyUsageBucket]?) throws {
        if let dailyUsageBuckets {
            guard dailyUsageBuckets.count <= 10000,
                  Set(dailyUsageBuckets.map(\.startDate)).count == dailyUsageBuckets.count
            else { throw CodexAccountActivityError.invalidActivity }
        }
        self.summary = summary
        self.dailyUsageBuckets = dailyUsageBuckets?.sorted { $0.startDate < $1.startDate }
    }

    private enum CodingKeys: String, CodingKey {
        case summary, dailyUsageBuckets, threadUsage
    }

    public init(from decoder: any Decoder) throws {
        let values = try decoder.container(keyedBy: CodingKeys.self)
        if values.contains(.threadUsage), try !values.decodeNil(forKey: .threadUsage) {
            throw CodexAccountActivityError.invalidActivity
        }
        try self.init(
            summary: values.decode(Summary.self, forKey: .summary),
            dailyUsageBuckets: values.decodeIfPresent([DailyUsageBucket].self, forKey: .dailyUsageBuckets))
    }

    public func encode(to encoder: any Encoder) throws {
        var values = encoder.container(keyedBy: CodingKeys.self)
        try values.encode(self.summary, forKey: .summary)
        try values.encode(self.dailyUsageBuckets, forKey: .dailyUsageBuckets)
    }

    /// Strict RPC/cache decoding with errors that cannot disclose the response body.
    public static func decode(_ data: Data) throws -> Self {
        do {
            return try JSONDecoder().decode(Self.self, from: data)
        } catch {
            throw CodexAccountActivityError.invalidActivity
        }
    }

    /// UTC Monday weeks and cumulative totals sum supplied days only. Gaps are not filled with zero.
    /// Throws instead of rounding or silently overflowing the exact count range.
    public func buckets(for aggregation: Aggregation) throws -> [DailyUsageBucket]? {
        guard let days = self.dailyUsageBuckets else { return nil }
        switch aggregation {
        case .daily:
            return days
        case .cumulative:
            var total: Int64 = 0
            return try days.map {
                total = try Self.add(total, $0.tokens)
                return try DailyUsageBucket(startDate: $0.startDate, tokens: total)
            }
        case .weekly:
            let calendar = Self.utcCalendar
            var weeks: [String: Int64] = [:]
            for day in days {
                guard let date = Self.utcDate(day.startDate),
                      let monday = calendar.date(
                          byAdding: .day,
                          value: -(calendar.component(.weekday, from: date) + 5) % 7,
                          to: date)
                else { throw CodexAccountActivityError.invalidActivity }
                let components = calendar.dateComponents([.year, .month, .day], from: monday)
                guard let year = components.year, let month = components.month, let monthDay = components.day else {
                    throw CodexAccountActivityError.invalidActivity
                }
                let label = String(format: "%04d-%02d-%02d", year, month, monthDay)
                weeks[label] = try Self.add(weeks[label] ?? 0, day.tokens)
            }
            return try weeks.keys.sorted().map {
                try DailyUsageBucket(startDate: $0, tokens: weeks[$0] ?? 0)
            }
        }
    }

    private static func add(_ lhs: Int64, _ rhs: Int64) throws -> Int64 {
        let (sum, overflow) = lhs.addingReportingOverflow(rhs)
        guard !overflow else { throw CodexAccountActivityError.invalidActivity }
        try Self.validateCount(sum)
        return sum
    }

    private static func validateCount(_ value: Int64) throws {
        guard (0...self.maximumExactCount).contains(value) else {
            throw CodexAccountActivityError.invalidActivity
        }
    }

    private static var utcCalendar: Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = .gmt
        calendar.locale = Locale(identifier: "en_US_POSIX")
        return calendar
    }

    private static func utcDate(_ value: String) -> Date? {
        let bytes = Array(value.utf8)
        guard bytes.count == 10, bytes[4] == 45, bytes[7] == 45,
              bytes.enumerated().allSatisfy({ [4, 7].contains($0.offset) || (48...57).contains($0.element) }),
              let year = Int(value.prefix(4)), year > 0,
              let month = Int(value.dropFirst(5).prefix(2)), let day = Int(value.suffix(2))
        else { return nil }
        let calendar = Self.utcCalendar
        let components = DateComponents(year: year, month: month, day: day)
        guard let date = calendar.date(from: components) else { return nil }
        let roundTrip = calendar.dateComponents([.year, .month, .day], from: date)
        guard roundTrip.year == year, roundTrip.month == month, roundTrip.day == day else { return nil }
        return date
    }
}

/// Fixed, actionable diagnostics only: never child stderr, RPC messages, credential paths or decoder context.
public enum CodexAccountActivityError: Error, LocalizedError, Equatable, Sendable {
    case invalidRequest
    case privateDirectory
    case launchFailed
    case connectionClosed
    case timedOut
    case outputLimit
    case malformedResponse
    case unsupportedBinary
    case remoteFailure
    case wrongHome
    case wrongProfile
    case interactiveRequest
    case invalidActivity
    case identityChanged
    case cleanupFailed

    public var errorDescription: String? {
        switch self {
        case .invalidRequest: "An absolute executable, selected auth file and private temporary root are required."
        case .privateDirectory: "Cannot create the private account activity directory."
        case .launchFailed: "Could not start Codex. Check the configured executable."
        case .connectionClosed: "Codex exited or closed the activity connection before completing the check."
        case .timedOut: "Codex account activity timed out. Retry this account."
        case .outputLimit: "Codex account activity exceeded the output limit."
        case .malformedResponse: "Codex returned malformed activity RPC data."
        case .unsupportedBinary: "This Codex binary lacks named-account activity RPC support."
        case .remoteFailure: "Codex could not read this account's activity. Check sign-in and retry."
        case .wrongHome: "Codex did not initialize in the private check directory; nothing queried."
        case .wrongProfile: "Codex selected a different auth profile; nothing queried."
        case .interactiveRequest: "Codex requested an interactive action; the activity checker cannot approve it."
        case .invalidActivity: "Codex returned invalid account activity values."
        case .identityChanged: "Account credentials changed during the check; result discarded."
        case .cleanupFailed: "Codex activity cleanup did not finish; result discarded."
        }
    }
}
