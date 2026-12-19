import CodexBarCore
import SwiftUI

struct PreferencesAntigravityWarmupSection: View {
    @Bindable var model: CodexNamedAccountsModel

    var body: some View {
        Section("Native agy warm-up") {
            Text("Uses an explicitly selected native agy credential file, not the dashboard's Google account. " +
                "The file is read-only; no Keychain import, unlock prompt or source credential refresh is performed.")
                .font(.footnote).foregroundStyle(.secondary)
            TextField("agy executable (native binary)", text: Binding(
                get: { self.model.document.agyExecutable },
                set: { self.configure(executable: $0) }))
            TextField("Native credential file (absolute path)", text: Binding(
                get: { self.model.document.agyCredentialFile },
                set: { self.configure(credentialFile: $0) }))
            Text("Keychain-only agy sign-in is not supported here. Supply a native file with a currently valid " +
                "access token; renew it only with its owning CLI.")
                .font(.footnote).foregroundStyle(.secondary)
            TextField(
                "Gemini pool model",
                text: Binding(
                    get: { self.model.document.agyGeminiModel },
                    set: { self.configure(gemini: $0) }),
                prompt: Text(CodexNamedAccountsModel.defaultAgyGeminiModel))
            NativeWarmupControls(model: self.model, pool: .gemini, accountID: nil)
            TextField(
                "Gemini 4 Argon pool model",
                text: Binding(
                    get: { self.model.document.agyArgonModel },
                    set: { self.configure(argon: $0) }),
                prompt: Text(CodexNamedAccountsModel.defaultAgyArgonModel))
            NativeWarmupControls(model: self.model, pool: .geminiArgon, accountID: nil)
            TextField(
                "Claude/GPT pool model",
                text: Binding(
                    get: { self.model.document.agyThirdPartyModel },
                    set: { self.configure(thirdParty: $0) }),
                prompt: Text(CodexNamedAccountsModel.defaultAgyThirdPartyModel))
            NativeWarmupControls(model: self.model, pool: .thirdParty, accountID: nil)
        }
    }

    private func configure(
        executable: String? = nil,
        credentialFile: String? = nil,
        gemini: String? = nil,
        thirdParty: String? = nil,
        argon: String? = nil)
    {
        self.model.configureAntigravity(
            executable: executable ?? self.model.document.agyExecutable,
            credentialFile: credentialFile ?? self.model.document.agyCredentialFile,
            gemini: gemini ?? self.model.document.agyGeminiModel,
            thirdParty: thirdParty ?? self.model.document.agyThirdPartyModel,
            argon: argon ?? self.model.document.agyArgonModel)
    }
}

struct NativeWarmupControls: View {
    @Bindable var model: CodexNamedAccountsModel
    let pool: NativeWarmupPool
    let accountID: String?
    @State private var draft = NativeWarmupPreferences()
    @State private var confirming = false
    @State private var confirmationIsPing = false

    private var record: NativeWarmupRecord? {
        self.model.warmupRecord(pool: self.pool, accountID: self.accountID)
    }

    private var title: String {
        switch self.pool {
        case .codex: "Selected account warm-up"
        case .gemini: "Gemini pool warm-up"
        case .geminiArgon: "Gemini 4 Argon pool warm-up"
        case .thirdParty: "Claude/GPT pool warm-up"
        }
    }

    private var configured: Bool {
        guard self.model.runtimeProviders.contains(self.pool == .codex ? .codex : .antigravity) else { return false }
        return switch self.pool {
        case .codex:
            !self.model.document.codexModel.isEmpty &&
                self.model.rows.contains(where: { $0.id == self.accountID && $0.account.identityKey != nil })
        case .gemini: !self.model.document.agyGeminiModel.isEmpty && !self.model.document.agyCredentialFile.isEmpty
        case .geminiArgon: !self.model.document.agyArgonModel.isEmpty && !self.model.document.agyCredentialFile.isEmpty
        case .thirdParty:
            !self.model.document.agyThirdPartyModel.isEmpty && !self.model.document.agyCredentialFile.isEmpty
        }
    }

