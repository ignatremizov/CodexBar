import Foundation
import Testing
@testable import CodexBar
@testable import CodexBarCore

@MainActor
struct CodexNamedAccountsTests {
    private nonisolated static let now = Date(timeIntervalSince1970: 1_800_000_000)

    @Test
    func `discovery reads only bounded regular named auth files and never changes them`() throws {
        let fixture = try NamedAccountFixture()
        defer { fixture.cleanup() }
        let first = try fixture.auth("auth.json", subject: "first")
        _ = try fixture.auth("auth-office.json", subject: "second")
        let bytes = try Data(contentsOf: first)
        try FileManager.default.createSymbolicLink(
            at: fixture.root.appendingPathComponent("auth-link.json"),
            withDestinationURL: first)
        try FileManager.default.createDirectory(
            at: fixture.root.appendingPathComponent("auth-directory.json"),
            withIntermediateDirectories: true)
        try Data(repeating: 0, count: 1_048_577).write(to: fixture.root.appendingPathComponent("auth-large.json"))
        try Data("invalid".utf8).write(to: fixture.root.appendingPathComponent("auth-invalid.json"))
        try CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
            let accounts = try CodexNamedAccountDiscovery.discover(home: fixture.root)
            #expect(Set(accounts.map(\.fileName)) == ["auth.json", "auth-office.json"])
            #expect(Set(accounts.compactMap(\.identityKey)).count == 2)
            #expect(accounts.allSatisfy(CodexNamedAccountDiscovery.stillMatches))
            #expect(try Data(contentsOf: first) == bytes)
        }
    }

    @Test
    func `subject and workspace both bind quota caches while aliases share identity`() throws {
        let fixture = try NamedAccountFixture()
        defer { fixture.cleanup() }
        let urls = try [
            fixture.auth("auth-a.json", subject: "one", workspace: "workspace-a"),
            fixture.auth("auth-alias.json", subject: "one", workspace: "workspace-a"),
            fixture.auth("auth-other-user.json", subject: "two", workspace: "workspace-a"),
            fixture.auth("auth-other-workspace.json", subject: "one", workspace: "workspace-b"),
        ]
        try CodexCredentialFileAccess.withFixtureScope(.init(roots: [fixture.root])) {
            let values = try urls.map(CodexNamedAccountDiscovery.read(fileURL:))
            #expect(values[0].identityKey == values[1].identityKey)
            #expect(values[0].id != values[1].id)
            #expect(Set(values.compactMap(\.identityKey)).count == 3)
        }
    }

    @Test
    func `disabled tools do not discover accounts or start network work`() async {
        let memory = NamedToolsMemoryStore()
        let counter = NamedToolsCounter()
        let model = self.model(memory: memory, counter: counter)
        model.discover()
        await model.tick()
        await model.checkAll(activity: false)
        #expect(counter.discoveryCount == 0)
        #expect(counter.quotaIDs.isEmpty)
        #expect(model.rows.isEmpty)
    }

    @Test
    func `provider lifecycle is idempotent and agy startup never discovers Codex credentials`() {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        let counter = NamedToolsCounter()
        let model = self.model(memory: NamedToolsMemoryStore(document), counter: counter)
        model.start(provider: .antigravity)
        model.stop(provider: .antigravity)
        #expect(counter.discoveryCount == 0)
        model.start(provider: .codex)
        model.start(provider: .codex)
        model.stop(provider: .codex)
        #expect(counter.discoveryCount == 1)
        #expect(counter.quotaIDs.isEmpty)
    }

    @Test
    func `periodic polling checks only the named selection and opening activity is independent`() async {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        document.selectedFileName = "auth-b.json"
        let counter = NamedToolsCounter()
        let model = self.model(memory: NamedToolsMemoryStore(document), counter: counter)
        model.discover()
        #expect(counter.quotaIDs.isEmpty)
        await model.tick()
        #expect(counter.quotaIDs == [Self.account("b").id])
        #expect(counter.activityCount == 0)
        #expect(model.rows.first(where: { $0.id == Self.account("a").id })?.quota == nil)
    }

    @Test
    func `failed check retains last good quota and its age without touching other accounts`() async {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        let counter = NamedToolsCounter()
        let model = self.model(memory: NamedToolsMemoryStore(document), counter: counter)
        model.discover()
        await model.refreshQuota(id: Self.account("a").id)
        let prior = model.rows[0].quota
        counter.failQuota = true
        await model.refreshQuota(id: Self.account("a").id)
        #expect(model.rows[0].quota == prior)
        #expect(model.rows[0].quota?.fetchedAt == Self.now)
        #expect(model.rows[0].quotaError != nil)
        #expect(model.rows[1].quota == nil)
        #expect(model.rows[1].quotaError == nil)
    }

    @Test
    func `replaced account never hydrates another subject or unknown identity from cache`() throws {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        try document.accounts[#require(Self.account("a").identityKey)] = CodexNamedCachedState(quota: Self.quota)
        let counter = NamedToolsCounter()
        let model = self.model(memory: NamedToolsMemoryStore(document), counter: counter)
        model.discover()
        #expect(model.rows[0].quota != nil)
        #expect(model.rows[0].restored)
        counter.accounts = [
            CodexNamedAccount(fileURL: Self.account("a").fileURL, fingerprint: "changed", identityKey: nil),
        ]
        model.discover()
        #expect(model.rows.count == 1)
        #expect(model.rows[0].quota == nil)
        #expect(!model.rows[0].restored)
    }

    @Test
    func `late quota result after disabling tools is discarded`() async {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        let memory = NamedToolsMemoryStore(document)
        let gate = NamedQuotaGate()
        let counter = NamedToolsCounter()
        var dependencies = self.dependencies(counter: counter)
        dependencies.quota = { _ in await gate.wait() }
        let model = CodexNamedAccountsModel(
            home: URL(fileURLWithPath: "/synthetic"),
            temporaryRoot: URL(fileURLWithPath: "/synthetic"),
            persistence: memory,
            dependencies: dependencies)
        model.discover()
        let request = Task { await model.refreshQuota(id: Self.account("a").id) }
        while await !(gate.started) {
            await Task.yield()
        }
        model.setEnabled(false)
        await gate.finish(Self.quota)
        await request.value
        #expect(model.rows.isEmpty)
        #expect(memory.document.accounts.isEmpty)
    }

    @Test
    func `account order persists reorders without network checks and tolerates missing or new files`() {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        document.selectedFileName = "auth-b.json"
        document.accountOrder = ["auth-missing.json", "auth-c.json", "auth-a.json"]
        let memory = NamedToolsMemoryStore(document)
        let counter = NamedToolsCounter()
        counter.accounts = [Self.account("a"), Self.account("b"), Self.account("c")]
        let model = self.model(memory: memory, counter: counter)
        model.discover()
        #expect(model.rows.map(\.account.fileName) == ["auth-c.json", "auth-a.json", "auth-b.json"])
        #expect(model.selectedID == Self.account("b").id)
        #expect(counter.quotaIDs.isEmpty)
        model.moveAccount(fileName: "auth-b.json", offset: -1)
        #expect(model.rows.map(\.account.fileName) == ["auth-c.json", "auth-b.json", "auth-a.json"])
        #expect(model.selectedID == Self.account("b").id)
        #expect(memory.document.accountOrder.prefix(3) == ["auth-c.json", "auth-b.json", "auth-a.json"])
        #expect(counter.quotaIDs.isEmpty)
    }

    @Test
    func `version 1 account tools document decodes cleanly without new optional keys`() throws {
        let legacyJSON = """
        {"accounts":{},"agyCredentialFile":"","agyExecutable":"agy","agyGeminiModel":"",\
        "agyRecordKeys":{},"agyThirdPartyModel":"","codexExecutable":"codex","codexModel":"",\
        "discoveryEnabled":true,"selectedFileName":"auth.json","showFileNames":true,"version":1,"warmups":{}}
        """
        let decoded = try JSONDecoder().decode(NativeAccountToolsDocument.self, from: Data(legacyJSON.utf8))
        #expect(decoded.version == 1)
        #expect(decoded.accountOrder.isEmpty)
        #expect(decoded.agyArgonModel.isEmpty)
        #expect(decoded.discoveryEnabled)
    }

    @Test
    func `malformed or unsavable state disables all further account work`() async {
        let memory = NamedToolsMemoryStore()
        memory.failSave = true
        let counter = NamedToolsCounter()
        let model = self.model(memory: memory, counter: counter)
        model.setEnabled(true)
        await model.tick()
        #expect(model.storageError != nil)
        #expect(counter.discoveryCount == 0)
        #expect(counter.quotaIDs.isEmpty)
        memory.failLoad = true
        let second = self.model(memory: memory, counter: counter)
        #expect(second.storageError != nil)
        #expect(!second.document.discoveryEnabled)
    }

    @Test
    func `cache file is private contains no credential path or identity text and respects retention`() throws {
        let fixture = try NamedAccountFixture()
        defer { fixture.cleanup() }
        let url = fixture.root.appendingPathComponent("tools.json")
        let store = FileNativeAccountToolsStore(fileURL: url)
        var document = NativeAccountToolsDocument()
        document.accounts[String(repeating: "a", count: 64)] = CodexNamedCachedState(quota: Self.quota)
        try store.save(document)
        let text = try String(contentsOf: url, encoding: .utf8)
        #expect(!text.contains(fixture.root.path))
        #expect(!text.contains("access_token"))
        #expect(!text.contains("subject"))
        #expect(try (FileManager.default.attributesOfItem(atPath: url.path)[.posixPermissions] as? NSNumber)?
            .intValue == 0o600)
        var loaded = try store.load()
        #expect(loaded.accounts.count == 1)
        loaded.prune(now: Self.now.addingTimeInterval(31 * 86400))
        #expect(loaded.accounts.isEmpty)
    }

    @Test
    func `manual warmup persists the claim before sending and never enables schedules`() async throws {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        document.selectedFileName = "auth-a.json"
        document.codexModel = "fixture-model"
        let memory = NamedToolsMemoryStore(document)
        let counter = NamedToolsCounter()
        let account = Self.account("a")
        let driver = try NamedWarmupDriver(identity: #require(account.identityKey), now: Self.now) {
            #expect(memory.document.warmups.values.first?.inFlight?.kind == .manual)
            #expect(memory.document.warmups.values.first?.lastAttemptAt == Self.now)
        }
        var dependencies = self.dependencies(counter: counter)
        dependencies.warmupDriver = { _ in driver }
        let model = CodexNamedAccountsModel(
            home: URL(fileURLWithPath: "/synthetic"),
            temporaryRoot: URL(fileURLWithPath: "/synthetic"),
            persistence: memory,
            dependencies: dependencies)
        model.discover()
        await model.tickWarmups()
        #expect(await driver.sends == 0)
        model.runtimeProviders.insert(.codex)
        model.ping(pool: .codex, accountID: account.id)
        model.stop(provider: .antigravity)
        await model.warmupTask?.value
        #expect(await driver.sends == 1)
        let record = try #require(memory.document.warmups.values.first)
        #expect(record.status == .verified)
        #expect(!record.preferences.weeklyEnabled)
        #expect(!record.preferences.dailyEnabled)
        #expect(record.inFlight == nil)
        // An alias of the same subject/workspace cannot bypass the shared cooldown.
        let alias = CodexNamedAccount(
            fileURL: URL(fileURLWithPath: "/synthetic/auth-alias.json"),
            fingerprint: "alias-fingerprint",
            identityKey: account.identityKey)
        counter.accounts.append(alias)
        model.discover()
        model.ping(pool: .codex, accountID: alias.id)
        await model.warmupTask?.value
        #expect(await driver.sends == 1)
        #expect(memory.document.warmups.count == 1)
    }

    @Test
    func `failed durable warmup claim cannot prepare or send a subprocess`() async throws {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        document.selectedFileName = "auth-a.json"
        let memory = NamedToolsMemoryStore(document)
        let counter = NamedToolsCounter()
        let driver = try NamedWarmupDriver(identity: #require(Self.account("a").identityKey), now: Self.now) {
            Issue.record("An unsaved request reached sendPing")
        }
        var dependencies = self.dependencies(counter: counter)
        dependencies.warmupDriver = { _ in driver }
        let model = CodexNamedAccountsModel(
            home: URL(fileURLWithPath: "/synthetic"),
            temporaryRoot: URL(fileURLWithPath: "/synthetic"),
            persistence: memory,
            dependencies: dependencies)
        model.discover()
        memory.failSave = true
        model.runtimeProviders.insert(.codex)
        model.ping(pool: .codex, accountID: Self.account("a").id)
        await model.warmupTask?.value
        #expect(await driver.preparations == 0)
        #expect(await driver.sends == 0)
        #expect(model.storageError != nil)
    }

    @Test
    func `model edits pause identity consent and schedules can be disabled without credentials`() async throws {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        document.selectedFileName = "auth-a.json"
        document.codexModel = "fixture-model"
        let memory = NamedToolsMemoryStore(document)
        let counter = NamedToolsCounter()
        let driver = try NamedWarmupDriver(identity: #require(Self.account("a").identityKey), now: Self.now) {}
        var dependencies = self.dependencies(counter: counter)
        dependencies.warmupDriver = { _ in driver }
        let model = CodexNamedAccountsModel(
            home: URL(fileURLWithPath: "/synthetic"),
            temporaryRoot: URL(fileURLWithPath: "/synthetic"),
            persistence: memory,
            dependencies: dependencies)
        model.discover()
        var preferences = NativeWarmupPreferences()
        preferences.weeklyEnabled = true
        await model.confirmWarmup(pool: .codex, accountID: Self.account("a").id, preferences: preferences)
        #expect(await driver.sends == 0)
        #expect(memory.document.warmups.values.first?.preferences.weeklyEnabled == true)
        model.configure(executable: "codex", model: "fixture-other-model", showFileNames: false)
        #expect(memory.document.warmups.values.first?.paused == true)
        #expect(memory.document.warmups.values.first?.status == .bindingChanged)
        counter.failQuota = true
        model.disableWarmups(pool: .codex, accountID: Self.account("a").id)
        #expect(memory.document.warmups.values.first?.preferences.weeklyEnabled == false)
        #expect(await driver.sends == 0)
    }

    @Test
    func `manual global refresh mode does not poll named accounts on first tick`() async {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        let counter = NamedToolsCounter()
        let model = self.model(memory: NamedToolsMemoryStore(document), counter: counter)
        model.pollInterval = .infinity
        model.discover()
        await model.tick()
        #expect(counter.quotaIDs.isEmpty)
    }

    @Test
    func `an explicit None selection survives discovery and stops periodic account requests`() async {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        let counter = NamedToolsCounter()
        let model = self.model(memory: NamedToolsMemoryStore(document), counter: counter)
        model.discover()
        model.select("")
        model.discover()
        await model.tick()
        #expect(model.selectedID == nil)
        #expect(model.document.selectedFileName?.isEmpty == true)
        #expect(counter.quotaIDs.isEmpty)
    }

    @Test
    func `live dependency factory rejects tests without all explicit filesystem roots`() {
        #expect(throws: CodexAccountActivityError.self) {
            try NativeAccountToolsFactory.namedAccounts(environment: [:])
        }
    }

    @Test
    func `changing the executable rejects an old activity result even if cancellation is ignored`() async throws {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        let memory = NamedToolsMemoryStore(document)
        let gate = NamedActivityGate()
        let counter = NamedToolsCounter()
        var dependencies = self.dependencies(counter: counter)
        dependencies.activity = { _, _, _ in await gate.wait() }
        let model = CodexNamedAccountsModel(
            home: URL(fileURLWithPath: "/synthetic"),
            temporaryRoot: URL(fileURLWithPath: "/synthetic"),
            persistence: memory,
            dependencies: dependencies)
        model.discover()
        let request = Task { await model.refreshActivity(id: Self.account("a").id) }
        let deadline = ContinuousClock.now.advanced(by: .seconds(5))
        while await !(gate.started), ContinuousClock.now < deadline {
            await Task.yield()
        }
        try #require(await gate.started)
        model.configure(executable: "/fixture/replacement", model: "fixture-model", showFileNames: false)
        try await gate.finish(CodexAccountActivity(summary: .init(lifetimeTokens: 42), dailyUsageBuckets: []))
        await request.value
        #expect(model.rows.allSatisfy { $0.activity == nil })
        #expect(memory.document.accounts.values.allSatisfy { $0.activity == nil })
    }

    @Test
    func `disabling during a suspended monitor never restores stale automatic consent`() async throws {
        var document = NativeAccountToolsDocument()
        document.discoveryEnabled = true
        document.selectedFileName = "auth-a.json"
        let memory = NamedToolsMemoryStore(document)
        let counter = NamedToolsCounter()
        let binding = try NativeWarmupBinding(
            provider: .codex,
            pool: .codex,
            identity: #require(Self.account("a").identityKey),
            model: "fixture-model",
            executablePath: "/fixture/codex",
            executableFingerprint: "fixture-binary")
        let driver = NamedMonitorDriver(binding: binding, now: Self.now, suspendOnBindingRead: 2)
        var dependencies = self.dependencies(counter: counter)
        dependencies.warmupDriver = { _ in driver }
        let model = CodexNamedAccountsModel(
            home: URL(fileURLWithPath: "/synthetic"),
            temporaryRoot: URL(fileURLWithPath: "/synthetic"),
            persistence: memory,
            dependencies: dependencies)
        model.discover()
        model.runtimeProviders.insert(.codex)
        var preferences = NativeWarmupPreferences()
        preferences.weeklyEnabled = true
        let confirmation = Task {
            await model.confirmWarmup(pool: .codex, accountID: Self.account("a").id, preferences: preferences)
        }
        let deadline = ContinuousClock.now.advanced(by: .seconds(5))
        while await !(driver.suspended), ContinuousClock.now < deadline {
            await Task.yield()
        }
        try #require(await driver.suspended)
        model.disableWarmups(pool: .codex, accountID: Self.account("a").id)
        await driver.replaceIdentityAndResume()
        await confirmation.value
        #expect(memory.document.warmups.values.first?.preferences.weeklyEnabled == false)
        #expect(memory.document.warmups.values.first?.status == .off)
        #expect(await driver.preparations == 0)
        #expect(await driver.sends == 0)
    }

    @Test
    func `an agy identity replacement pauses the original schedule without creating a new record`() async throws {
        var document = NativeAccountToolsDocument()
        document.agyCredentialFile = "/fixture/native-agy.json"
        document.agyGeminiModel = "gemini-fixture"
        let memory = NamedToolsMemoryStore(document)
        let counter = NamedToolsCounter()
        let driver = NamedMonitorDriver(
            binding: NativeWarmupBinding(
                provider: .antigravity,
                pool: .gemini,
                identity: "original-fixture",
                model: "gemini-fixture",
                executablePath: "/fixture/agy",
                executableFingerprint: "fixture-binary"),
            now: Self.now)
        var dependencies = self.dependencies(counter: counter)
        dependencies.warmupDriver = { _ in driver }
        let model = CodexNamedAccountsModel(
            home: URL(fileURLWithPath: "/synthetic"),
            temporaryRoot: URL(fileURLWithPath: "/synthetic"),
            persistence: memory,
            dependencies: dependencies)
        model.runtimeProviders.insert(.antigravity)
        var preferences = NativeWarmupPreferences()
        preferences.weeklyEnabled = true
        await model.confirmWarmup(pool: .gemini, accountID: nil, preferences: preferences)
        let originalKey = try #require(model.document.agyRecordKeys[NativeWarmupPool.gemini.rawValue])
        model.document.warmups[originalKey]?.observedWeeklyReset = Self.now.addingTimeInterval(-120)
        await driver.replaceIdentityAndResume()
        await model.tickWarmups()
        await model.warmupTask?.value
        #expect(model.document.warmups.count == 1)
        #expect(model.document.warmups[originalKey]?.paused == true)
        #expect(model.document.warmups[originalKey]?.status == .bindingChanged)
        #expect(await driver.sends == 0)
    }

    private func model(memory: NamedToolsMemoryStore, counter: NamedToolsCounter) -> CodexNamedAccountsModel {
        CodexNamedAccountsModel(
            home: URL(fileURLWithPath: "/synthetic"),
            temporaryRoot: URL(fileURLWithPath: "/synthetic"),
            persistence: memory,
            dependencies: self.dependencies(counter: counter))
    }

    private func dependencies(counter: NamedToolsCounter) -> CodexNamedAccountsModel.Dependencies {
        .init(
            discover: { _ in counter.discovered(); return counter.accounts },
            matches: { account in counter.accounts.contains(account) },
            quota: { account in
                counter.queried(account.id)
                if counter.failQuota { throw CodexNamedAccountError.invalidResponse }
                return Self.quota
            },
            activity: { _, _, _ in
                counter.queriedActivity()
                throw CodexNamedAccountError.invalidResponse
            },
            now: { Self.now })
    }

    fileprivate nonisolated static func account(_ name: String) -> CodexNamedAccount {
        CodexNamedAccount(
            fileURL: URL(fileURLWithPath: "/synthetic/auth-\(name).json"),
            fingerprint: "fingerprint-\(name)",
            identityKey: String(repeating: name, count: 64))
    }

    private nonisolated static var quota: CodexNamedQuota {
        .init(
            session: nil,
            weekly: .init(
                usedPercent: 12,
                windowMinutes: 10080,
                resetsAt: now.addingTimeInterval(86400),
                resetDescription: nil),
            fetchedAt: now)
    }
}

