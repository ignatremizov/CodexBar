import CodexBarCore
import SwiftUI

struct NamedQuotaPopupView: View {
    let presentation: NamedQuotaPopupPresentation
    var fixtureLabel: String?
    let select: (String) -> Void
    let check: (String) -> Void
    let checkAll: () -> Void
    var refreshAntigravity: () -> Void = {}
    var pingWarmup: (NamedQuotaPopupWarmupControl, String) -> Void = { _, _ in }
    var toggleWarmup: (NamedQuotaPopupWarmupControl, String, Bool) -> Void = { _, _, _ in }
    var toggleFollowup: (NamedQuotaPopupWarmupControl, String, Bool) -> Void = { _, _, _ in }
    let refresh: () -> Void
    let details: () -> Void
    let settings: () -> Void
    let close: () -> Void
    let quit: () -> Void
    var refreshing = false

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack(spacing: 8) {
                Image(systemName: CodexBarStatusIcon.symbolName)
                    .font(.system(size: 25)).foregroundStyle(Self.color(0x315FB2))
                    .accessibilityHidden(true)
                Text("CodexBar").font(.system(size: 19, weight: .bold))
                Spacer(minLength: 4)
                QuotaPopupButton("Settings", action: self.settings)
                    .keyboardShortcut(",", modifiers: .command)
                QuotaPopupButton("Close popup", icon: "xmark", action: self.close)
                    .help("Close popup (Esc)")
            }
            Text(self.fixtureLabel ?? self.presentation.status)
                .font(.system(size: 11)).foregroundStyle(Self.color(0x576A80))
                .lineLimit(2).fixedSize(horizontal: false, vertical: true)
            GeometryReader { geometry in
                let twoColumns = self.presentation.antigravity != nil && geometry.size.width >= 640
                ScrollView(.vertical) {
                    if twoColumns, let antigravity = self.presentation.antigravity {
                        HStack(alignment: .top, spacing: 14) {
                            self.codexColumn.frame(maxWidth: .infinity, alignment: .topLeading)
                            self.antigravityColumn(antigravity).frame(maxWidth: .infinity, alignment: .topLeading)
                        }.padding(1)
                    } else {
                        VStack(alignment: .leading, spacing: 14) {
                            self.codexColumn
                            if let antigravity = self.presentation.antigravity {
                                self.antigravityColumn(antigravity)
                            }
                        }.padding(1)
                    }
                }
                .scrollIndicators(.visible)
                .accessibilityIdentifier("NamedQuotaPopup.Accounts")
            }
            VStack(alignment: .leading, spacing: 5) {
                HStack(spacing: 8) {
                    QuotaPopupButton("Details", action: self.details)
                        .help(NamedQuotaPopupPresentation.detailsScope)
                    QuotaPopupButton(self.refreshing ? "Refreshing…" : "Refresh providers", action: self.refresh)
                        .disabled(self.refreshing)
                        .keyboardShortcut("r", modifiers: .command)
                        .help(
                            "Refresh the selected named account and configured providers; leave other accounts cached.")
                    Spacer(minLength: 0)
                    QuotaPopupButton("Quit", action: self.quit).keyboardShortcut("q", modifiers: .command)
                }
                Text("Details: system/managed accounts · shared history")
                    .font(.system(size: 10)).foregroundStyle(Self.color(0x576A80))
            }
        }
        .padding(.horizontal, 14).padding(.vertical, 12)
        .foregroundStyle(Self.color(0x203148))
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
        .background(Self.color(0xF6F8FB), in: RoundedRectangle(cornerRadius: 12))
        .overlay(RoundedRectangle(cornerRadius: 12).strokeBorder(Self.color(0xCBD5E2), lineWidth: 1))
        .environment(\.colorScheme, .light)
        .accessibilityIdentifier("NamedQuotaPopup")
    }

    private var codexColumn: some View {
        VStack(alignment: .leading, spacing: 7) {
            HStack(spacing: 8) {
                Text("Codex").font(.system(size: 14, weight: .bold))
                    .foregroundStyle(Self.color(0x293E59))
                Spacer(minLength: 4)
                let count = self.presentation.cards.count
                Text("\(count) \(count == 1 ? "account" : "accounts")")
                    .font(.system(size: 11)).foregroundStyle(Self.color(0x576A80))
                QuotaPopupButton("Check all", action: self.checkAll)
                    .disabled(!self.presentation.canCheckAll)
                    .help("Check every named Codex account. Opening this popup never checks accounts.")
            }
            VStack(spacing: 6) {
                if self.presentation.cards.isEmpty {
                    Text("No named accounts available. Check discovery in Settings.")
                        .font(.system(size: 12)).padding(12).frame(maxWidth: .infinity, alignment: .leading)
                }
                ForEach(self.presentation.cards) { card in
                    NamedQuotaPopupCard(
                        card: card,
                        canSelect: self.presentation.canSelect,
                        select: { self.select(card.id) },
                        check: { self.check(card.id) },
                        ping: { control in self.pingWarmup(control, card.title) },
                        toggleAuto: { control, enabled in self.toggleWarmup(control, card.title, enabled) })
                }
            }
        }
        .accessibilityIdentifier("NamedQuotaPopup.CodexColumn")
    }

    private func antigravityColumn(_ section: NamedQuotaAntigravitySection) -> some View {
        VStack(alignment: .leading, spacing: 7) {
            HStack(spacing: 8) {
                Text("Antigravity").font(.system(size: 14, weight: .bold))
                    .foregroundStyle(Self.color(0x293E59))
                Spacer(minLength: 4)
                Text(section.countLabel)
                    .font(.system(size: 11)).foregroundStyle(Self.color(0x576A80))
                QuotaPopupButton(section.refreshing ? "Refreshing…" : "Refresh", action: self.refreshAntigravity)
                    .disabled(!section.canRefresh)
                    .help("Refresh only Antigravity")
            }
            VStack(spacing: 6) {
                ForEach(section.cards) { card in
                    NamedQuotaAntigravityCardView(
                        card: card,
                        ping: { control in self.pingWarmup(control, card.title) },
                        toggleAuto: { control, enabled in self.toggleWarmup(control, card.title, enabled) },
                        toggleFollowup: { control, enabled in self.toggleFollowup(control, card.title, enabled) })
                }
            }
        }
        .accessibilityIdentifier("NamedQuotaPopup.AntigravityColumn")
    }

    static func color(_ hex: UInt32) -> Color {
        let color = ProviderColor(hex: hex)
        return Color(red: color.red, green: color.green, blue: color.blue)
    }
}

