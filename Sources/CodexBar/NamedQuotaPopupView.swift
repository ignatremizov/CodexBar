import CodexBarCore
import SwiftUI

struct NamedQuotaPopupView: View {
    let presentation: NamedQuotaPopupPresentation
    var fixtureLabel: String?
    let select: (String) -> Void
    let check: (String) -> Void
    let checkAll: () -> Void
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
            HStack(spacing: 8) {
                Text("Codex").font(.system(size: 14, weight: .bold))
                Spacer(minLength: 4)
                Text("\(self.presentation.cards.count) accounts").font(.system(size: 11))
                    .foregroundStyle(Self.color(0x576A80))
                QuotaPopupButton("Check all", action: self.checkAll)
                    .disabled(!self.presentation.canCheckAll)
                    .help("Check every named Codex account. Opening this popup never checks accounts.")
            }
            ScrollView(.vertical) {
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
                            check: { self.check(card.id) })
                    }
                }.padding(1)
            }
            .scrollIndicators(.visible)
            .accessibilityIdentifier("NamedQuotaPopup.Accounts")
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

    var body: some View {
        VStack(alignment: .leading, spacing: 3) {
            HStack(spacing: 5) {
                QuotaPopupButton(self.card.title, compact: true, action: self.select)
                    .font(.system(size: 14, weight: .bold))
                    .disabled(!self.canSelect)
                    .help("Select \(self.card.title) for polling only. Does not switch the CLI login.")
                    .accessibilityLabel("Select \(self.card.title) for polling")
                if self.card.selected {
                    Text("Selected").font(.system(size: 10, weight: .bold))
                        .foregroundStyle(NamedQuotaPopupView.color(0x315FB2))
                }
                Spacer(minLength: 2)
                Text(self.card.value).font(.system(size: 16, weight: .bold)).monospacedDigit()
                    .foregroundStyle(NamedQuotaPopupView.color(self.card.palette.ink))
                QuotaPopupButton("Check \(self.card.title)", icon: "arrow.clockwise", action: self.check)
                    .disabled(!self.card.canCheck)
                    .help("Check this account only")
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
                    GeometryReader { geometry in
                        Capsule().fill(.white)
                        Capsule()
                            .fill(NamedQuotaPopupView.color(NamedQuotaPopupPresentation.Palette.quota(remaining).ink))
                            .frame(width: geometry.size
                                .width * CGFloat(self.card.showUsed ? 100 - remaining : remaining) / 100)
                    }
                    .frame(height: 5)
                    .accessibilityLabel("\(lane.title) quota")
                    .accessibilityValue(NamedQuotaPopupPresentation.Card.value(remaining, showUsed: self.card.showUsed))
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

private struct QuotaPopupButton: View {
    let title: String
    var icon: String?
    var compact = false
    let action: () -> Void
    @Environment(\.isEnabled) private var isEnabled
    @State private var hovered = false
    @FocusState private var focused: Bool

    init(_ title: String, icon: String? = nil, compact: Bool = false, action: @escaping () -> Void) {
        self.title = title
        self.icon = icon
        self.compact = compact
        self.action = action
    }

    var body: some View {
        Button(action: self.action) {
            Group {
                if let icon {
                    Image(systemName: icon).font(.system(size: 13))
                        .frame(width: 16, height: 16)
                } else {
                    Text(self.title).lineLimit(1).truncationMode(.middle)
                }
            }
            .padding(.horizontal, self.compact ? 0 : self.icon == nil ? 9 : 4)
            .padding(.vertical, self.compact ? 2 : 4)
            .background(
                self.compact ? Color.clear : NamedQuotaPopupView.color(self.hovered ? 0xE8EFF8 : 0xFFFFFF),
                in: RoundedRectangle(cornerRadius: 5))
            .overlay(RoundedRectangle(cornerRadius: 5).strokeBorder(
                self.focused ? NamedQuotaPopupView.color(0x315FB2) :
                    self.compact || self.icon != nil ? .clear : NamedQuotaPopupView.color(0xCBD5E2),
                lineWidth: self.focused ? 2 : 1))
            .opacity(self.isEnabled ? 1 : 0.55)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain).focused(self.$focused)
        .onHover { self.hovered = $0 }
        .accessibilityLabel(self.title)
    }
}