private final class NamedToolsMemoryStore: NativeAccountToolsStoring, @unchecked Sendable {
    var document: NativeAccountToolsDocument
    var failLoad = false
    var failSave = false

    init(_ document: NativeAccountToolsDocument = NativeAccountToolsDocument()) { self.document = document }
    func load() throws -> NativeAccountToolsDocument {
        if self.failLoad { throw NativeAccountToolsStorageError.invalid }
        return self.document
    }

    func save(_ document: NativeAccountToolsDocument) throws {
        if self.failSave { throw NativeAccountToolsStorageError.invalid }
        self.document = document
    }
}

/// These fixture dependencies are called only by the main-actor model; no production IO.
private final class NamedToolsCounter: @unchecked Sendable {
    var accounts = [CodexNamedAccountsTests.account("a"), CodexNamedAccountsTests.account("b")]
    var discoveryCount = 0
    var quotaIDs: [String] = []
    var activityCount = 0
    var failQuota = false
    func discovered() { self.discoveryCount += 1 }
    func queried(_ id: String) { self.quotaIDs.append(id) }
    func queriedActivity() { self.activityCount += 1 }
}

private actor NamedQuotaGate {
    var started = false
    private var continuation: CheckedContinuation<CodexNamedQuota, Never>?
    func wait() async -> CodexNamedQuota {
        await withCheckedContinuation { self.continuation = $0; self.started = true }
    }

    func finish(_ quota: CodexNamedQuota) { self.continuation?.resume(returning: quota); self.continuation = nil }
}