private struct NamedQuotaPopupCard: View {
    let card: NamedQuotaPopupPresentation.Card
    let canSelect: Bool
    let select: () -> Void
    let check: () -> Void
    let ping: (NamedQuotaPopupWarmupControl) -> Void
    let toggleAuto: (NamedQuotaPopupWarmupControl, Bool) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            HStack(spacing: 4) {
                QuotaPopupButton(
                    self.card.title,
                    compact: true,
                    foreground: NamedQuotaPopupView.color(self.card.titleColor),
                    action: self.select)
                    .font(.system(size: 14, weight: .bold))
                    .disabled(!self.canSelect)
                    .help(self.card.titleHelp)
                    .accessibilityLabel(self.card.planLabel.map {
                        "Select \(self.card.title) (\($0)) for polling"
                    } ?? "Select \(self.card.title) for polling")
                if self.card.selected {
                    Text("Selected").font(.system(size: 10, weight: .bold))
                        .foregroundStyle(NamedQuotaPopupView.color(0x315FB2))
                        .fixedSize()
                }
                Spacer(minLength: 2)
                Text(self.card.value).font(.system(size: 16, weight: .bold)).monospacedDigit()
                    .foregroundStyle(NamedQuotaPopupView.color(self.card.palette.ink))
                    .fixedSize()
                QuotaPopupButton("Check \(self.card.title)", icon: "arrow.clockwise", action: self.check)
                    .disabled(!self.card.canCheck)
                    .help("Check this account only")
                if let control = self.card.warmupControl {
                    QuotaPopupWarmupHeaderControls(
                        title: self.card.title,
                        control: control,
                        ping: { self.ping(control) },
                        toggleAuto: { self.toggleAuto(control, $0) })
                }
            }
            ForEach(self.card.lanes) { lane in
                if self.card.lanes.count > 1 {
                    Text(
                        "\(lane.title) · " +
                            "\(NamedQuotaPopupPresentation.Card.value(lane.remaining, showUsed: self.card.showUsed))" +
                            " · \(lane.reset)")
                        .font(.system(size: 11)).lineLimit(1).truncationMode(.tail)
                        .help(lane.reset)
                }
                // An unknown lane has no filled or empty quantitative bar.
                if let remaining = lane.remaining {
                    QuotaPopupBar(
                        fillFraction: CGFloat(self.card.showUsed ? 100 - remaining : remaining) / 100,
                        ink: NamedQuotaPopupPresentation.Palette.quota(remaining).ink)
                        .accessibilityLabel("\(lane.title) quota")
                        .accessibilityValue(
                            NamedQuotaPopupPresentation.Card.value(remaining, showUsed: self.card.showUsed))
                }
            }
            ForEach(self.card.creditLines, id: \.self) { line in
                Text(line).font(.system(size: 11, weight: .semibold))
                    .fixedSize(horizontal: false, vertical: true)
                    .help(
                        "Read-only credit information. No purchase, paid usage, redemption or warm-up is enabled.")
            }
            Text(self.card.note).font(.system(size: 11))
                .foregroundStyle(NamedQuotaPopupView.color(0x46586D))
                .fixedSize(horizontal: false, vertical: true).help(self.card.help)
            ForEach(self.card.paceLines) { line in
                Text(line.text).font(.system(size: 11))
                    .foregroundStyle(NamedQuotaPopupView.color(0x46586D))
                    .fixedSize(horizontal: false, vertical: true).help(line.help)
            }
            if let warmupNote = self.card.warmupNote {
                Text(warmupNote).font(.system(size: 11))
                    .foregroundStyle(NamedQuotaPopupView.color(0x46586D))
                    .fixedSize(horizontal: false, vertical: true)
            }
        }
        .padding(.horizontal, 10).padding(.vertical, 7)
        .frame(maxWidth: .infinity, minHeight: 76, alignment: .topLeading)
        .background(NamedQuotaPopupView.color(self.card.palette.surface), in: RoundedRectangle(cornerRadius: 8))
        .overlay(RoundedRectangle(cornerRadius: 8).strokeBorder(
            NamedQuotaPopupView.color(self.card.selected ? 0x638ED4 : self.card.palette.surface), lineWidth: 1))
        .accessibilityElement(children: .contain)
        .accessibilityLabel(self.card.accessibilityLabel)
        .accessibilityIdentifier("NamedQuotaPopup.Account.\(self.card.id)")
    }
}

