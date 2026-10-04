import CodexBarCore
import Foundation
import Testing
@testable import CodexBar

@MainActor
struct NamedQuotaPopupTests {
    @Test
    func `seven stable account cards match Linux tints without inventing unchecked quota`() {
        let value = QuotaPopupFixture.presentation()
        #expect(value.cards.count == 7)
        #expect(value.cards.map(\.palette.surface) == [
            0xE3F2E9, 0xFBF3D6, 0xFFF0DE, 0xFBE7E5, 0xFBE7E5, 0xEEF2F6, 0xFBF3D6,
        ])
        #expect(value.cards.map(\.value) == ["76%", "48%", "11%", "3%", "0%", "—", "29%"])
        #expect(value.cards[0].selected)
        #expect(value.cards[5].lanes.isEmpty)
        #expect(value.cards[5].note == "Not checked")
        #expect(value.cards[6].note.contains("last-known reading"))
        #expect(value.cards[6].note.contains("Cached · 2h ago"))
    }

    @Test(arguments: [0, 5, 6, 20, 21, 50, 51, 100])
    func `threshold colors follow remaining quota even when displaying used`(left: Int) {
        let palette = NamedQuotaPopupPresentation.Palette.quota(left)
        let expected: UInt32 = left <= 5 ? 0xA72F36 : left <= 20 ? 0x985612 : left <= 50 ? 0x826413 : 0x20704E
        #expect(palette.ink == expected)
        #expect(NamedQuotaPopupPresentation.Card.value(left, showUsed: true) == "\(100 - left)%")
        #expect(NamedQuotaPopupPresentation.Card.value(nil, showUsed: true) == "—")
    }

    @Test
    func `updates retain row order identity and privacy without sorting by quota`() {
        let before = QuotaPopupFixture.presentation()
        var rows = QuotaPopupFixture.rows()
        rows[0].quota = QuotaPopupFixture.quota(remaining: 1)
        rows[3].checkingQuota = true
        let after = QuotaPopupFixture.presentation(rows: rows)
        #expect(after.cards.map(\.id) == before.cards.map(\.id))
        #expect(after.cards.map(\.title) == before.cards.map(\.title))
        #expect(after.cards[0].value == "1%")
        #expect(after.cards[3].note.hasPrefix("Checking"))
        #expect(!after.cards[3].canCheck)
        #expect(!after.canCheckAll)
        #expect(after.cards.allSatisfy { !$0.title.contains("auth-") })
        let revealed = QuotaPopupFixture.presentation(showNames: true)
        #expect(revealed.cards[0].title == "auth-fixture-1.json")
    }

    @Test
    func `unknown and placeholder lanes do not draw zero or full bars and supplemental data stays secondary`() {
        var rows = QuotaPopupFixture.rows()
        rows[0].quota = CodexNamedQuota(
            session: .init(
                usedPercent: 0,
                windowMinutes: 300,
                resetsAt: nil,
                resetDescription: nil,
                isSyntheticPlaceholder: true),
            weekly: .init(usedPercent: .nan, windowMinutes: 10080, resetsAt: nil, resetDescription: nil),
            extra: [.init(
                id: "review",
                title: "Code review",
                window: .init(usedPercent: 0, windowMinutes: nil, resetsAt: nil, resetDescription: nil))],
            fetchedAt: QuotaPopupFixture.now)
        let card = QuotaPopupFixture.presentation(rows: rows).cards[0]
        #expect(card.value == "—")
        #expect(card.lanes.count == 1)
        #expect(card.lanes[0].remaining == nil)
        #expect(card.lanes[0].id == "weekly")
        #expect(card.note.hasPrefix("Reset time unknown"))
        #expect(NamedQuotaPopupPresentation.detailsScope.contains("not the named-account selection"))
    }

    @Test
    func `exhausted cards distinguish usage and reset credits and never borrow another rows balance`() {
        var rows = QuotaPopupFixture.rows()
        rows[0].quota = QuotaPopupFixture.quota(remaining: 0, credits: .init(
            usageBalance: 250, resetAvailableCount: 1, checkedAt: QuotaPopupFixture.now))
        rows[1].quota = QuotaPopupFixture.quota(remaining: 0)
        rows[2].quota = QuotaPopupFixture.quota(remaining: 0, credits: .init(
            usageBalance: 0, resetAvailableCount: 0, checkedAt: QuotaPopupFixture.now))
        rows[3].quota = QuotaPopupFixture.quota(remaining: 1, credits: .init(
            usageBalance: 999, resetAvailableCount: 2, checkedAt: QuotaPopupFixture.now))
        let cards = QuotaPopupFixture.presentation(rows: rows).cards
        #expect(cards[0].creditLines == ["Usage credits: 250", "Limit-reset credits: 1"])
        #expect(cards[1].creditLines == ["Usage credits: —", "Limit-reset credits: —"])
        #expect(cards[2].creditLines == ["Usage credits: 0", "Limit-reset credits: 0"])
        #expect(cards[3].creditLines.isEmpty)
        #expect(cards[5].creditLines.isEmpty)
    }

    @Test
    func `withheld balances and expired reset credits stay explicitly unknown`() {
        let summary = CodexNamedCredits(
            usageAvailable: true,
            resetAvailableCount: 1,
            resetValidUntil: QuotaPopupFixture.now,
            checkedAt: QuotaPopupFixture.now,
            balanceLookupFailed: true)
        #expect(NamedQuotaPopupPresentation.creditLines(summary, now: QuotaPopupFixture.now) == [
            "Usage credits available · balance unknown", "Limit-reset credits: — · check required",
        ])
        let tiny = CodexNamedCredits(usageBalance: 0.001, checkedAt: QuotaPopupFixture.now)
        #expect(NamedQuotaPopupPresentation.creditLines(tiny, now: QuotaPopupFixture.now)[0]
            .hasPrefix("Usage credits: <"))
    }

    @Test
    func `routing changes only the Codex or merged primary popup when discovery is enabled`() {
        #expect(NamedQuotaPopupRouting.usesPanel(namedAccountsEnabled: true, codexEnabled: true, provider: .codex))
        #expect(NamedQuotaPopupRouting.usesPanel(namedAccountsEnabled: true, codexEnabled: true, provider: nil))
        #expect(!NamedQuotaPopupRouting.usesPanel(namedAccountsEnabled: true, codexEnabled: true, provider: .claude))
        #expect(!NamedQuotaPopupRouting.usesPanel(namedAccountsEnabled: false, codexEnabled: true, provider: nil))
        #expect(!NamedQuotaPopupRouting.usesPanel(namedAccountsEnabled: true, codexEnabled: false, provider: nil))
    }

    @Test
    func `placement clamps to small and negative origin screens`() {
        for screen in [
            CGRect(x: 0, y: 30, width: 1440, height: 840),
            CGRect(x: -1920, y: 0, width: 1920, height: 1080),
            CGRect(x: 0, y: 0, width: 340, height: 500),
        ] {
            for point in [
                CGPoint(x: screen.minX, y: screen.maxY), CGPoint(x: screen.maxX, y: screen.maxY),
                CGPoint(x: screen.minX, y: screen.minY), CGPoint(x: screen.maxX, y: screen.minY),
            ] {
                let frame = NamedQuotaPopupRouting.frame(
                    visible: screen,
                    anchor: CGRect(origin: point, size: CGSize(width: 20, height: 20)),
                    desired: QuotaPopupFixture.presentation().desiredSize)
                #expect(screen.contains(frame))
                #expect(frame.width <= 420)
                #expect(frame.height <= screen.height)
            }
        }
    }

    @Test
    func `Escape dismisses while screenshot shortcuts and anchor clicks pass through`() {
        #expect(NamedQuotaPopupRouting.dismissesKey(
            keyCode: 53, command: false, shift: false, option: false, control: false))
        for key in [UInt16(20), 21, 23, 53] {
            #expect(!NamedQuotaPopupRouting.dismissesKey(
                keyCode: key, command: true, shift: true, option: false, control: false))
        }
        let panel = CGRect(x: 100, y: 100, width: 420, height: 720)
        let anchor = CGRect(x: 280, y: 830, width: 24, height: 24)
        #expect(!NamedQuotaPopupRouting.dismissesClick(point: anchor.center, panel: panel, anchor: anchor))
        #expect(!NamedQuotaPopupRouting.dismissesClick(point: panel.center, panel: panel, anchor: anchor))
        #expect(NamedQuotaPopupRouting.dismissesClick(point: .zero, panel: panel, anchor: anchor))
    }

    @Test
    func `view construction and selected polling actions keep the existing model boundary`() async {
        let store = QuotaPopupMemoryStore()
        let counter = QuotaPopupCounter()
        let accounts = QuotaPopupFixture.rows().map(\.account)
        let model = CodexNamedAccountsModel(
            home: URL(fileURLWithPath: "/fixture"),
            temporaryRoot: URL(fileURLWithPath: "/fixture/tmp"),
            persistence: store,
            dependencies: .init(
                discover: { _ in accounts },
                matches: { _ in true },
                quota: { account in
                    counter.checked.append(account.id)
                    return QuotaPopupFixture.quota(remaining: 40)
                },
                activity: { _, _, _ in throw CodexAccountActivityError.unsupportedBinary },
                now: { QuotaPopupFixture.now }))
        model.discover()
        let makeView = {
            NamedQuotaPopupView(
                presentation: .init(model: model, hidePersonalInfo: true, showUsed: false, now: QuotaPopupFixture.now),
                select: model.select,
                check: { id in Task { await model.refreshQuota(id: id) } },
                checkAll: {},
                refresh: {},
                details: {},
                settings: {},
                close: {},
                quit: {})
        }
        _ = makeView()
        _ = makeView() // Reopening/rebuilding the presentation is read-only.
        #expect(counter.checked.isEmpty)
        makeView().select(accounts[3].id)
        #expect(model.selectedID == accounts[3].id)
        #expect(counter.checked.isEmpty)
        await model.tick()
        #expect(counter.checked == [accounts[3].id])
        #expect(model.document.warmups.isEmpty)
        let updated = NamedQuotaPopupPresentation(
            model: model,
            hidePersonalInfo: true,
            showUsed: false,
            now: QuotaPopupFixture.now)
        #expect(updated.cards.filter { $0.remaining != nil }.map(\.id) == [accounts[3].id])
    }
}

