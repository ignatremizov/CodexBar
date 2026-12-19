import Foundation
import Testing
@testable import CodexBarCore

struct AntigravityUnusedWindowTests {
    @Test(arguments: [false, true])
    func `merged pools retain all four quotas and no epoch reset`(cli: Bool) throws {
        func bucket(_ id: String, _ left: Double, _ reset: String) -> [String: Any] {
            [
                "id": id,
                "name": id,
                cli ? "remaining_fraction" : "remainingFraction": left,
                cli ? "reset_time" : "resetTime": reset,
            ]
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
        let payload: [String: Any] = cli ? [
            "status": "SUCCESS",
            "num_turns": 0,
            "command": ["name": "usage", "data": data],
        ] : data
        let bytes = try JSONSerialization.data(withJSONObject: payload)
        let snapshot = try (cli ? AntigravityStatusProbe.parseCLIUsageReport(bytes) :
            AntigravityStatusProbe.parseQuotaSummaryResponse(bytes))
        let windows = try #require(snapshot.toUsageSnapshot().extraRateWindows)
        #expect(windows.count == 4)
        #expect(windows.map(\.title) == ["Gemini 5-hour", "Gemini weekly", "Claude/GPT 5-hour", "Claude/GPT weekly"])
        let allKnown = windows.allSatisfy(\.usageKnown)
        #expect(allKnown)
        let unused = try #require(windows.first { $0.id.hasSuffix("3p-5h") })
        #expect(unused.window.usedPercent == 0)
        #expect(unused.window.resetsAt == nil)
        #expect(unused.window.resetDescription == "Quota available · timer starts on use")
        #expect(windows.filter { $0.id != unused.id }.allSatisfy { $0.window.resetsAt != nil })
    }

    @Test(arguments: [false, true])
    func `disabled five hour bucket hides without discarding exhausted weekly reading`(cli: Bool) throws {
        let remainingKey = cli ? "remaining_fraction" : "remainingFraction"
        let resetKey = cli ? "reset_time" : "resetTime"
        let data: [String: Any] = ["groups": [
            ["name": "Gemini Models", "description": "Shared Gemini and Argon quota", "buckets": [
                ["id": "gemini-weekly", remainingKey: 0.8, resetKey: "2030-01-07T10:00:00Z"],
                ["id": "gemini-5h", remainingKey: 0.99, resetKey: "2030-01-01T15:00:00Z"],
            ]],
            ["name": "Claude and GPT models", "buckets": [
                ["id": "3p-weekly", remainingKey: 0.0, resetKey: "2030-01-07T11:00:00Z"],
                [
                    "id": "3p-5h",
                    remainingKey: 1.0,
                    "disabled": true,
                    "description": "The 5-hour limit does not currently apply because weekly quota is exhausted",
                ],
            ]],
        ]]
        let payload: [String: Any] = cli ? [
            "status": "SUCCESS",
            "num_turns": 0,
            "command": ["name": "usage", "data": data],
        ] : data
        let bytes = try JSONSerialization.data(withJSONObject: payload)
        let snapshot = try (cli ? AntigravityStatusProbe.parseCLIUsageReport(bytes) :
            AntigravityStatusProbe.parseQuotaSummaryResponse(bytes))
        let windows = try #require(snapshot.toUsageSnapshot().extraRateWindows)
        // The shared snapshot retains the bucket as unknown; the desktop hides
        // it using usageKnown, not by manufacturing an available 100% limit.
        let visible = windows.filter(\.usageKnown)
        #expect(visible.map(\.title) == ["Gemini 5-hour", "Gemini weekly", "Claude/GPT weekly"])
        let weekly = try #require(visible.first { $0.id.hasSuffix("3p-weekly") })
        #expect(weekly.window.usedPercent == 100)
        #expect(weekly.window.resetsAt != nil)
        let inactive = try #require(windows.first { $0.id.hasSuffix("3p-5h") })
        #expect(!inactive.usageKnown)
        #expect(inactive.window.resetsAt == nil)
        #expect(windows.allSatisfy { !$0.id.contains("argon") })
    }

    @Test(arguments: [0.0, 0.5, 1.0])
    func `omitted reset marks only a full available window as unused`(left: Double) throws {
        let data: [String: Any] = ["groups": [["name": "Claude and GPT models", "buckets": [
            ["id": "3p-weekly", "remaining_fraction": left],
            ["id": "3p-5h", "remaining_fraction": left],
        ]]]]
        let payload: [String: Any] = [
            "status": "SUCCESS",
            "num_turns": 0,
            "command": ["name": "usage", "data": data],
        ]
        let snapshot = try AntigravityStatusProbe.parseCLIUsageReport(JSONSerialization.data(withJSONObject: payload))
        let windows = try #require(snapshot.toUsageSnapshot().extraRateWindows)
        #expect(windows.count == 2)
        for entry in windows {
            #expect(entry.usageKnown)
            #expect(entry.window.resetsAt == nil)
            #expect(entry.window.usedPercent == (1 - left) * 100)
            #expect((entry.window.resetDescription == "Quota available · timer starts on use") == (left == 1))
        }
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
