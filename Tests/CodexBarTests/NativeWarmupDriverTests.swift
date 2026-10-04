import Foundation
import Testing
@testable import CodexBarCore

struct NativeWarmupDriverTests {
    private let now = Date(timeIntervalSince1970: 2_000_000_000)

    @Test
    func `executor sends only once and verifies a fresh identity bound result`() async throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding)
        let permit = try self.claim(&record, binding: binding)
        let driver = NativeWarmupFakeDriver(binding: binding, quota: NativeWarmupFixture.quota(binding, now: self.now))
        let now = self.now
        let outcome = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
        #expect(outcome.status == .verified)
        #expect(await driver.calls == ["binding", "prepare", "quota", "binding", "ping", "quota", "binding", "cleanup"])
        let second = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
        #expect(second.status == .interrupted)
        #expect(await driver.pings == 1)
        NativeWarmupPolicy.finish(&record, permit: permit, outcome: outcome)
        #expect(record.inFlight == nil)
        #expect(record.status == .verified)
    }

    @Test(arguments: [20.0, 100.0, Double.nan])
    func `preflight skips active exhausted or unknown quota without a model request`(used: Double) async throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding)
        let permit = try self.claim(&record, binding: binding)
        let driver = NativeWarmupFakeDriver(
            binding: binding,
            quota: NativeWarmupFixture.quota(binding, now: self.now, weeklyUsed: used))
        let now = self.now
        let outcome = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
        let expected: NativeWarmupStatus = used.isNaN ? .quotaUnknown : used == 100 ? .skippedExhausted : .skippedActive
        #expect(outcome.status == expected)
        #expect(await driver.pings == 0)
        #expect(await driver.calls.last == "cleanup")
    }

    @Test
    func `stale cached quota cannot authorize a send`() async throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding)
        let permit = try self.claim(&record, binding: binding)
        let driver = NativeWarmupFakeDriver(
            binding: binding,
            quota: NativeWarmupFixture.quota(binding, now: self.now.addingTimeInterval(-61)))
        let now = self.now
        let result = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
        #expect(result.status == .quotaUnknown)
        #expect(await driver.pings == 0)
    }

    @Test
    func `ambiguous send failures pause and do not leak error text or retry`() async throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding)
        let permit = try self.claim(&record, binding: binding)
        let driver = NativeWarmupFakeDriver(
            binding: binding,
            quota: NativeWarmupFixture.quota(binding, now: self.now),
            failSend: true)
        let now = self.now
        let result = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
        NativeWarmupPolicy.finish(&record, permit: permit, outcome: result)
        #expect(record.paused)
        #expect(record.status == .ambiguous)
        #expect(await driver.pings == 1)
        let encoded = try #require(String(bytes: JSONEncoder().encode(record), encoding: .utf8))
        #expect(!encoded.contains("private-error-fixture"))
        #expect(await driver.calls.last == "cleanup")
    }

    @Test
    func `post send verification failure cannot be reported as success`() async throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding)
        let permit = try self.claim(&record, binding: binding)
        let driver = NativeWarmupFakeDriver(
            binding: binding,
            quota: NativeWarmupFixture.quota(binding, now: self.now),
            staleVerification: true)
        let now = self.now
        let result = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
        #expect(result.status == .verificationFailed)
        #expect(result.mustPause)
        #expect(result.verifiedQuota == nil)
        #expect(await driver.pings == 1)
    }

    @Test
    func `failed private workspace cleanup is reported and pauses further sends`() async throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding)
        let permit = try self.claim(&record, binding: binding)
        let driver = NativeWarmupFakeDriver(
            binding: binding,
            quota: NativeWarmupFixture.quota(binding, now: self.now),
            failCleanup: true)
        let now = self.now
        let result = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
        #expect(result.status == .cleanupFailed)
        #expect(result.mustPause)
        #expect(await driver.pings == 1)
        NativeWarmupPolicy.finish(&record, permit: permit, outcome: result)
        #expect(record.paused)
    }

    @Test
    func `identity changes between preflight and sending stop the operation`() async throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding)
        let permit = try self.claim(&record, binding: binding)
        let driver = NativeWarmupFakeDriver(
            binding: binding,
            quota: NativeWarmupFixture.quota(binding, now: self.now),
            changeBinding: true)
        let now = self.now
        let result = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { now })
        #expect(result.status == .bindingChanged)
        #expect(await driver.pings == 0)
    }

    @Test
    func `slow preflight cannot turn daily catchup into a late send`() async throws {
        let binding = NativeWarmupFixture.binding(provider: .antigravity)
        var record = try NativeWarmupFixture.record(binding, daily: true)
        let calendar = NativeWarmupFixture.calendar()
        let target = try #require(NativeWarmupPolicy.dailyTarget(time: "06:30", day: self.now, calendar: calendar))
        let permit = try NativeWarmupPolicy.claim(
            &record,
            current: binding,
            now: target,
            calendar: calendar) { _ in }
        let late = target.addingTimeInterval(600)
        let driver = NativeWarmupFakeDriver(binding: binding, quota: NativeWarmupFixture.quota(binding, now: late))
        let result = await NativeWarmupExecutor.execute(permit: permit, driver: driver, now: { late })
        #expect(result.status == .missedWindow)
        #expect(await driver.pings == 0)
    }

    @Test
    func `a known active antigravity session is skipped even when the meter rounds to zero`() throws {
        let binding = NativeWarmupFixture.binding(provider: .antigravity)
        var record = try NativeWarmupFixture.record(binding)
        record.verifiedSessionReset = self.now.addingTimeInterval(17940)
        let permit = try self.claim(&record, binding: binding)
        #expect(NativeWarmupFixture.quota(binding, now: self.now).preflight(permit: permit, now: self.now)
            == .skippedActive)
    }

    @Test
    func `codex command is explicit minimal ephemeral and cannot inherit user config`() throws {
        let arguments = try NativeWarmupCodexDriver.pingArguments(
            model: "fixture-model",
            catalogue: URL(fileURLWithPath: "/fixture/with spaces/catalogue.json"))
        #expect(arguments.last == "ping")
        #expect(arguments.contains("--ignore-user-config"))
        #expect(arguments.contains("--ephemeral"))
        #expect(arguments.contains("read-only"))
        #expect(arguments.contains("approval_policy=\"never\""))
        #expect(arguments.contains("features.shell_tool=false"))
        #expect(arguments.contains("features.hooks=false"))
        #expect(arguments.contains("features.skip_host_skill_discovery=true"))
        #expect(arguments.contains("instructions=\"\""))
        #expect(arguments.contains("developer_instructions=\"\""))
        #expect(arguments.contains("model_catalog_json=\"/fixture/with spaces/catalogue.json\""))
        let escaped = try NativeWarmupCodexDriver.pingArguments(
            model: "fixture-model",
            catalogue: URL(fileURLWithPath: "/fixture/quote\"back\\slash/catalogue.json"))
        #expect(escaped.contains(#"model_catalog_json="/fixture/quote\"back\\slash/catalogue.json""#))
        #expect(throws: NativeWarmupError.self) {
            try NativeWarmupCodexDriver.pingArguments(
                model: "",
                catalogue: URL(fileURLWithPath: "/fixture/models.json"))
        }
    }

    private func claim(
        _ record: inout NativeWarmupRecord,
        binding: NativeWarmupBinding) throws -> NativeWarmupPermit
    {
        try NativeWarmupPolicy.claim(
            &record,
            current: binding,
            now: self.now,
            calendar: NativeWarmupFixture.calendar(),
            manual: true) { _ in }
    }
}