@MainActor
enum QuotaPopupFixture {
    nonisolated static let now = Date(timeIntervalSince1970: 1_900_000_000)

    nonisolated static func quota(
        remaining: Double,
        age: TimeInterval = 0,
        credits: CodexNamedCredits? = nil) -> CodexNamedQuota
    {
        CodexNamedQuota(
            session: nil,
            weekly: .init(
                usedPercent: 100 - remaining,
                windowMinutes: 10080,
                resetsAt: self.now.addingTimeInterval(277_200),
                resetDescription: nil),
            fetchedAt: self.now.addingTimeInterval(-age),
            credits: credits)
    }

    static func rows() -> [CodexNamedAccountsModel.Row] {
        let values: [Double?] = [76, 48, 11, 3, 0, nil, 29]
        return values.enumerated().map { index, value in
            CodexNamedAccountsModel.Row(
                account: .init(
                    fileURL: URL(fileURLWithPath: "/fixture/auth-fixture-\(index + 1).json"),
                    fingerprint: "fixture-only-\(index)",
                    identityKey: "fixture-identity-\(index)"),
                quota: value.map {
                    self.quota(
                        remaining: $0,
                        age: index == 6 ? 7200 : 120,
                        credits: index == 4 ? .init(
                            usageBalance: 250, resetAvailableCount: 1, checkedAt: self.now) : nil)
                },
                restored: index == 6,
                quotaError: index == 6 ? "Synthetic offline failure" : nil)
        }
    }