private struct NamedQuotaAntigravityCardView: View {
    let card: NamedQuotaAntigravityCard
    let ping: (NamedQuotaPopupWarmupControl) -> Void
    let toggleAuto: (NamedQuotaPopupWarmupControl, Bool) -> Void
    let toggleFollowup: (NamedQuotaPopupWarmupControl, Bool) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            HStack(spacing: 4) {
                Text(self.card.title)
                    .font(.system(size: 14, weight: .bold))
                    .foregroundStyle(NamedQuotaPopupView.color(CodexPlanStyle.defaultInk))
                    .lineLimit(2)
                    .fixedSize(horizontal: false, vertical: true)
                    .help(self.card.title)
                Spacer(minLength: 2)
                Text(self.card.valueText)
                    .font(.system(size: 16, weight: .bold)).monospacedDigit()
                    .foregroundStyle(NamedQuotaPopupView.color(self.card.palette.ink))
                    .fixedSize()
                    .help(self.card.valueHelp)
                if let control = self.card.warmupControl {
                    QuotaPopupWarmupHeaderControls(
                        title: self.card.title,
                        control: control,
                        ping: { self.ping(control) },
                        toggleAuto: { self.toggleAuto(control, $0) })
                }
            }
            if let fillFraction = self.card.barFillFraction {
                QuotaPopupBar(fillFraction: fillFraction, ink: self.card.palette.ink)
                    .accessibilityLabel("\(self.card.title) quota")
                    .accessibilityValue(self.card.valueText)
            }
            Text(self.card.note).font(.system(size: 11))
                .foregroundStyle(NamedQuotaPopupView.color(0x46586D))
                .fixedSize(horizontal: false, vertical: true)
                .help(self.card.help)
            if let pace = self.card.paceLine {
                Text(pace.text).font(.system(size: 11))
                    .foregroundStyle(NamedQuotaPopupView.color(0x46586D))
                    .fixedSize(horizontal: false, vertical: true)
                    .help(pace.help)
            }
            ForEach(self.card.warmupLines, id: \.self) { line in
                Text(line).font(.system(size: 11))
                    .foregroundStyle(NamedQuotaPopupView.color(0x46586D))
                    .fixedSize(horizontal: false, vertical: true)
            }
            if let control = self.card.warmupControl, control.showsFollowup {
                QuotaPopupCheckToggle(
                    label: control.followupLabel,
                    isOn: control.followupEnabled,
                    fontSize: 11,
                    action: { self.toggleFollowup(control, !control.followupEnabled) })
                    .disabled(!control.canToggleFollowup)
                    .help(control.followupHelp)
                    .accessibilityLabel("One morning-reset follow-up ping for \(self.card.title)")
                    .padding(.top, 2)
            }
        }
        .padding(.horizontal, 10).padding(.vertical, 7)
        .frame(maxWidth: .infinity, minHeight: 76, alignment: .topLeading)
        .background(NamedQuotaPopupView.color(self.card.palette.surface), in: RoundedRectangle(cornerRadius: 8))
        .accessibilityElement(children: .contain)
        .accessibilityLabel(self.card.accessibilityLabel)
        .accessibilityIdentifier("NamedQuotaPopup.Antigravity.\(self.card.id)")
    }
}

