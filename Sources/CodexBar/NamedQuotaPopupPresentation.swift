import CodexBarCore
import Foundation

/// Display-only projection. Never discovers files, changes login state, or requests usage.
struct NamedQuotaPopupPresentation {
    struct Palette: Equatable {
        let surface: UInt32
        let ink: UInt32

        static func quota(_ remaining: Int?) -> Self {
            guard let remaining else { return Self(surface: 0xEEF2F6, ink: 0x657487) }
            switch remaining {
            case ...5: return Self(surface: 0xFBE7E5, ink: 0xA72F36)
            case ...20: return Self(surface: 0xFFF0DE, ink: 0x985612)
            case ...50: return Self(surface: 0xFBF3D6, ink: 0x826413)
            default: return Self(surface: 0xE3F2E9, ink: 0x20704E)
            }
        }
    }

    struct Lane: Identifiable {
        let id: String
        let title: String
        let remaining: Int?
        let reset: String
    }

    struct Card: Identifiable {
        let id: String
        let title: String
        let selected: Bool
        let lanes: [Lane]
        let remaining: Int?
        let checking: Bool
        let canCheck: Bool
        let note: String
        let help: String
        let showUsed: Bool
        let creditLines: [String]
        let paceLines: [NamedQuotaPace.Line]

        var palette: Palette {
            .quota(self.remaining)
        }

        var value: String {
            Self.value(self.remaining, showUsed: self.showUsed)
        }

        var estimatedHeight: CGFloat {
            (self.lanes.count > 1 ? CGFloat(76 + self.lanes.count * 23) : 76) +
                CGFloat((self.creditLines.count + self.paceLines.count) * 16)
        }

        var accessibilityLabel: String {
            "\(self.title), \(self.value) \(self.showUsed ? "used" : "remaining")" +
                (self.selected ? ", Selected for polling" : "") + ", \(self.note), " +
                (self.creditLines + self.paceLines.map(\.text)).joined(separator: ", ")
        }

        static func value(_ remaining: Int?, showUsed: Bool) -> String {
            remaining.map { "\(showUsed ? 100 - $0 : $0)%" } ?? "—"
        }
    }

    let cards: [Card]
    let status: String
    let canCheckAll: Bool
    let canSelect: Bool
    let showUsed: Bool
    static let detailsScope = "System/managed accounts and shared local history — not the named-account selection."

    var desiredSize: CGSize {
        CGSize(width: 420, height: max(240, self.cards.reduce(180) { $0 + $1.estimatedHeight + 6 }))
    }

    @MainActor
    init(
        model: CodexNamedAccountsModel,
        hidePersonalInfo: Bool,
        showUsed: Bool,
        showPace: Bool = true,
        workDays: Int? = nil,
        now: Date)
    {
        self.init(
            rows: model.rows,
            selectedID: model.selectedID,
            showFileNames: model.document.showFileNames && !hidePersonalInfo,
            showUsed: showUsed,
            showPace: showPace,
            workDays: workDays,
            blocked: model.storageError ?? model.discoveryError,
            warmupBusy: model.warmupBusy,
            now: now)
    }

    init(
        rows: [CodexNamedAccountsModel.Row],
        selectedID: String?,
        showFileNames: Bool,
        showUsed: Bool,
        showPace: Bool = true,
        workDays: Int? = nil,
        blocked: String? = nil,
        warmupBusy: Bool = false,
        now: Date)
    {
        self.showUsed = showUsed
        self.canSelect = blocked == nil
        self.cards = rows.enumerated().map { index, row in
            var lanes: [Lane] = []
            if let session = row.quota?.session, !session.isSyntheticPlaceholder {
                lanes.append(Self.lane("session", title: "Session", window: session, now: now))
            }
            if let weekly = row.quota?.weekly, !weekly.isSyntheticPlaceholder {
                lanes.append(Self.lane("weekly", title: "Weekly", window: weekly, now: now))
            }
            // Review quota, supplemental windows and account activity remain in Details/Settings.
            let remaining = lanes.compactMap(\.remaining).min()
            let age = row.quota.map { Self.age($0.fetchedAt, now: now) }
            var notes: [String] = []
            if row.checkingQuota {
                notes.append("Checking…")
            } else if row.quotaError != nil {
                notes.append(row.quota == nil ? "Check failed · retry" : "Check failed · last-known reading")
            } else {
                notes.append(lanes.first?.reset ?? (row.quota == nil ? "Not checked" : "Quota unavailable"))
            }
            if let age {
                notes.append((row.restored ? "Cached · " : row.quotaError == nil ? "Checked " : "Last success ") + age)
            }
            return Card(
                id: row.id,
                title: showFileNames ? row.account.fileName : "Account \(index + 1)",
                selected: selectedID == row.id,
                lanes: lanes,
                remaining: remaining,
                checking: row.checkingQuota,
                canCheck: blocked == nil && !warmupBusy && !row.checkingQuota,
                note: notes.joined(separator: "\n"),
                help: row.quotaError ?? notes.joined(separator: " · "),
                showUsed: showUsed,
                creditLines: row.quota?.hasExhaustedMainQuota == true ?
                    Self.creditLines(row.quota?.credits, now: now) : [],
                paceLines: NamedQuotaPace.lines(
                    quota: row.quota, visible: showPace, workDays: workDays, now: now))
        }
        self.canCheckAll = blocked == nil && !rows.isEmpty && !warmupBusy && !rows.contains(where: \.checkingQuota)
        let mode = showUsed ? "Quota used" : "Quota remaining"
        self.status = blocked ?? "\(mode) · " + (rows.contains(where: \.checkingQuota) ?
            "Checking quotas…" : "per-account ages below")
    }

