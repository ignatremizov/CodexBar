import Foundation
import Testing
@testable import CodexBarCore

struct CodexNamedCreditsTests {
    private let now = Date(timeIntervalSince1970: 1_900_000_000)

    @Test
    func `old named quota caches decode with unknown credits and new summaries round trip`() throws {
        let old = try JSONDecoder().decode(
            CodexNamedQuota.self,
            from: Data(#"{"session":null,"weekly":null,"extra":[],"fetchedAt":1234}"#.utf8))
        #expect(old.credits == nil)
        let quota = CodexNamedQuota(
            session: nil,
            weekly: nil,
            fetchedAt: self.now,
            credits: .init(usageBalance: 0, resetAvailableCount: 0, checkedAt: self.now))
        #expect(try JSONDecoder().decode(CodexNamedQuota.self, from: JSONEncoder().encode(quota)) == quota)
    }

    @Test(arguments: ["known", "zero", "hidden", "failure", "missing", "healthy"])
    func `named fetch keeps successful quota with account scoped read only optional credit outcomes`(
        mode: String) async throws
    {
        let fixture = try NamedCreditFixture()
        defer { fixture.remove() }
        let transport = NamedCreditTransport(mode: mode)
        let quota = try await CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
            let account = try CodexNamedAccountDiscovery.read(fileURL: fixture.file)
            return try await CodexNamedQuota.fetch(account: account, now: self.now, transport: transport)
        }
        #expect(quota.weekly?.usedPercent == (mode == "healthy" ? 20 : 100))
        #expect(quota.fetchedAt == self.now)
        let credits = try #require(quota.credits)
        #expect(credits
            .usageBalance ==
            (mode == "zero" ? 0 : mode == "hidden" ? 345 : ["missing", "failure"].contains(mode) ? nil : 250))
        #expect(credits.resetAvailableCount == (["failure", "healthy"].contains(mode) ? nil : mode == "zero" ? 0 : 1))
        #expect(credits.resetLookupFailed == (mode == "failure"))
        #expect(credits.balanceLookupFailed == (mode == "failure"))
        #expect(credits.balanceIsWorkspace == (mode == "hidden"))
        let requests = await transport.requests
        #expect(requests.count == (mode == "healthy" ? 1 : ["hidden", "failure"].contains(mode) ? 3 : 2))
        #expect(requests.allSatisfy { $0.httpMethod == "GET" })
        #expect(requests.allSatisfy { $0.value(forHTTPHeaderField: "ChatGPT-Account-Id") == "fixture-workspace" })
        #expect(requests.allSatisfy { $0.url?.host == "chatgpt.com" })
        #expect(requests.dropFirst().allSatisfy { $0.timeoutInterval == 4 })
        #expect(try Data(contentsOf: fixture.file) == fixture.original)
    }

    @Test
    func `mismatched account response rejects credits before any optional request`() async throws {
        let fixture = try NamedCreditFixture()
        defer { fixture.remove() }
        let transport = NamedCreditTransport(mode: "mismatch")
        await #expect(throws: CodexNamedAccountError.invalidResponse) {
            try await CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
                let account = try CodexNamedAccountDiscovery.read(fileURL: fixture.file)
                _ = try await CodexNamedQuota.fetch(account: account, now: self.now, transport: transport)
            }
        }
        #expect(await transport.requests.count == 1)
    }

    @Test
    func `optional credit cancellation is propagated without retry`() async throws {
        let fixture = try NamedCreditFixture()
        defer { fixture.remove() }
        let transport = NamedCreditTransport(mode: "cancel")
        await #expect(throws: CancellationError.self) {
            try await CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
                let account = try CodexNamedAccountDiscovery.read(fileURL: fixture.file)
                _ = try await CodexNamedQuota.fetch(account: account, now: self.now, transport: transport)
            }
        }
        #expect(await transport.requests.count == 2)
    }

    @Test
    func `expired reset summary becomes unknown rather than retaining an available count`() {
        let credits = CodexNamedCredits(
            usageBalance: 45, resetAvailableCount: 2, resetValidUntil: self.now, checkedAt: self.now)
        #expect(credits.availableResets(at: self.now.addingTimeInterval(-1)) == 2)
        #expect(credits.availableResets(at: self.now) == nil)
        #expect(CodexNamedCredits(usageBalance: .nan, resetAvailableCount: -1, checkedAt: self.now).usageBalance == nil)
    }
}

private struct NamedCreditFixture {
    let root: URL
    let file: URL
    let original: Data

    init() throws {
        let repository = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        self.root = repository.appendingPathComponent(".local/named-credit-fixtures/\(UUID())")
        self.file = self.root.appendingPathComponent("auth-fixture.json")
        let claims = Data(#"{"sub":"fixture-subject"}"#.utf8).base64EncodedString()
        self.original = try JSONSerialization.data(withJSONObject: [
            "last_refresh": Date().ISO8601Format(),
            "tokens": [
                "access_token": "fixture-access", "refresh_token": "fixture-never-refresh",
                "id_token": "e30.\(claims).fixture", "account_id": "fixture-workspace",
            ],
        ])
        try FileManager.default.createDirectory(at: self.root, withIntermediateDirectories: true)
        try self.original.write(to: self.file)
    }

    func remove() { try? FileManager.default.removeItem(at: self.root) }
}

private actor NamedCreditTransport: ProviderHTTPTransport {
    let mode: String
    var requests: [URLRequest] = []
    init(mode: String) { self.mode = mode }

    func data(for request: URLRequest) async throws -> (Data, URLResponse) {
        self.requests.append(request)
        let url = try #require(request.url)
        let payload: String
        var status = 200
        if url.path.hasSuffix("/usage") {
            let account = self.mode == "mismatch" ? "other-workspace" : "fixture-workspace"
            let balance = ["hidden", "missing", "failure"].contains(self.mode) ?
                "null" : self.mode == "zero" ? "0" : "250"
            let creditField = self.mode == "missing" ? "" :
                #","credits":{"has_credits":true,"unlimited":false,"balance":\#(balance)}"#
            payload = """
            {"account_id":"\(account)","plan_type":"pro","rate_limit":{"primary_window":{
            "used_percent":\(self.mode == "healthy" ? 20 : 100),
            "reset_at":2000000000,"limit_window_seconds":604800}}\(creditField)}
            """
        } else if self.mode == "cancel" {
            throw CancellationError()
        } else if self.mode == "failure" {
            status = 503
            payload = "fixture-only unavailable"
        } else if url.path.hasSuffix("/remaining_balance") {
            payload = #"{"balance":345}"#
        } else {
            payload = self.mode == "zero" ? #"{"credits":[],"available_count":0}"# : """
            {"credits":[{"id":"fixture-credit","reset_type":"codex_rate_limits","status":"available",
            "granted_at":"2026-01-01T00:00:00Z","expires_at":"2039-01-01T00:00:00Z"}],"available_count":1}
            """
        }
        return try (
            Data(payload.utf8),
            #require(HTTPURLResponse(url: url, statusCode: status, httpVersion: nil, headerFields: nil)))
    }
}
