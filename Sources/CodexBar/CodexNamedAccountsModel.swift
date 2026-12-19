import CodexBarCore
import Foundation
import Observation

@MainActor
@Observable
final class CodexNamedAccountsModel {
    struct Row: Identifiable {
        var account: CodexNamedAccount
        var quota: CodexNamedQuota?
        var activity: CodexAccountActivity?
        var activityFetchedAt: Date?
        var restored = false
        var quotaError: String?
        var activityError: String?
        var checkingQuota = false
        var checkingActivity = false
        var id: String {
            self.account.id
        }
    }

    struct Dependencies: Sendable {
        var discover: @Sendable (URL) throws -> [CodexNamedAccount] = CodexNamedAccountDiscovery.discover
        var matches: @Sendable (CodexNamedAccount) -> Bool = CodexNamedAccountDiscovery.stillMatches
        var quota: @MainActor @Sendable (CodexNamedAccount) async throws -> CodexNamedQuota = { account in
            try await CodexNamedQuota.fetch(account: account)
        }

        var activity: @MainActor @Sendable (String, CodexNamedAccount, URL) async throws -> CodexAccountActivity
        var activitySource: @Sendable (String) throws -> String = { "fixture-source:\($0)" }
        var now: @Sendable () -> Date = Date.init
        var calendar: @Sendable () -> Calendar = { .current }
        var warmupDriver: @Sendable (NativeWarmupSelection) async throws -> any NativeWarmupDriver = { _ in
            throw NativeWarmupError.unavailable
        }
    }

    private(set) var rows: [Row] = []
    var document: NativeAccountToolsDocument
    private(set) var storageError: String?
    private(set) var discoveryError: String?
    @ObservationIgnored private let home: URL
    @ObservationIgnored let temporaryRoot: URL
    @ObservationIgnored let persistence: any NativeAccountToolsStoring
    @ObservationIgnored let dependencies: Dependencies
    @ObservationIgnored private var timer: Task<Void, Never>?
    @ObservationIgnored private var epoch = UUID()
    @ObservationIgnored private var quotaInFlight: Set<String> = []
    @ObservationIgnored private var activityInFlight: Set<String> = []
    @ObservationIgnored private var activityTasks: [String: Task<CodexAccountActivity, Error>] = [:]
    @ObservationIgnored private var activityEpoch = UUID()
    @ObservationIgnored private var lastPoll: Date?
    var runtimeProviders: Set<NativeWarmupProvider> = []
    @ObservationIgnored var warmupTask: Task<Void, Never>?
    @ObservationIgnored var warmupMonitorDates: [String: Date] = [:]
    @ObservationIgnored var warmupConfigurationRevisions: [NativeWarmupPool: UUID] = [
        .codex: UUID(),
        .gemini: UUID(),
        .geminiArgon: UUID(),
        .thirdParty: UUID(),
    ]
    @ObservationIgnored var warmupOperationPool: NativeWarmupPool?
    @ObservationIgnored var warmupMonitorTask: Task<Void, Never>?
    @ObservationIgnored var warmupMonitorPool: NativeWarmupPool?
    var warmupBusy = false
    var warmupNotice: String?
    var pollInterval: TimeInterval = 300

    deinit {
        self.timer?.cancel()
        self.warmupTask?.cancel()
        self.warmupMonitorTask?.cancel()
        for task in self.activityTasks.values {
            task.cancel()
        }
    }

    init(
        home: URL,
        temporaryRoot: URL,
        persistence: any NativeAccountToolsStoring,
        dependencies: Dependencies)
    {
        self.home = home
        self.temporaryRoot = temporaryRoot
        self.persistence = persistence
        self.dependencies = dependencies
        do {
            var document = try persistence.load()
            document.prune(now: dependencies.now())
            var recovered = false
            for key in document.warmups.keys where document.warmups[key]?.inFlight != nil {
                NativeWarmupPolicy.recover(&document.warmups[key, default: NativeWarmupRecord()])
                recovered = true
            }
            if recovered { try persistence.save(document) }
            self.document = document
        } catch {
            self.document = NativeAccountToolsDocument()
            self.storageError = NativeAccountToolsStorageError.invalid.localizedDescription
        }
    }