private actor NamedActivityGate {
    var started = false
    private var continuation: CheckedContinuation<CodexAccountActivity, Never>?
    func wait() async -> CodexAccountActivity {
        await withCheckedContinuation { self.continuation = $0; self.started = true }
    }

    func finish(_ activity: CodexAccountActivity) {
        self.continuation?.resume(returning: activity)
        self.continuation = nil
    }
}

private actor NamedMonitorDriver: NativeWarmupDriver {
    var binding: NativeWarmupBinding
    let now: Date
    let suspendOnBindingRead: Int?
    var bindingReads = 0
    var preparations = 0
    var sends = 0
    var suspended = false
    private var continuation: CheckedContinuation<Void, Never>?

    init(binding: NativeWarmupBinding, now: Date, suspendOnBindingRead: Int? = nil) {
        self.binding = binding
        self.now = now
        self.suspendOnBindingRead = suspendOnBindingRead
    }

    func currentBinding() async -> NativeWarmupBinding {
        self.bindingReads += 1
        if self.bindingReads == self.suspendOnBindingRead {
            await withCheckedContinuation { self.continuation = $0; self.suspended = true }
        }
        return self.binding
    }

    func replaceIdentityAndResume() {
        self.binding = NativeWarmupBinding(
            provider: self.binding.provider,
            pool: self.binding.pool,
            identity: "replacement-fixture",
            model: self.binding.model,
            executablePath: self.binding.executablePath,
            executableFingerprint: self.binding.executableFingerprint)
        self.continuation?.resume()
        self.continuation = nil
    }

    func prepare() { self.preparations += 1 }
    func sendPing() -> Bool { self.sends += 1; return true }
    func cleanup() {}
    func readQuota() -> NativeWarmupQuota {
        NativeWarmupQuota(binding: self.binding, usage: UsageSnapshot(
            primary: RateWindow(
                usedPercent: 0,
                windowMinutes: 300,
                resetsAt: self.now.addingTimeInterval(18000),
                resetDescription: nil),
            secondary: RateWindow(
                usedPercent: 20,
                windowMinutes: 10080,
                resetsAt: self.now.addingTimeInterval(604_800),
                resetDescription: nil),
            updatedAt: self.now))
    }
}

