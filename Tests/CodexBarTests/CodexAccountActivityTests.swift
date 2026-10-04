import Foundation
import Testing
@testable import CodexBarCore

struct CodexAccountActivityTests {
    @Test
    func `unknown summary counts and daily history remain unknown through cache coding`() throws {
        let activity = try CodexAccountActivity.decode(Data(#"{"summary":{},"dailyUsageBuckets":null}"#.utf8))
        #expect(activity.summary.lifetimeTokens == nil)
        #expect(activity.summary.peakDailyTokens == nil)
        #expect(activity.summary.longestRunningTurnSec == nil)
        #expect(activity.summary.currentStreakDays == nil)
        #expect(activity.summary.longestStreakDays == nil)
        #expect(activity.dailyUsageBuckets == nil)
        #expect(try activity.buckets(for: .weekly) == nil)
        #expect(try CodexAccountActivity.decode(JSONEncoder().encode(activity)) == activity)
        let empty = try CodexAccountActivity.decode(Data(#"{"summary":{},"dailyUsageBuckets":[]}"#.utf8))
        #expect(empty.dailyUsageBuckets == [])
        #expect(try empty.buckets(for: .cumulative) == [])
    }

    @Test
    func `summary counts allow exact integers and preserve zeros`() throws {
        let activity = try CodexAccountActivity.decode(Data("""
        {"summary":{"lifetimeTokens":9007199254740991,"peakDailyTokens":0,
        "longestRunningTurnSec":15,"currentStreakDays":2,"longestStreakDays":3}}
        """.utf8))
        #expect(activity.summary.lifetimeTokens == CodexAccountActivity.maximumExactCount)
        #expect(activity.summary.peakDailyTokens == 0)
        #expect(activity.summary.longestRunningTurnSec == 15)
        #expect(activity.summary.currentStreakDays == 2)
        #expect(activity.summary.longestStreakDays == 3)
    }

    @Test(arguments: [
        "null", "[]", #"{"summary":null}"#, #"{"summary":[]}"#,
        #"{"summary":{"lifetimeTokens":-1}}"#, #"{"summary":{"lifetimeTokens":1.5}}"#,
        #"{"summary":{"lifetimeTokens":9007199254740992}}"#,
        #"{"summary":{"lifetimeTokens":9007199254740991.1}}"#,
        #"{"summary":{"lifetimeTokens":"100"}}"#, #"{"summary":{"lifetimeTokens":true}}"#,
        #"{"summary":{"longestRunningTurnSec":-1}}"#, #"{"summary":{"currentStreakDays":false}}"#,
        #"{"summary":{"longestStreakDays":1.1}}"#, #"{"summary":{},"threadUsage":{}}"#,
        #"{"summary":{},"dailyUsageBuckets":{}}"#,
        #"{"summary":{},"dailyUsageBuckets":[{"startDate":"2030-02-30","tokens":1}]}"#,
        #"{"summary":{},"dailyUsageBuckets":[{"startDate":"2030-1-01","tokens":1}]}"#,
        #"{"summary":{},"dailyUsageBuckets":[{"startDate":"0000-01-01","tokens":1}]}"#,
        #"{"summary":{},"dailyUsageBuckets":[{"startDate":"2030-01-01T00:00:00Z","tokens":1}]}"#,
        #"{"summary":{},"dailyUsageBuckets":[{"startDate":"2030-01-01","tokens":null}]}"#,
        #"{"summary":{},"dailyUsageBuckets":[{"startDate":"2030-01-01","tokens":-1}]}"#,
        #"{"summary":{},"dailyUsageBuckets":[{"startDate":"2030-01-01","tokens":0.5}]}"#,
        #"{"summary":{},"dailyUsageBuckets":[{"startDate":"2030-01-01","tokens":"1"}]}"#,
    ])
    func `invalid activity is rejected without leaking decoder context`(json: String) {
        #expect(throws: CodexAccountActivityError.invalidActivity) {
            try CodexAccountActivity.decode(Data(json.utf8))
        }
    }

    @Test
    func `duplicate dates and excessive bucket counts are rejected`() throws {
        let bucket = try CodexAccountActivity.DailyUsageBucket(startDate: "2030-01-01", tokens: 0)
        #expect(throws: CodexAccountActivityError.invalidActivity) {
            try CodexAccountActivity(summary: .init(), dailyUsageBuckets: [bucket, bucket])
        }
        let json = """
        {"summary":{},"dailyUsageBuckets":[\(Array(
            repeating: #"{"startDate":"2030-01-01","tokens":0}"#, count: 10001).joined(separator: ","))]}
        """
        #expect(throws: CodexAccountActivityError.invalidActivity) {
            try CodexAccountActivity.decode(Data(json.utf8))
        }
    }

    @Test
    func `UTC daily weekly and cumulative use sorted supplied days without filling gaps`() throws {
        let activity = try CodexAccountActivity.decode(Data("""
        {"summary":{"lifetimeTokens":999999},"threadUsage":null,"dailyUsageBuckets":[
        {"startDate":"2024-03-11","tokens":7},{"startDate":"2023-12-31","tokens":2},
        {"startDate":"2024-01-02","tokens":3},{"startDate":"2024-03-10","tokens":5}]}
        """.utf8))
        #expect(try activity.buckets(for: .daily)?.map(\.startDate) == [
            "2023-12-31", "2024-01-02", "2024-03-10", "2024-03-11",
        ])
        let weeks = try #require(try activity.buckets(for: .weekly))
        #expect(weeks.map(\.startDate) == ["2023-12-25", "2024-01-01", "2024-03-04", "2024-03-11"])
        #expect(weeks.map(\.tokens) == [2, 3, 5, 7])
        #expect(try activity.buckets(for: .cumulative)?.map(\.tokens) == [2, 5, 10, 17])
        #expect(activity.summary.lifetimeTokens == 999_999)
    }

    @Test
    func `weekly sums same UTC Monday week and leap days are accepted`() throws {
        let activity = try CodexAccountActivity.decode(Data("""
        {"summary":{},"dailyUsageBuckets":[{"startDate":"2024-02-29","tokens":4},
        {"startDate":"2024-03-03","tokens":6},{"startDate":"2024-03-04","tokens":1}]}
        """.utf8))
        #expect(try activity.buckets(for: .weekly)?.map(\.startDate) == ["2024-02-26", "2024-03-04"])
        #expect(try activity.buckets(for: .weekly)?.map(\.tokens) == [10, 1])
    }

    @Test
    func `aggregations fail closed on totals beyond exact count range`() throws {
        let activity = try CodexAccountActivity(
            summary: .init(),
            dailyUsageBuckets: [
                .init(startDate: "2030-01-01", tokens: CodexAccountActivity.maximumExactCount),
                .init(startDate: "2030-01-02", tokens: 1),
            ])
        #expect(try activity.buckets(for: .daily)?.count == 2)
        #expect(throws: CodexAccountActivityError.invalidActivity) { try activity.buckets(for: .weekly) }
        #expect(throws: CodexAccountActivityError.invalidActivity) { try activity.buckets(for: .cumulative) }
    }

    @Test
    func `selected file profile uses length framed UTF8 and Rust macos OS component`() throws {
        // Independent SHA256 vectors over u64-LE length + bytes for each of the five components.
        let file = URL(fileURLWithPath: "/fixture/auth-office.json")
        #expect(try CodexAccountActivityProfile.opaqueID(authFile: file) ==
            "d0355ebd8a562942cdca6492fd7c5df58d79bd0bcf0a234d51e0a109bfd2b402")
        #expect(try CodexAccountActivityProfile.opaqueID(authFile: file, operatingSystem: "linux") ==
            "6808ea763c87382a10e0c9b44173e3d1c51380160f04850ea8f193bc9784a1b8")
        #expect(try CodexAccountActivityProfile.opaqueID(authFile: file, operatingSystem: "darwin") ==
            "0f514a53c75e8098849fd4537e6debae39ac462b852477221782a2cd92bb5651")
        #expect(try CodexAccountActivityProfile.opaqueID(authFile: file) !=
            CodexAccountActivityProfile.opaqueID(authFile: URL(fileURLWithPath: "/fixture/auth.json")))
    }
}
