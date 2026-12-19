import Charts
import CodexBarCore
import SwiftUI

struct PreferencesNamedAccountsSection: View {
    @Bindable var model: CodexNamedAccountsModel
    let hidePersonalInfo: Bool

    var body: some View {
        Section("Named auth files") {
            Toggle("Show named Codex accounts", isOn: Binding(
                get: { self.model.document.discoveryEnabled },
                set: { self.model.setEnabled($0) }))
                .disabled(self.model.storageError != nil)
            Text("Read-only files in CODEX_HOME. This selection does not switch the managed or system Codex account.")
                .font(.footnote).foregroundStyle(.secondary)
            if let error = self.model.storageError ?? self.model.discoveryError {
                Text(error).foregroundStyle(.orange)
            }
            if self.model.document.discoveryEnabled {
                self.controls
                if self.model.rows.isEmpty {
                    Text("No readable regular auth*.json files found. Symlinks and nested files are not imported.")
                        .font(.footnote).foregroundStyle(.secondary)
                }
                ForEach(Array(self.model.rows.enumerated()), id: \.element.id) { index, row in
                    NamedAccountCard(
                        row: row,
                        title: self.model.document.showFileNames && !self.hidePersonalInfo ?
                            row.account.displayLabel : "Account \(index + 1)",
                        selected: row.id == self.model.selectedID,
                        canMoveUp: index > 0 && self.model.storageError == nil,
                        canMoveDown: index + 1 < self.model.rows.count && self.model.storageError == nil,
                        moveUp: { self.model.moveAccount(fileName: row.account.fileName, offset: -1) },
                        moveDown: { self.model.moveAccount(fileName: row.account.fileName, offset: 1) },
                        checkQuota: { Task { await self.model.refreshQuota(id: row.id) } },
                        checkActivity: { Task { await self.model.refreshActivity(id: row.id) } })
                }
                TextField("Warm-up model (explicit)", text: Binding(
                    get: { self.model.document.codexModel },
                    set: {
                        self.model.configure(
                            executable: self.model.document.codexExecutable,
                            model: $0,
                            showFileNames: self.model.document.showFileNames)
                    }))
                if let id = self.model.selectedID {
                    NativeWarmupControls(model: self.model, pool: .codex, accountID: id)
                        .id(id)
                }
            }
        }
    }

    private var controls: some View {
        VStack(alignment: .leading, spacing: 8) {
            Picker("Poll this account", selection: Binding(
                get: { self.model.selectedID ?? "" },
                set: { self.model.select($0) }))
            {
                Text("None").tag("")
                ForEach(Array(self.model.rows.enumerated()), id: \.element.id) { index, row in
                    Text(self.model.document.showFileNames && !self.hidePersonalInfo ?
                        row.account.displayLabel : "Account \(index + 1)").tag(row.id)
                }
            }
            HStack {
                Button("Discover files") { self.model.discover() }
                Button("Check all quotas") { Task { await self.model.checkAll(activity: false) } }
                Button("Check all activity") { Task { await self.model.checkAll(activity: true) } }
            }
            Toggle("Show filenames", isOn: Binding(
                get: { self.model.document.showFileNames },
                set: { self.configure(showNames: $0) }))
                .disabled(self.hidePersonalInfo)
            TextField("Codex executable", text: Binding(
                get: { self.model.document.codexExecutable },
                set: { self.configure(executable: $0) }))
                .help("Account activity requires the fork's immutable selected-file server/read profile contract.")
            Text("Only the selected account is regularly polled. Other quotas and activity are checked on demand. " +
                "Confirmed warm-up schedules have separate read-only monitoring. " +
                "Cached readings retain their original age.")
                .font(.footnote).foregroundStyle(.secondary)
        }
    }

    private func configure(executable: String? = nil, showNames: Bool? = nil) {
        self.model.configure(
            executable: executable ?? self.model.document.codexExecutable,
            model: self.model.document.codexModel,
            showFileNames: showNames ?? self.model.document.showFileNames)
    }
}

private struct NamedAccountCard: View {
    let row: CodexNamedAccountsModel.Row
    let title: String
    let selected: Bool
    let canMoveUp: Bool
    let canMoveDown: Bool
    let moveUp: () -> Void
    let moveDown: () -> Void
    let checkQuota: () -> Void
    let checkActivity: () -> Void