    var selectedID: String? {
        self.rows.first(where: { $0.account.fileName == self.document.selectedFileName })?.id
    }

    func setEnabled(_ enabled: Bool) {
        guard self.storageError == nil else { return }
        if !enabled {
            self.invalidateWarmup(pool: .codex)
            for task in self.activityTasks.values {
                task.cancel()
            }
        }
        self.epoch = UUID()
        self.document.discoveryEnabled = enabled
        guard self.persist() else { return }
        if enabled {
            self.discover()
        } else {
            self.rows = []
        }
        self.lastPoll = nil
    }

    func select(_ id: String) {
        if id.isEmpty {
            self.document.selectedFileName = ""
            _ = self.persist()
            self.lastPoll = nil
            return
        }
        guard let row = self.rows.first(where: { $0.id == id }) else { return }
        self.document.selectedFileName = row.account.fileName
        _ = self.persist()
        self.lastPoll = nil
    }

    func configure(executable: String, model: String, showFileNames: Bool) {
        guard self.storageError == nil else { return }
        if executable != self.document.codexExecutable {
            self.activityEpoch = UUID()
            for task in self.activityTasks.values {
                task.cancel()
            }
            for index in self.rows.indices {
                self.rows[index].activity = nil
                self.rows[index].activityFetchedAt = nil
            }
            for key in self.document.accounts.keys {
                self.document.accounts[key]?.activity = nil
                self.document.accounts[key]?.activityFetchedAt = nil
                self.document.accounts[key]?.activitySource = nil
            }
        }
        if executable != self.document.codexExecutable || model != self.document.codexModel {
            self.pauseWarmups(provider: .codex)
        }
        self.document.codexExecutable = executable.trimmingCharacters(in: .whitespacesAndNewlines)
        self.document.codexModel = model.trimmingCharacters(in: .whitespacesAndNewlines)
        self.document.showFileNames = showFileNames
        _ = self.persist()
    }

    func setAccountOrder(_ fileNames: [String]) {
        guard self.storageError == nil else { return }
        var seen = Set<String>()
        let valid = fileNames.filter { name in
            name.hasPrefix("auth") && name.hasSuffix(".json") &&
                !name.contains("/") && !name.contains("\\") &&
                !name.unicodeScalars.contains(where: CharacterSet.controlCharacters.contains) &&
                seen.insert(name).inserted
        }
        guard valid.count == fileNames.count,
              valid.count <= CodexNamedAccountDiscovery.maximumAccounts else { return }
        self.document.accountOrder = valid
        guard self.persist() else { return }
        self.rows = Self.ordered(self.rows, by: self.document.accountOrder, fileName: \.account.fileName)
    }

    func moveAccount(fileName: String, offset: Int) {
        guard self.storageError == nil, offset != 0 else { return }
        var order = self.rows.map(\.account.fileName)
        guard let index = order.firstIndex(of: fileName) else { return }
        let destination = index + offset
        guard order.indices.contains(destination) else { return }
        order.swapAt(index, destination)
        for saved in self.document.accountOrder where !order.contains(saved) {
            order.append(saved)
        }
        self.setAccountOrder(order)
    }

    static func ordered<Element>(
        _ items: [Element],
        by order: [String],
        fileName: (Element) -> String) -> [Element]
    {
        guard !order.isEmpty else { return items }
        let ranks = Dictionary(uniqueKeysWithValues: order.enumerated().map { ($0.element, $0.offset) })
        let fallback = order.count
        return items.enumerated().sorted { lhs, rhs in
            let leftRank = ranks[fileName(lhs.element)] ?? fallback
            let rightRank = ranks[fileName(rhs.element)] ?? fallback
            if leftRank != rightRank { return leftRank < rightRank }
            return lhs.offset < rhs.offset
        }.map(\.element)
    }