    var body: some View {
        DisclosureGroup(self.title) {
            VStack(alignment: .leading, spacing: 8) {
                Toggle("After an observed weekly reset", isOn: self.$draft.weeklyEnabled)
                if self.pool.supportsDailySchedule {
                    Toggle("Daily morning warm-up", isOn: self.$draft.dailyEnabled)
                    HStack {
                        Text("Local time (HH:mm)")
                        TextField("06:30", text: self.$draft.dailyTime).frame(maxWidth: 90)
                    }.disabled(!self.draft.dailyEnabled)
                    Toggle("One follow-up after the verified morning reset", isOn: self.$draft.followupEnabled)
                        .disabled(!self.draft.dailyEnabled)
                }
                HStack {
                    Button("Confirm schedule") {
                        self.confirmationIsPing = false
                        self.confirming = true
                    }.disabled(!self.configured || self.model.warmupBusy || self.model.storageError != nil)
                    Button("Turn schedules off") {
                        self.model.disableWarmups(pool: self.pool, accountID: self.accountID)
                        self.draft = NativeWarmupPreferences()
                    }
                    Button("Ping once…") {
                        self.confirmationIsPing = true
                        self.confirming = true
                    }.disabled(!self.configured || self.model.warmupBusy || self.model.storageError != nil)
                }
                Text(CodexNamedAccountsModel.statusText(self.record?.status ?? .off))
                    .font(.caption).foregroundStyle(self.record?.paused == true ? .orange : .secondary)
                if self.record?.paused == true {
                    Text("Paused. Review the account, executable and model, then confirm again.")
                        .font(.caption).foregroundStyle(.orange)
                }
                if self.record?.poolMissing == true {
                    Text("Separate Argon quota no longer reported; standalone schedule inactive.")
                        .font(.caption).foregroundStyle(.secondary)
                }
                if let lastPing = NamedQuotaWarmupPresentation.lastPingText(record: self.record, calendar: .current) {
                    Text(lastPing).font(.caption).foregroundStyle(.secondary)
                }
                if let reset = self.record?.observedWeeklyReset, self.record?.preferences.weeklyEnabled == true {
                    HStack {
                        Text("Weekly check after")
                        Text(reset.addingTimeInterval(60), style: .date)
                        Text(reset.addingTimeInterval(60), style: .time)
                    }.font(.caption)
                }
                if let reset = self.record?.verifiedMorningReset, self.record?.preferences.followupEnabled == true {
                    HStack {
                        Text("Follow-up after")
                        Text(reset.addingTimeInterval(60), style: .date)
                        Text(reset.addingTimeInterval(60), style: .time)
                    }.font(.caption)
                }
                if let notice = self.model.warmupNotice {
                    Text(notice).font(.caption).foregroundStyle(.secondary)
                }
                Text("Off by default. Pings consume provider quota. Runs only while CodexBar and this provider " +
                    "are enabled; there is no wake-from-sleep service. " +
                    "Failures never automatically resend a claimed request.")
                    .font(.caption).foregroundStyle(.secondary)
            }.padding(.vertical, 6)
        }
        .onAppear { self.draft = self.record?.preferences ?? NativeWarmupPreferences() }
        .onChange(of: self.record?.preferences) { _, value in
            self.draft = value ?? NativeWarmupPreferences()
        }
        .onChange(of: self.draft.dailyEnabled) { _, value in
            if !value { self.draft.followupEnabled = false }
        }
        .alert("Warm-up consumes provider quota", isPresented: self.$confirming) {
            Button("Cancel", role: .cancel) {}
            Button(self.confirmationIsPing ? "Send one ping" : "Save consent") {
                if self.confirmationIsPing {
                    self.model.ping(pool: self.pool, accountID: self.accountID)
                } else {
                    Task {
                        await self.model.confirmWarmup(
                            pool: self.pool,
                            accountID: self.accountID,
                            preferences: self.draft)
                    }
                }
            }
        } message: {
            Text(self.confirmationIsPing ?
                "Send one isolated ping for this selected account and explicit model? " +
                "This does not enable schedules. Ephemeral mode prevents Codex rollouts, " +
                "not provider retention or CLI retries." :
                "Authorize only these schedules for this identity, executable and model? " +
                "Weekly consent performs a read-only quota check. Daily-only consent makes no immediate request. " +
                "Missed daily/follow-up windows are skipped after ten minutes.")
        }
    }
}