    var body: some View {
        DisclosureGroup {
            VStack(alignment: .leading, spacing: 8) {
                if let quota = self.row.quota {
                    if let session = quota.session { NamedQuotaLane(title: "Session", window: session) }
                    if let weekly = quota.weekly { NamedQuotaLane(title: "Weekly", window: weekly) }
                    ForEach(quota.extra, id: \.id) { extra in
                        NamedQuotaLane(title: extra.title, window: extra.window, usageKnown: extra.usageKnown)
                    }
                    HStack {
                        Text(self.row.restored ? "Cached" : "Last success")
                        Text(quota.fetchedAt, style: .relative)
                        Text("ago")
                    }.font(.caption).foregroundStyle(.secondary)
                    if let credits = quota.credits {
                        ForEach(NamedQuotaPopupPresentation.creditLines(credits, now: Date()), id: \.self) { line in
                            Text(line).font(.caption)
                        }
                        Text("Credit information is read-only and scoped to this named account.")
                            .font(.caption).foregroundStyle(.secondary)
                    }
                } else {
                    Text("Not checked").foregroundStyle(.secondary)
                }
                if let error = self.row.quotaError { Text(error).font(.caption).foregroundStyle(.orange) }
                HStack {
                    Button("Check quota", action: self.checkQuota).disabled(self.row.checkingQuota)
                    Button("Check activity", action: self.checkActivity)
                        .disabled(self.row.checkingActivity || self.row.account.identityKey == nil)
                    if self.row.checkingQuota || self.row.checkingActivity {
                        ProgressView().controlSize(.small)
                    }
                }
                if self.row.account.identityKey == nil {
                    Text(
                        "No stable ChatGPT subject/workspace identity. " +
                            "Persistent cache, activity and warm-up are unavailable.")
                        .font(.caption).foregroundStyle(.secondary)
                }
                if let error = self.row.activityError { Text(error).font(.caption).foregroundStyle(.orange) }
                if let activity = self.row.activity {
                    NamedAccountActivityView(activity: activity, fetchedAt: self.row.activityFetchedAt)
                }
            }.padding(.vertical, 6)
        } label: {
            HStack {
                let plan = CodexPlanStyle(plan: self.row.quota?.plan)
                Text(self.title)
                if let label = plan.label {
                    Text(label).font(.caption).foregroundStyle(.secondary)
                }
                if self.selected { Text("Selected").font(.caption).foregroundStyle(.blue) }
                Spacer()
                if self.row.quotaError != nil {
                    Text("Stale").font(.caption).foregroundStyle(.orange)
                } else if self.row.restored {
                    Text("Cached").font(.caption).foregroundStyle(.secondary)
                }
                Button(action: self.moveUp) {
                    Image(systemName: "arrow.up")
                }
                .buttonStyle(.borderless)
                .disabled(!self.canMoveUp)
                .help("Move account up in display order")
                Button(action: self.moveDown) {
                    Image(systemName: "arrow.down")
                }
                .buttonStyle(.borderless)
                .disabled(!self.canMoveDown)
                .help("Move account down in display order")
            }
        }
    }
}

private struct NamedQuotaLane: View {
    let title: String
    let window: RateWindow
    var usageKnown = true

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            HStack {
                Text(self.title)
                Spacer()
                if self.usageKnown {
                    Text("\(max(0, 100 - self.window.usedPercent), specifier: "%.0f")% remaining")
                } else {
                    Text("Unknown")
                }
                if let reset = self.window.resetsAt { Text(reset, style: .relative).foregroundStyle(.secondary) }
            }.font(.caption)
            if self.usageKnown {
                ProgressView(value: min(100, max(0, 100 - self.window.usedPercent)), total: 100)
                    .tint(self.window.usedPercent >= 90 ? .orange : .accentColor)
                    .accessibilityLabel(self.title)
            }
        }
    }
}

private struct NamedAccountActivityView: View {
    let activity: CodexAccountActivity
    let fetchedAt: Date?
    @State private var mode = 0

    private var points: [CodexAccountActivity.DailyUsageBucket]? {
        try? self.activity.buckets(for: self.mode == 0 ? .daily : self.mode == 1 ? .weekly : .cumulative)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            Text("Provider-reported account activity").font(.subheadline.weight(.semibold))
            let longestTurn = self.activity.summary.longestRunningTurnSec.map { $0.formatted() } ?? "Unknown"
            HStack {
                Text("Lifetime: \(self.activity.summary.lifetimeTokens.map { $0.formatted() } ?? "Unknown")")
                Text("Peak day: \(self.activity.summary.peakDailyTokens.map { $0.formatted() } ?? "Unknown")")
            }.font(.caption)
            HStack {
                Text("Current streak: \(self.activity.summary.currentStreakDays.map { $0.formatted() } ?? "Unknown")")
                Text("Longest streak: \(self.activity.summary.longestStreakDays.map { $0.formatted() } ?? "Unknown")")
            }.font(.caption)
            Text("Longest turn (seconds): \(longestTurn)").font(.caption)
            Picker("History", selection: self.$mode) {
                Text("Daily").tag(0)
                Text("Weekly").tag(1)
                Text("Cumulative").tag(2)
            }.pickerStyle(.segmented)
            if let points = self.points, !points.isEmpty {
                Chart(Array(points.suffix(90)), id: \.startDate) { point in
                    if self.mode == 2 {
                        LineMark(x: .value("UTC day", point.startDate), y: .value("Tokens", point.tokens))
                    } else {
                        BarMark(x: .value("UTC day", point.startDate), y: .value("Tokens", point.tokens))
                    }
                }.frame(height: 140)
            } else {
                Text(self.activity.dailyUsageBuckets == nil ? "History not supplied" : "No chartable history supplied")
                    .font(.caption).foregroundStyle(.secondary)
            }
            Text(
                "Latest 90 chart points, in UTC; gaps are not zero. " +
                    "Cumulative totals sum supplied days, not lifetime usage. " +
                    "This is separate from local API-equivalent Spending estimates.")
                .font(.caption).foregroundStyle(.secondary)
            if let date = self.fetchedAt { Text(date, style: .relative).font(.caption).foregroundStyle(.secondary) }
        }
    }
}