private struct QuotaPopupWarmupHeaderControls: View {
    let title: String
    let control: NamedQuotaPopupWarmupControl
    let ping: () -> Void
    let toggleAuto: (Bool) -> Void

    var body: some View {
        HStack(spacing: 4) {
            QuotaPopupButton(
                "Send ping to \(self.title)",
                icon: "play.fill",
                iconColor: NamedQuotaPopupView.color(0x5E8C31),
                action: self.ping)
                .disabled(!self.control.canPing)
                .help(self.control.pingHelp)
            QuotaPopupCheckToggle(
                label: self.control.toggleLabel,
                isOn: self.control.isEnabled,
                fontSize: 12,
                action: { self.toggleAuto(!self.control.isEnabled) })
                .disabled(!self.control.canToggle)
                .help(self.control.toggleHelp)
                .accessibilityLabel(self.control.isMorning ?
                    "Daily \(self.control.toggleLabel) ping for \(self.title)" :
                    "Automatic post-reset ping for \(self.title)")
        }
        .fixedSize()
    }
}

private struct QuotaPopupCheckToggle: View {
    let label: String
    let isOn: Bool
    let fontSize: CGFloat
    let action: () -> Void
    @Environment(\.isEnabled) private var isEnabled

    var body: some View {
        Button(action: self.action) {
            HStack(spacing: 4) {
                Image(systemName: self.isOn ? "checkmark.square.fill" : "square")
                    .font(.system(size: self.fontSize))
                    .foregroundStyle(self.isOn ?
                        NamedQuotaPopupView.color(0x203148) :
                        NamedQuotaPopupView.color(0x657487))
                Text(self.label)
                    .font(.system(size: self.fontSize))
                    .foregroundStyle(NamedQuotaPopupView.color(0x203148))
                    .lineLimit(1)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .opacity(self.isEnabled ? 1 : 0.45)
    }
}

private struct QuotaPopupBar: View {
    let fillFraction: CGFloat
    let ink: UInt32

    var body: some View {
        GeometryReader { geometry in
            Capsule().fill(.white)
            Capsule()
                .fill(NamedQuotaPopupView.color(self.ink))
                .frame(width: geometry.size.width * min(1, max(0, self.fillFraction)))
        }
        .frame(height: 5)
    }
}

private struct QuotaPopupButton: View {
    let title: String
    var icon: String?
    var iconColor: Color?
    var compact = false
    var foreground: Color?
    let action: () -> Void
    @Environment(\.isEnabled) private var isEnabled
    @State private var hovered = false
    @FocusState private var focused: Bool

    init(
        _ title: String,
        icon: String? = nil,
        iconColor: Color? = nil,
        compact: Bool = false,
        foreground: Color? = nil,
        action: @escaping () -> Void)
    {
        self.title = title
        self.icon = icon
        self.iconColor = iconColor
        self.compact = compact
        self.foreground = foreground
        self.action = action
    }

    var body: some View {
        Button(action: self.action) {
            Group {
                if let icon {
                    Image(systemName: icon).font(.system(size: 12))
                        .foregroundStyle(self.iconColor ?? NamedQuotaPopupView.color(0x263C57))
                        .frame(width: 15, height: 15)
                } else {
                    Text(self.title).lineLimit(1).truncationMode(.middle)
                        .foregroundStyle(self.foreground ?? NamedQuotaPopupView.color(0x203148))
                }
            }
            .padding(.horizontal, self.compact ? 0 : self.icon == nil ? 9 : 3)
            .padding(.vertical, self.compact ? 2 : 4)
            .background(
                self.compact ? Color.clear :
                    self.icon != nil ?
                    (self.hovered ? NamedQuotaPopupView.color(0xFFFFFF) : Color.clear) :
                    NamedQuotaPopupView.color(self.hovered ? 0xE8EFF8 : 0xFFFFFF),
                in: RoundedRectangle(cornerRadius: 5))
            .overlay(RoundedRectangle(cornerRadius: 5).strokeBorder(
                self.focused ? NamedQuotaPopupView.color(0x315FB2) :
                    self.compact || self.icon != nil ? .clear : NamedQuotaPopupView.color(0xCBD5E2),
                lineWidth: self.focused ? 2 : 1))
            .opacity(self.isEnabled ? 1 : 0.45)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain).focused(self.$focused)
        .onHover { self.hovered = $0 }
        .accessibilityLabel(self.title)
    }
}
