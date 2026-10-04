import Foundation
#if canImport(SQLite3)
import SQLite3
#elseif canImport(CSQLite3)
import CSQLite3
#endif
import Testing
@testable import CodexBarCore

struct AntigravityLocalPricingTests {
    private static let now = Date(timeIntervalSince1970: 1_787_832_000)
    private static let calendar = CostUsageBucketTimeZone.calendar(identifier: "UTC")

    private func catalog(cacheWrite: Bool = true) throws -> ModelsDevCatalog {
        // Deliberately fictitious model and prices. No pricing endpoint is called.
        let rates = cacheWrite ? #", "cache_write": 3"# : ""
        return try JSONDecoder().decode(ModelsDevCatalog.self, from: Data(#"""
        {"google":{"id":"google","models":{"gemini-fixture":{"id":"gemini-fixture",
        "cost":{"input":10,"output":20,"cache_read":2\#(rates)},"limit":{"context":1000000}}}}}
        """#.utf8))
    }

    @Test
    func `generation pricing includes cache classes and does not price an unknown model`() throws {
        let pricing = try AntigravityLocalPricing(catalog: self.catalog())
        let cost = try #require(pricing.cost(
            model: "gemini-fixture",
            tokens: .init(input: 100, cached: 20, cacheWrite: 10, output: 30),
            at: Self.now))
        #expect(abs(cost - 0.00167) < 0.00000001)
        #expect(pricing.cost(
            model: "gemini-not-priced",
            tokens: .init(input: 100, cached: 20, cacheWrite: 10, output: 30),
            at: Self.now) == nil)
        let missing = try AntigravityLocalPricing(catalog: self.catalog(cacheWrite: false))
        #expect(missing.cost(
            model: "gemini-fixture",
            tokens: .init(input: 100, cached: 20, cacheWrite: 10, output: 30),
            at: Self.now) == nil)
    }

    @Test
    func `served labels and effort variants group while unknown names stay verbatim`() {
        #expect(AntigravityLocalPricing.modelFamily("gemini-fixture-high-tiered") == "gemini-fixture")
        #expect(AntigravityLocalPricing
            .modelFamily("gemini-pro-default", label: "Gemini 3.1 Pro (High)") == "gemini-3.1-pro")
        #expect(AntigravityLocalPricing.modelFamily("gemini-pro-default", label: "Unknown") == "gemini-pro-default")
        #expect(AntigravityLocalPricing.modelFamily("Unknown Model") == "Unknown Model")
    }

    @Test
    func `priced and unknown local history retains all measured tokens without multiplying copies`() async throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("antigravity-price-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        let context = AntigravityLocalReader.Context(environment: ["HOME": root.path])
        try FileManager.default.createDirectory(at: context.cacheRoot, withIntermediateDirectories: true)
        let lines = #"""
        {"type":"usage","sessionId":"fixture","modelId":"gemini-fixture-high","timestamp":1787832000000,"input":100,"cacheRead":20,"cacheWrite":10,"output":30}
        {"type":"usage","sessionId":"fixture","modelId":"unknown","timestamp":1787832001000,"input":50,"output":10}
        """#
        try lines.write(to: context.cacheRoot.appendingPathComponent("a.jsonl"), atomically: true, encoding: .utf8)
        try lines.write(to: context.cacheRoot.appendingPathComponent("copy.jsonl"), atomically: true, encoding: .utf8)
        let pricing = try AntigravityLocalPricing(catalog: self.catalog())
        let report = try AntigravityLocalReader.makeDailyReportWithStatus(
            context: context,
            calendar: Self.calendar,
            pricing: pricing)
        #expect(report.coverage == .complete)
        let day = try #require(report.report.data.first)
        #expect(day.totalTokens == 220) // 160 priced + 60 unknown, copied once.
        #expect(try abs(#require(day.costUSD) - 0.00167) < 0.00000001)
        #expect(day.modelBreakdowns?.first(where: { $0.modelName == "unknown" })?.costUSD == nil)
        var options = CostUsageScanner.Options()
        options.cacheRoot = root.appendingPathComponent("prices")
        options.calendar = Self.calendar
        #expect(try ModelsDevCache.save(catalog: self.catalog(), fetchedAt: Self.now, cacheRoot: options.cacheRoot))
        let snapshot = try await CostUsageFetcher.loadTokenSnapshot(
            provider: .antigravity, environment: ["HOME": root.path], now: Self.now,
            allowPricingRefresh: false, refreshPricingInBackground: false, includePiSessions: false,
            scannerOptions: options)
        #expect(snapshot.last30DaysTokens == 220)
        #expect(try abs(#require(snapshot.last30DaysCostUSD) - 0.00167) < 0.00000001)
        #expect(snapshot.costProvenance == .listPriceEstimate)
    }

    @Test(arguments: [false, true])
    func `new Antigravity surfaces are discovered and copied databases count once`(customHome: Bool) throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("antigravity-stores-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        var environment = ["HOME": root.path]
        if customHome { environment["GEMINI_CLI_HOME"] = root.appendingPathComponent("custom-gemini").path }
        let context = AntigravityLocalReader.Context(environment: environment)
        let directory = AntigravityOfflineStore.geminiHomeDirectory(home: root, env: environment)
            .appendingPathComponent("antigravity-new-acp/conversations")
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        if customHome {
            try Data("must not inspect default root".utf8).write(to: root.appendingPathComponent(".gemini"))
        }
        let url = directory.appendingPathComponent("session.db")
        var database: OpaquePointer?
        #expect(sqlite3_open(url.path, &database) == SQLITE_OK)
        defer { sqlite3_close(database) }
        // Handwritten independent generation record: input 111, cache 50,
        // text output 30, reasoning 7, timestamp 2026-08-27.
        let sql = "CREATE TABLE gen_metadata (idx INTEGER PRIMARY KEY, data BLOB); " +
            "INSERT INTO gen_metadata VALUES(1,X'0A1B220A080B10642832481E50074A0D220B08C0CDC0D4061080E59A77');"
        #expect(sqlite3_exec(database, sql, nil, nil, nil) == SQLITE_OK)
        try FileManager.default.createDirectory(at: context.databaseRoots[0], withIntermediateDirectories: true)
        try FileManager.default.copyItem(at: url, to: context.databaseRoots[0].appendingPathComponent("session.db"))
        let report = try AntigravityLocalReader.makeDailyReportWithStatus(context: context, calendar: Self.calendar)
        #expect(report.coverage == .complete)
        #expect(report.report.data.first?.totalTokens == 198)
        #expect(report.report.data.first?.costUSD == nil)
    }

    @Test
    func `an invalid Gemini root blocks a false empty history`() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent("antigravity-invalid-root-\(UUID())")
        defer { try? FileManager.default.removeItem(at: root) }
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        try Data("not a directory".utf8).write(to: root.appendingPathComponent(".gemini"))
        let report = try AntigravityLocalReader.makeDailyReportWithStatus(
            context: .init(environment: ["HOME": root.path]), calendar: Self.calendar)
        #expect(report.coverage == .partial)
    }
}
