import CodexBarCore
import Foundation

struct NativeWarmupSelection: Sendable {
    let pool: NativeWarmupPool
    let account: CodexNamedAccount?
    let executable: String
    let model: String
    let credentialFile: URL?
    let temporaryRoot: URL
}

extension CodexNamedAccountsModel {
    func warmupRecord(pool: NativeWarmupPool, accountID: String? = nil) -> NativeWarmupRecord? {
        self.warmupKey(pool: pool, accountID: accountID).flatMap { self.document.warmups[$0] }
    }

    static let defaultAgyGeminiModel = "gemini-4-hydrogen-low"
    static let defaultAgyThirdPartyModel = "claude-sonnet-5-5-low"
    static let defaultAgyArgonModel = "gemini-4-argon-low"

    func configureAntigravity(
        executable: String,
        credentialFile: String,
        gemini: String,
        thirdParty: String,
        argon: String? = nil)
    {
        guard self.storageError == nil else { return }
        self.pauseWarmups(provider: .antigravity)
        self.document.agyExecutable = executable.trimmingCharacters(in: .whitespacesAndNewlines)
        self.document.agyCredentialFile = credentialFile.trimmingCharacters(in: .whitespacesAndNewlines)
        self.document.agyGeminiModel = gemini.trimmingCharacters(in: .whitespacesAndNewlines)
        self.document.agyThirdPartyModel = thirdParty.trimmingCharacters(in: .whitespacesAndNewlines)
        if let argon {
            self.document.agyArgonModel = argon.trimmingCharacters(in: .whitespacesAndNewlines)
        }
        _ = self.persist()
    }

    func pauseWarmups(provider: NativeWarmupProvider) {
        for pool in Self.warmupPools(provider: provider) {
            self.invalidateWarmup(pool: pool)
        }
        for key in self.document.warmups.keys where self.document.warmups[key]?.binding?.provider == provider {
            self.document.warmups[key]?.paused = true
            self.document.warmups[key]?.status = .bindingChanged
        }
    }

    /// Turning schedules off needs neither credentials nor a functioning provider executable.
    func disableWarmups(pool: NativeWarmupPool, accountID: String? = nil) {
        self.invalidateWarmup(pool: pool)
        guard let key = self.warmupKey(pool: pool, accountID: accountID) else { return }
        self.document.warmups[key]?.preferences = NativeWarmupPreferences()
        self.document.warmups[key]?.status = .off
        _ = self.persist()
    }