    func discover() {
        guard self.document.discoveryEnabled, self.storageError == nil else { return }
        do {
            let discovered = try self.dependencies.discover(self.home)
            let accounts = Self.ordered(discovered, by: self.document.accountOrder, fileName: \.fileName)
            let previous = Dictionary(uniqueKeysWithValues: self.rows.map { ($0.id, $0) })
            let source = self.document.accounts.values.contains(where: { $0.activity != nil }) ?
                try? self.dependencies.activitySource(self.document.codexExecutable) : nil
            self.rows = accounts.map { account in
                if var old = previous[account.id], old.account == account {
                    let cachedSource = account.identityKey.flatMap { self.document.accounts[$0]?.activitySource }
                    if old.activity != nil, source == nil || source != cachedSource {
                        old.activity = nil
                        old.activityFetchedAt = nil
                    }
                    return old
                }
                let cached = account.identityKey.flatMap { self.document.accounts[$0] }
                let restoreActivity = source != nil && source == cached?.activitySource
                return Row(
                    account: account,
                    quota: cached?.quota,
                    activity: restoreActivity ? cached?.activity : nil,
                    activityFetchedAt: restoreActivity ? cached?.activityFetchedAt : nil,
                    restored: cached != nil)
            }
            if self.document.selectedFileName == nil {
                self.document.selectedFileName = self.rows.first?.account.fileName
                _ = self.persist()
            }
            self.discoveryError = nil
        } catch {
            // A failed scan must not authorize a stale selection or a scheduled request.
            self.rows = []
            self.discoveryError = "Named auth files could not be read. Check the configured Codex home."
        }
    }

    func refreshQuota(id: String) async {
        self.discover()
        guard let row = self.rows.first(where: { $0.id == id }), self.storageError == nil else { return }
        let account = row.account
        let key = account.identityKey ?? account.id
        guard self.quotaInFlight.insert(key).inserted else { return }
        let epoch = self.epoch
        self.changeRows(key: key) { $0.checkingQuota = true; $0.quotaError = nil }
        defer {
            self.quotaInFlight.remove(key)
            self.changeRows(key: key) { $0.checkingQuota = false }
        }
        do {
            let quota = try await self.dependencies.quota(account)
            guard self.canPublish(account, epoch: epoch) else { return }
            self.changeRows(key: key) { row in
                row.quota = quota
                row.quotaError = nil
                row.restored = false
            }
            if let identity = account.identityKey {
                self.document.accounts[identity, default: CodexNamedCachedState()].quota = quota
                _ = self.persist()
            }
        } catch {
            guard self.canPublish(account, epoch: epoch) else { return }
            let message = (error as? CodexNamedAccountError)?.localizedDescription
                ?? "Quota check failed. Last-good data is retained; no credentials were changed."
            self.changeRows(key: key) { $0.quotaError = message }
        }
    }

    func refreshActivity(id: String, ifStale: Bool = false) async {
        self.discover()
        guard let row = self.rows.first(where: { $0.id == id }),
              let key = row.account.identityKey, self.storageError == nil else { return }
        if ifStale, let date = row.activityFetchedAt, self.dependencies.now().timeIntervalSince(date) < 300 { return }
        guard self.activityInFlight.count < 4, self.activityInFlight.insert(key).inserted else { return }
        let account = row.account
        let epoch = self.epoch
        self.changeRows(key: key) { $0.checkingActivity = true; $0.activityError = nil }
        let activityEpoch = self.activityEpoch
        let selector = self.document.codexExecutable
        defer {
            self.activityInFlight.remove(key)
            self.activityTasks.removeValue(forKey: key)
            self.changeRows(key: key) { $0.checkingActivity = false }
        }
        do {
            let source = try self.dependencies.activitySource(selector)
            let fetch = self.dependencies.activity
            let root = self.temporaryRoot
            let task = Task { try await fetch(selector, account, root) }
            self.activityTasks[key] = task
            let activity = try await withTaskCancellationHandler { try await task.value } onCancel: { task.cancel() }
            guard self.canPublish(account, epoch: epoch), self.activityEpoch == activityEpoch,
                  self.document.codexExecutable == selector,
                  try self.dependencies.activitySource(selector) == source else { return }
            let now = self.dependencies.now()
            self.changeRows(key: key) {
                $0.activity = activity
                $0.activityFetchedAt = now
                $0.activityError = nil
            }
            self.document.accounts[key, default: CodexNamedCachedState()].activity = activity
            self.document.accounts[key, default: CodexNamedCachedState()].activityFetchedAt = now
            self.document.accounts[key, default: CodexNamedCachedState()].activitySource = source
            _ = self.persist()
        } catch {
            guard self.canPublish(account, epoch: epoch), self.activityEpoch == activityEpoch else { return }
            // The RPC boundary reports only fixed, credential-free diagnostics.
            let message = (error as? CodexAccountActivityError)?.localizedDescription
                ?? "Activity unavailable. Requires the fork's private-home initialize, " +
                "server/read selected-file profile contract, and account/usage/read."
            self.changeRows(key: key) { $0.activityError = message }
        }
    }