private actor NativeWarmupFakeDriver: NativeWarmupDriver {
    let binding: NativeWarmupBinding
    let quota: NativeWarmupQuota
    let failSend: Bool
    let staleVerification: Bool
    let changeBinding: Bool
    let failCleanup: Bool
    var calls: [String] = []
    var pings = 0
    var bindingReads = 0

    init(
        binding: NativeWarmupBinding,
        quota: NativeWarmupQuota,
        failSend: Bool = false,
        staleVerification: Bool = false,
        changeBinding: Bool = false,
        failCleanup: Bool = false)
    {
        self.binding = binding
        self.quota = quota
        self.failSend = failSend
        self.staleVerification = staleVerification
        self.changeBinding = changeBinding
        self.failCleanup = failCleanup
    }

    func currentBinding() -> NativeWarmupBinding {
        self.calls.append("binding")
        self.bindingReads += 1
        if self.changeBinding, self.bindingReads > 1 {
            return NativeWarmupFixture.binding(provider: .antigravity)
        }
        return self.binding
    }

    func prepare() { self.calls.append("prepare") }

    func readQuota() -> NativeWarmupQuota {
        self.calls.append("quota")
        if self.staleVerification, self.pings > 0 {
            return NativeWarmupFixture.quota(
                self.binding,
                now: self.quota.usage.updatedAt.addingTimeInterval(-120))
        }
        return self.quota
    }

    func sendPing() throws -> Bool {
        self.calls.append("ping")
        self.pings += 1
        if self.failSend {
            throw NSError(domain: "private-error-fixture", code: 1)
        }
        return true
    }

    func cleanup() throws {
        self.calls.append("cleanup")
        if self.failCleanup { throw NativeWarmupError.cleanupFailed }
    }
}