    /// UI calls this only after an explicit confirmation; discovery never grants consent.
    func confirmWarmup(
        pool: NativeWarmupPool,
        accountID: String?,
        preferences: NativeWarmupPreferences) async
    {
        if !preferences.weeklyEnabled, !preferences.dailyEnabled, !preferences.followupEnabled {
            self.disableWarmups(pool: pool, accountID: accountID)
            return
        }
        if preferences.dailyEnabled,
           preferences.dailyTime.range(of: #"^(?:[01][0-9]|2[0-3]):[0-5][0-9]$"#, options: .regularExpression) == nil
        {
            self.warmupNotice = "Enter a local daily time in HH:mm format."
            return
        }
        guard !self.warmupBusy, self.storageError == nil else { return }
        self.warmupBusy = true
        defer { self.warmupBusy = false }
        let revision = self.warmupConfigurationRevisions[pool]
        do {
            let selection = try self.warmupSelection(pool: pool, accountID: accountID)
            let driver = try await self.dependencies.warmupDriver(selection)
            let binding = try await driver.currentBinding()
            guard revision == self.warmupConfigurationRevisions[pool] else { throw NativeWarmupError.unavailable }
            let key = Self.warmupKey(binding: binding)
            var record = self.document.warmups[key] ?? NativeWarmupRecord()
            try NativeWarmupPolicy.consent(&record, binding: binding, preferences: preferences)
            self.document.warmups[key] = record
            if pool != .codex { self.document.agyRecordKeys[pool.rawValue] = key }
            guard self.persist() else { return }
            self.warmupNotice = "Consent saved for this identity, executable and model."
            // Daily-only consent does not query the provider or consume quota.
            if preferences.weeklyEnabled { await self.monitorWarmup(driver: driver, key: key) }
        } catch {
            self.warmupNotice = Self.warmupErrorText(error)
        }
    }

    /// UI supplies a separate one-shot confirmation; this never enables an automatic schedule.
    func ping(pool: NativeWarmupPool, accountID: String? = nil) {
        self.launchWarmup(pool: pool, accountID: accountID, manual: true)
    }

    func tickWarmups() async {
        guard !self.warmupBusy, self.storageError == nil else { return }
        let now = self.dependencies.now()
        for selection in self.monitoredSelections() {
            guard let key = self.warmupKey(pool: selection.pool, accountID: selection.account?.id),
                  let record = self.document.warmups[key], let binding = record.binding, !record.paused
            else { continue }
            if NativeWarmupPolicy.due(
                record: record,
                current: binding,
                now: now,
                calendar: self.dependencies.calendar())
                != nil
            {
                self.launchWarmup(pool: selection.pool, accountID: selection.account?.id, manual: false)
                return
            }
            if record.preferences.weeklyEnabled,
               self.warmupMonitorDates[key].map({ now.timeIntervalSince($0) >= 3600 }) ?? true
            {
                self.warmupBusy = true
                defer { self.warmupBusy = false }
                self.warmupMonitorDates[key] = now
                do {
                    let driver = try await self.dependencies.warmupDriver(selection)
                    await self.monitorWarmup(driver: driver, key: key)
                } catch {
                    self.warmupNotice = Self.warmupErrorText(error)
                }
                return
            }
        }
    }

    private func launchWarmup(pool: NativeWarmupPool, accountID: String?, manual: Bool) {
        let provider: NativeWarmupProvider = pool == .codex ? .codex : .antigravity
        guard self.runtimeProviders.contains(provider), !self.warmupBusy, self.storageError == nil else { return }
        self.warmupBusy = true
        self.warmupOperationPool = pool
        let revision = self.warmupConfigurationRevisions[pool]
        let scheduledKey = self.warmupKey(pool: pool, accountID: accountID)
        self.warmupTask = Task { @MainActor [weak self] in
            guard let self else { return }
            defer {
                self.warmupBusy = false
                self.warmupTask = nil
                self.warmupOperationPool = nil
            }
            do {
                let selection = try self.warmupSelection(pool: pool, accountID: accountID)
                let driver = try await self.dependencies.warmupDriver(selection)
                let binding = try await driver.currentBinding()
                try Task.checkCancellation()
                guard revision == self.warmupConfigurationRevisions[pool] else {
                    throw NativeWarmupError.unavailable
                }
                guard manual || scheduledKey != nil else { throw NativeWarmupError.unavailable }
                let key = manual ? Self.warmupKey(binding: binding) : (scheduledKey ?? "")
                var record = self.document.warmups[key] ?? NativeWarmupRecord()
                if manual, record.binding != binding || record.paused {
                    // A one-shot request cannot reauthorize old automatic consent.
                    try NativeWarmupPolicy.consent(
                        &record,
                        binding: binding,
                        preferences: NativeWarmupPreferences())
                }
                if !manual, !NativeWarmupPolicy.validateBinding(&record, current: binding) {
                    self.document.warmups[key] = record
                    _ = self.persist()
                    throw NativeWarmupError.unavailable
                }
                let permit = try NativeWarmupPolicy.claim(
                    &record,
                    current: binding,
                    now: self.dependencies.now(),
                    calendar: self.dependencies.calendar(),
                    manual: manual)
                { claimed in
                    self.document.warmups[key] = claimed
                    if pool != .codex { self.document.agyRecordKeys[pool.rawValue] = key }
                    guard self.persist() else { throw NativeWarmupError.persistenceFailed }
                }
                let outcome = await NativeWarmupExecutor.execute(
                    permit: permit,
                    driver: driver,
                    calendar: self.dependencies.calendar,
                    now: self.dependencies.now)
                // Finish the current in-memory record: settings changes made during a send remain paused.
                record = self.document.warmups[key] ?? record
                NativeWarmupPolicy.finish(&record, permit: permit, outcome: outcome)
                self.document.warmups[key] = record
                self.warmupNotice = Self.statusText(record.status)
                _ = self.persist()
                if pool == .codex, let account = selection.account, let quota = outcome.verifiedQuota {
                    self.publishWarmupQuota(account: account, usage: quota.usage)
                }
            } catch {
                if !manual, !Task.isCancelled, self.storageError == nil,
                   revision == self.warmupConfigurationRevisions[pool], let scheduledKey
                {
                    self.document.warmups[scheduledKey]?.paused = true
                    self.document.warmups[scheduledKey]?.status = .bindingChanged
                    _ = self.persist()
                }
                self.warmupNotice = Self.warmupErrorText(error)
            }
        }
    }

    private func monitorWarmup(driver: any NativeWarmupDriver, key: String) async {
        guard let binding = self.document.warmups[key]?.binding,
              self.runtimeProviders.contains(binding.provider) else { return }
        let pool = binding.pool
        let revision = self.warmupConfigurationRevisions[pool]
        let task = Task { @MainActor [weak self] in
            guard let self else { return }
            await self.performWarmupMonitor(driver: driver, key: key, pool: pool, revision: revision)
        }
        self.warmupMonitorPool = pool
        self.warmupMonitorTask = task
        await withTaskCancellationHandler {
            await task.value
        } onCancel: {
            task.cancel()
        }
        self.warmupMonitorTask = nil
        self.warmupMonitorPool = nil
    }

    private func performWarmupMonitor(
        driver: any NativeWarmupDriver,
        key: String,
        pool: NativeWarmupPool,
        revision: UUID?) async
    {
        do {
            try self.checkMonitorConsent(key: key, pool: pool, revision: revision)
            let current = try await driver.currentBinding()
            try self.checkMonitorConsent(key: key, pool: pool, revision: revision)
            guard var record = self.document.warmups[key] else { throw NativeWarmupError.unavailable }
            guard NativeWarmupPolicy.validateBinding(&record, current: current) else {
                self.document.warmups[key] = record
                _ = self.persist()
                return
            }
            try await driver.prepare()
            try self.checkMonitorConsent(key: key, pool: pool, revision: revision)
            let quota = try await driver.readQuota()
            guard await self.cleanupMonitor(driver: driver, key: key) else { return }
            try self.checkMonitorConsent(key: key, pool: pool, revision: revision)
            guard let latest = self.document.warmups[key], latest.binding == record.binding,
                  !latest.paused else { return }
            record = latest
            NativeWarmupPolicy.observe(&record, quota: quota, now: self.dependencies.now())
            self.document.warmups[key] = record
            self.warmupMonitorDates[key] = self.dependencies.now()
            _ = self.persist()
        } catch {
            guard await self.cleanupMonitor(driver: driver, key: key) else { return }
            guard !Task.isCancelled, revision == self.warmupConfigurationRevisions[pool] else { return }
            // Keep a paused pool's original failure or uncertain-attempt reason intact.
            if self.document.warmups[key]?.paused != true {
                self.document.warmups[key]?.status = .preflightFailed
            }
            self.warmupNotice = Self.warmupErrorText(error)
            _ = self.persist()
        }
    }

    private func checkMonitorConsent(key: String, pool: NativeWarmupPool, revision: UUID?) throws {
        try Task.checkCancellation()
        let provider: NativeWarmupProvider = pool == .codex ? .codex : .antigravity
        guard revision == self.warmupConfigurationRevisions[pool], self.runtimeProviders.contains(provider),
              let record = self.document.warmups[key], record.preferences.weeklyEnabled, !record.paused
        else { throw NativeWarmupError.unavailable }
    }

    func invalidateWarmup(pool: NativeWarmupPool) {
        self.warmupConfigurationRevisions[pool] = UUID()
        if self.warmupOperationPool == pool { self.warmupTask?.cancel() }
        if self.warmupMonitorPool == pool { self.warmupMonitorTask?.cancel() }
    }

    static func warmupPools(provider: NativeWarmupProvider) -> [NativeWarmupPool] {
        provider == .codex ? [.codex] : [.gemini, .geminiArgon, .thirdParty]
    }

    private func cleanupMonitor(driver: any NativeWarmupDriver, key: String) async -> Bool {
        do {
            try await driver.cleanup()
            return true
        } catch {
            self.document.warmups[key]?.paused = true
            self.document.warmups[key]?.status = .cleanupFailed
            self.warmupNotice = Self.statusText(.cleanupFailed)
            _ = self.persist()
            return false
        }
    }

    private func monitoredSelections() -> [NativeWarmupSelection] {
        var selections: [NativeWarmupSelection] = []
        if self.runtimeProviders.contains(.codex), self.document.discoveryEnabled {
            var seen = Set<String>()
            for row in self.rows {
                guard let identity = row.account.identityKey, seen.insert(identity).inserted,
                      let selection = try? self.warmupSelection(pool: .codex, accountID: row.id)
                else { continue }
                selections.append(selection)
            }
        }
        if self.runtimeProviders.contains(.antigravity) {
            for pool in [NativeWarmupPool.gemini, .geminiArgon, .thirdParty] {
                if let selection = try? self
                    .warmupSelection(pool: pool, accountID: nil) { selections.append(selection) }
            }
        }
        return selections
    }

    private func warmupSelection(pool: NativeWarmupPool, accountID: String?) throws -> NativeWarmupSelection {
        if pool == .codex {
            guard self.document.discoveryEnabled,
                  let account = self.rows.first(where: { $0.id == accountID })?.account,
                  account.identityKey != nil, self.dependencies.matches(account)
            else { throw NativeWarmupError.credentialsUnavailable }
            return NativeWarmupSelection(
                pool: pool,
                account: account,
                executable: self.document.codexExecutable,
                model: self.document.codexModel,
                credentialFile: nil,
                temporaryRoot: self.temporaryRoot)
        }
        let file = self.document.agyCredentialFile
        guard file.hasPrefix("/") else { throw NativeWarmupError.unsupportedKeychainCredentials }
        let model = switch pool {
        case .gemini: self.document.agyGeminiModel
        case .geminiArgon: self.document.agyArgonModel
        case .thirdParty: self.document.agyThirdPartyModel
        case .codex: self.document.codexModel
        }
        return NativeWarmupSelection(
            pool: pool,
            account: nil,
            executable: self.document.agyExecutable,
            model: model,
            credentialFile: URL(fileURLWithPath: file),
            temporaryRoot: self.temporaryRoot)
    }

    private func warmupKey(pool: NativeWarmupPool, accountID: String?) -> String? {
        guard pool == .codex else { return self.document.agyRecordKeys[pool.rawValue] }
        guard let identity = self.rows.first(where: { $0.id == accountID })?.account.identityKey else { return nil }
        return Self.warmupKey(provider: .codex, pool: .codex, identity: identity)
    }

    private static func warmupKey(binding: NativeWarmupBinding) -> String {
        self.warmupKey(provider: binding.provider, pool: binding.pool, identity: binding.identity)
    }

    private static func warmupKey(
        provider: NativeWarmupProvider,
        pool: NativeWarmupPool,
        identity: String) -> String
    {
        CodexAuthFingerprint.fingerprint(data: Data("\(provider.rawValue):\(pool.rawValue):\(identity)".utf8))
    }

    static func statusText(_ status: NativeWarmupStatus) -> String {
        switch status {
        case .off: "Automatic warm-up off"
        case .ready: "Waiting for an eligible reset or schedule"
        case .claimed: "Attempt recorded; checking quota"
        case .verified: "Ping completed and provider reset verified"
        case .skippedActive: "Window already active; no ping sent"
        case .skippedExhausted: "Quota exhausted; no ping sent"
        case .quotaUnknown: "Quota unknown; paused without sending"
        case .interrupted: "Interrupted attempt; paused to prevent replay"
        case .bindingChanged: "Account, executable or model changed; confirm consent again"
        case .persistenceFailed: "Cannot save the attempt; nothing sent"
        case .unsupportedCLI: "The configured CLI lacks required isolated warm-up capabilities"
        case .credentialsUnavailable: "Native credentials unavailable or expired; reauthenticate with their owning CLI"
        case .preflightFailed: "Read-only preflight failed; no ping sent"
        case .ambiguous: "The request may have used quota; paused with no automatic retry"
        case .verificationFailed: "Reset verification failed; paused with no automatic retry"
        case .missedWindow: "Schedule window missed; no late catch-up"
        case .cleanupFailed: "Private workspace cleanup failed; paused without automatic retry"
        }
    }

    private static func warmupErrorText(_ error: Error) -> String {
        switch error {
        case NativeWarmupError.unsupportedKeychainCredentials:
            "Choose a native agy credential file. Keychain-only sign-in is not imported or prompted for."
        case NativeWarmupError.invalidBinding:
            "Choose an explicit model and executable, then confirm this account's settings."
        case NativeWarmupError.persistenceFailed:
            self.statusText(.persistenceFailed)
        case NativeWarmupError.unsupportedCLI:
            self.statusText(.unsupportedCLI)
        case NativeWarmupError.credentialsUnavailable:
            self.statusText(.credentialsUnavailable)
        case NativeWarmupError.cleanupFailed:
            self.statusText(.cleanupFailed)
        default:
            "Warm-up unavailable, busy or in cooldown. No additional ping was authorized."
        }
    }
}