    func checkAll(activity: Bool) async {
        self.discover()
        let ids = self.rows.map(\.id)
        for offset in stride(from: 0, to: ids.count, by: 4) {
            if Task.isCancelled { return }
            await withTaskGroup(of: Void.self) { group in
                for id in ids[offset..<min(offset + 4, ids.count)] {
                    group.addTask {
                        if activity {
                            await self.refreshActivity(id: id)
                        } else {
                            await self.refreshQuota(id: id)
                        }
                    }
                }
            }
        }
    }

    func start(provider: NativeWarmupProvider = .codex) {
        let added = self.runtimeProviders.insert(provider).inserted
        if added, provider == .codex {
            self.discover()
            self.lastPoll = nil
        }
        guard self.timer == nil else { return }
        self.timer = Task { @MainActor [weak self] in
            while !Task.isCancelled {
                guard self != nil else { return }
                await self?.tick(allowPolling: self?.runtimeProviders.contains(.codex) == true)
                do { try await Task.sleep(for: .seconds(30)) } catch { return }
            }
        }
    }

    func stop(provider: NativeWarmupProvider = .codex) {
        guard self.runtimeProviders.remove(provider) != nil else { return }
        if provider == .codex {
            self.epoch = UUID()
            for task in self.activityTasks.values {
                task.cancel()
            }
        }
        for pool in Self.warmupPools(provider: provider) {
            self.invalidateWarmup(pool: pool)
        }
        guard self.runtimeProviders.isEmpty else { return }
        self.epoch = UUID()
        self.timer?.cancel()
        self.timer = nil
    }

    func tick(allowPolling: Bool = true) async {
        guard self.storageError == nil else { return }
        let now = self.dependencies.now()
        if allowPolling, self.document.discoveryEnabled, self.pollInterval.isFinite,
           self.lastPoll.map({ now.timeIntervalSince($0) >= max(60, self.pollInterval) }) ?? true
        {
            self.lastPoll = now
            self.discover()
            if let id = self.selectedID { await self.refreshQuota(id: id) }
        }
        await self.tickWarmups()
    }

    func publishWarmupQuota(account: CodexNamedAccount, usage: UsageSnapshot) {
        guard self.document.discoveryEnabled, self.dependencies.matches(account),
              let key = account.identityKey else { return }
        let quota = CodexNamedQuota(
            session: usage.primary,
            weekly: usage.secondary,
            extra: usage.extraRateWindows ?? [],
            fetchedAt: usage.updatedAt,
            plan: usage.identity?.loginMethod)
        self.changeRows(key: key) { $0.quota = quota; $0.restored = false; $0.quotaError = nil }
        self.document.accounts[key, default: CodexNamedCachedState()].quota = quota
        _ = self.persist()
    }

    private func canPublish(_ account: CodexNamedAccount, epoch: UUID) -> Bool {
        guard self.document.discoveryEnabled, epoch == self.epoch else { return false }
        self.discover()
        return self.rows.contains(where: { $0.account == account }) && self.dependencies.matches(account)
    }

    private func changeRows(key: String, operation: (inout Row) -> Void) {
        for index in self.rows.indices where (self.rows[index].account.identityKey ?? self.rows[index].id) == key {
            guard self.dependencies.matches(self.rows[index].account) else { continue }
            operation(&self.rows[index])
        }
    }

    @discardableResult
    func persist() -> Bool {
        guard self.storageError == nil else { return false }
        self.document.prune(now: self.dependencies.now())
        do {
            try self.persistence.save(self.document)
            return true
        } catch {
            self.storageError = NativeAccountToolsStorageError.invalid.localizedDescription
            self.epoch = UUID()
            return false
        }
    }
}