private actor NamedWarmupDriver: NativeWarmupDriver {
    let binding: NativeWarmupBinding
    let now: Date
    let beforeSend: @MainActor @Sendable () -> Void
    var sends = 0
    var preparations = 0
    init(identity: String, now: Date, beforeSend: @escaping @MainActor @Sendable () -> Void) {
        self.binding = NativeWarmupBinding(
            provider: .codex,
            pool: .codex,
            identity: identity,
            model: "fixture-model",
            executablePath: "/synthetic/codex",
            executableFingerprint: "fixture-binary")
        self.now = now
        self.beforeSend = beforeSend
    }

    func currentBinding() -> NativeWarmupBinding { self.binding }
    func prepare() { self.preparations += 1 }
    func readQuota() -> NativeWarmupQuota {
        NativeWarmupQuota(binding: self.binding, quota: CodexNamedQuota(
            session: nil,
            weekly: RateWindow(
                usedPercent: 0,
                windowMinutes: 10080,
                resetsAt: self.now.addingTimeInterval(604_800),
                resetDescription: nil),
            fetchedAt: self.now))
    }

    func sendPing() async -> Bool {
        await self.beforeSend()
        self.sends += 1
        return true
    }

    func cleanup() {}
}

private struct NamedAccountFixture {
    let root: URL
    init() throws {
        let base = ProcessInfo.processInfo.environment["CODEXBAR_RECOVERY_FIXTURE_ROOT"]
            .map { URL(fileURLWithPath: $0, isDirectory: true) } ?? FileManager.default.temporaryDirectory
        self.root = base.appendingPathComponent("named-account-test-\(UUID())")
        try FileManager.default.createDirectory(at: self.root, withIntermediateDirectories: true)
    }

    func cleanup() { try? FileManager.default.removeItem(at: self.root) }
    func auth(_ name: String, subject: String, workspace: String = "workspace") throws -> URL {
        let claims = try JSONEncoder().encode(["sub": subject]).base64EncodedString()
            .replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_")
            .replacingOccurrences(of: "=", with: "")
        let data = try JSONSerialization.data(withJSONObject: [
            "tokens": [
                "access_token": "fixture-access",
                "refresh_token": "fixture-refresh",
                "id_token": "fixture.\(claims).signature",
                "account_id": workspace,
            ],
        ])
        let url = self.root.appendingPathComponent(name)
        try data.write(to: url)
        return url
    }
}
