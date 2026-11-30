import Foundation
import Testing
@testable import CodexBarCore

struct AntigravityUnusedWindowTests {
    @Test(arguments: [false, true])
    func `merged pools retain all four quotas and no epoch reset`(cli: Bool) throws {
        func bucket(_ id: String, _ left: Double, _ reset: String) -> [String: Any] {
            ["id": id, "name": id, cli ? "remaining_fraction" : "remainingFraction": left,
             cli ? "reset_time" : "resetTime": reset]
        }
        let data: [String: Any] = ["groups": [
            ["name": "Gemini Models", "description": "Gemini Flash, Gemini Argon", "buckets": [
                bucket("gemini-weekly", 0.97, "2030-01-07T10:00:00Z"),
                bucket("gemini-5h", 0.86, "2030-01-01T15:00:00Z"),
            ]],
            ["name": "Claude and GPT models", "buckets": [
                bucket("3p-weekly", 0.5, "2030-01-07T11:00:00Z"),
                bucket("3p-5h", 1, "1970-01-01T00:00:00Z"),
            ]],
        ]]
        let payload: [String: Any] = cli ? ["status": "SUCCESS", "num_turns": 0,
            "command": ["name": "usage", "data": data]] : data
        let bytes = try JSONSerialization.data(withJSONObject: payload)
        let snapshot = try (cli ? AntigravityStatusProbe.parseCLIUsageReport(bytes) :
            AntigravityStatusProbe.parseQuotaSummaryResponse(bytes))
        let windows = try #require(snapshot.toUsageSnapshot().extraRateWindows)
        #expect(windows.count == 4)
        #expect(windows.map(\.title) == ["Gemini 5-hour", "Gemini weekly", "Claude/GPT 5-hour", "Claude/GPT weekly"])
        #expect(windows.allSatisfy { $0.usageKnown })
        let unused = try #require(windows.first { $0.id.hasSuffix("3p-5h") })
        #expect(unused.window.usedPercent == 0)
        #expect(unused.window.resetsAt == nil)
        #expect(unused.window.resetDescription == "Quota available · timer starts on use")
        #expect(windows.filter { $0.id != unused.id }.allSatisfy { $0.window.resetsAt != nil })
    }

    @Test(arguments: [0.0, 0.5, 1.0])
    func `epoch reset never fabricates a deadline or unstarted partially used quota`(left: Double) throws {
        let payload: [String: Any] = ["groups": [["name": "Gemini", "buckets": [[
            "id": "gemini-5h", "remainingFraction": left, "resetTime": "1970-01-01T00:00:00Z",
        ]]]]]
        let snapshot = try AntigravityStatusProbe.parseQuotaSummaryResponse(
            JSONSerialization.data(withJSONObject: payload))
        let window = try #require(snapshot.toUsageSnapshot().extraRateWindows?.first?.window)
        #expect(window.resetsAt == nil)
        #expect(window.usedPercent == (1 - left) * 100)
        #expect((window.resetDescription == "Quota available · timer starts on use") == (left == 1))
    }
}