    static func presentation(
        rows: [CodexNamedAccountsModel.Row]? = nil,
        showNames: Bool = false,
        showPace: Bool = true) -> NamedQuotaPopupPresentation
    {
        let rows = rows ?? self.rows()
        return NamedQuotaPopupPresentation(
            rows: rows,
            selectedID: rows.first?.id,
            showFileNames: showNames,
            showUsed: false,
            showPace: showPace,
            now: self.now)
    }

    static func pacePresentation() -> NamedQuotaPopupPresentation {
        var rows = self.rows()
        rows[0].quota = self.quota(remaining: 100)
        rows[1].quota = CodexNamedQuota(
            session: nil,
            weekly: .init(
                usedPercent: 60,
                windowMinutes: 10080,
                resetsAt: self.now.addingTimeInterval(302_400),
                resetDescription: nil),
            fetchedAt: self.now)
        return self.presentation(rows: rows)
    }
}

extension CGRect {
    fileprivate var center: CGPoint {
        CGPoint(x: self.midX, y: self.midY)
    }
}

@MainActor
private final class QuotaPopupCounter {
    var checked: [String] = []
}

private final class QuotaPopupMemoryStore: NativeAccountToolsStoring, @unchecked Sendable {
    private let lock = NSLock()
    private var document: NativeAccountToolsDocument = {
        var value = NativeAccountToolsDocument()
        value.discoveryEnabled = true
        return value
    }()

    func load() -> NativeAccountToolsDocument { self.lock.withLock { self.document } }
    func save(_ document: NativeAccountToolsDocument) { self.lock.withLock { self.document = document } }
}