    static func creditLines(_ credits: CodexNamedCredits?, now: Date) -> [String] {
        let usage: String
        if credits?.unlimited == true {
            usage = "Usage credits: unlimited"
        } else if let balance = credits?.usageBalance, balance.isFinite, balance >= 0, balance <= 1e15 {
            let value = balance > 0 && balance < 0.01 ?
                "<\(0.01.formatted(.number.precision(.fractionLength(2))))" :
                balance.formatted(.number.precision(.fractionLength(0...2)))
            usage = "\(credits?.balanceIsWorkspace == true ? "Workspace usage" : "Usage") credits: \(value)"
        } else if credits?.usageAvailable == true {
            usage = "Usage credits available · balance unknown"
        } else {
            usage = "Usage credits: —"
        }
        let resets = credits?.availableResets(at: now).map(String.init) ?? "—"
        let unavailable = credits?.resetLookupFailed == true ? " · unavailable" :
            credits?.resetValidUntil.map { $0 <= now } == true ? " · check required" : ""
        return [usage, "Limit-reset credits: \(resets)\(unavailable)"]
    }

    private static func lane(_ id: String, title: String, window: RateWindow, now: Date) -> Lane {
        let remaining = window.usedPercent.isFinite ? Int(min(100, max(0, 100 - window.usedPercent)).rounded()) : nil
        return Lane(id: id, title: title, remaining: remaining, reset: self.reset(window.resetsAt, now: now))
    }

    static func reset(_ date: Date?, now: Date) -> String {
        guard let date else { return "Reset time unknown" }
        let seconds = date.timeIntervalSince(now)
        guard seconds.isFinite, abs(seconds) < TimeInterval(Int.max) else { return "Reset time unknown" }
        let minutes = Int(ceil(seconds / 60))
        if minutes <= 0 { return "Reset due — check to update" }
        if minutes < 60 { return "Resets in \(minutes)m" }
        if minutes < 1440 { return "Resets in \(minutes / 60)h \(minutes % 60)m" }
        return "Resets in \(minutes / 1440)d \(minutes % 1440 / 60)h"
    }

    static func age(_ date: Date, now: Date) -> String {
        let interval = now.timeIntervalSince(date)
        guard interval.isFinite, abs(interval) < TimeInterval(Int.max) else { return "time unknown" }
        let seconds = max(0, interval)
        if seconds < 60 { return "just now" }
        if seconds < 3600 { return "\(Int(seconds / 60))m ago" }
        if seconds < 86400 { return "\(Int(seconds / 3600))h ago" }
        return "\(Int(seconds / 86400))d ago"
    }
}

enum NamedQuotaPopupRouting {
    static func usesPanel(namedAccountsEnabled: Bool, codexEnabled: Bool, provider: UsageProvider?) -> Bool {
        namedAccountsEnabled && codexEnabled && (provider == nil || provider == .codex)
    }

    /// AppKit coordinates: place below the menu-bar anchor, clamped to the selected visible screen.
    static func frame(visible: CGRect, anchor: CGRect, desired: CGSize) -> CGRect {
        let margin = min(8, max(0, min(visible.width, visible.height) / 4))
        let area = visible.insetBy(dx: margin, dy: margin)
        let size = CGSize(width: min(desired.width, area.width), height: min(desired.height, area.height))
        return CGRect(
            x: min(max(anchor.midX - size.width / 2, area.minX), area.maxX - size.width),
            y: min(max(anchor.minY - size.height - 6, area.minY), area.maxY - size.height),
            width: size.width,
            height: size.height)
    }

    static func dismissesKey(keyCode: UInt16, command: Bool, shift: Bool, option: Bool, control: Bool) -> Bool {
        keyCode == 53 && !command && !shift && !option && !control
    }

    static func dismissesClick(point: CGPoint, panel: CGRect, anchor: CGRect) -> Bool {
        !panel.contains(point) && !anchor.contains(point)
    }
}
