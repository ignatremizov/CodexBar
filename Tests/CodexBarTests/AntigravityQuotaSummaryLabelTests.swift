import Foundation
import Testing
@testable import CodexBarCore

struct AntigravityQuotaSummaryLabelTests {
    private func bucket(_ id: String, remaining: Double, reset: String, cli: Bool) -> [String: Any] {
        [
            cli ? "id" : "bucketId": id,
            cli ? "name" : "displayName": id.hasSuffix("5h") ? "Five Hour Limit" : "Weekly Limit",
            cli ? "remaining_fraction" : "remainingFraction": remaining,
            cli ? "reset_time" : "resetTime": reset,
        ]
    }

    private func windows(cli: Bool, argonGroup: String? = "Gemini 4 Argon") throws -> [NamedRateWindow] {
        let titleKey = cli ? "name" : "displayName"
        let sharedReset = "2030-01-05T03:30:00Z"
        let sessionReset = "2030-01-01T05:00:00Z"
        var groups: [[String: Any]] = [
            [titleKey: "Gemini Models", "buckets": [
                self.bucket("gemini-weekly", remaining: 0.9998, reset: sharedReset, cli: cli),
                self.bucket("gemini-5h", remaining: 1, reset: sessionReset, cli: cli),
            ]],
            [titleKey: "Claude and GPT models", "buckets": [
                self.bucket("3p-weekly", remaining: 1, reset: sharedReset, cli: cli),
                self.bucket("3p-5h", remaining: 1, reset: sessionReset, cli: cli),
            ]],
        ]
        if let argonGroup {
            groups.append([titleKey: argonGroup, "buckets": [
                self.bucket("gemini-argon-wtu-weekly", remaining: 0.8702, reset: "2030-01-08T00:00:00Z", cli: cli),
            ]])
        }
        let payload: [String: Any] = ["groups": groups]
        let response: [String: Any] = cli ? [
            "status": "SUCCESS", "num_turns": 0, "command": ["name": "usage", "data": payload],
        ] : ["response": payload]
        let data = try JSONSerialization.data(withJSONObject: response)
        let snapshot = try cli ? AntigravityStatusProbe.parseCLIUsageReport(data) :
            AntigravityStatusProbe.parseQuotaSummaryResponse(data)
        let usage = try snapshot.toUsageSnapshot()
        return try #require(usage.extraRateWindows)
    }

    @Test(arguments: [false, true])
    func `shared Gemini and Argon keep independent names values and reset times`(cli: Bool) throws {
        let rows = try self.windows(cli: cli)
        #expect(rows.map(\.title) == [
            "Gemini 5-hour", "Gemini weekly", "Gemini 4 Argon weekly",
            "Claude/GPT 5-hour", "Claude/GPT weekly",
        ])
        #expect(rows.map(\.id) == [
            "antigravity-quota-summary-gemini-5h", "antigravity-quota-summary-gemini-weekly",
            "antigravity-quota-summary-gemini-argon-wtu-weekly", "antigravity-quota-summary-3p-5h",
            "antigravity-quota-summary-3p-weekly",
        ])
        #expect(rows.map(\.window.windowMinutes) == [300, 10080, 10080, 300, 10080])
        #expect(rows.map { $0.window.remainingPercent.rounded() } == [100, 100, 87, 100, 100])
        #expect(rows.map(\.usageKnown) == [true, true, true, true, true])
        #expect(rows[1].window.resetsAt == ISO8601DateFormatter().date(from: "2030-01-05T03:30:00Z"))
        #expect(rows[2].window.resetsAt == ISO8601DateFormatter().date(from: "2030-01-08T00:00:00Z"))
    }

    @Test(arguments: [false, true])
    func `Argon bucket stays identifiable when a source uses a generic group name`(cli: Bool) throws {
        let rows = try self.windows(cli: cli, argonGroup: "Gemini Models")
        #expect(rows[1].title == "Gemini weekly")
        #expect(rows[2].title == "Gemini 4 Argon weekly")
        #expect(rows[2].id == "antigravity-quota-summary-gemini-argon-wtu-weekly")
    }

    @Test(arguments: [false, true])
    func `accounts without a separate Argon bucket keep their original four windows`(cli: Bool) throws {
        let rows = try self.windows(cli: cli, argonGroup: nil)
        #expect(rows.map(\.title) == ["Gemini 5-hour", "Gemini weekly", "Claude/GPT 5-hour", "Claude/GPT weekly"])
    }

    @Test
    func `other specialized Gemini group names are not collapsed to the shared pool`() throws {
        let json = """
        {"groups":[{"displayName":"Gemini Fixture models","buckets":[
          {"bucketId":"gemini-fixture-weekly","remainingFraction":0.5,"displayName":"Weekly Limit"}
        ]}]}
        """
        let snapshot = try AntigravityStatusProbe.parseQuotaSummaryResponse(Data(json.utf8)).toUsageSnapshot()
        #expect(snapshot.extraRateWindows?.first?.title == "Gemini Fixture models weekly")
    }
}
