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
        #expect(revealed.cards[0].title == "fixture-1")
        #expect(CodexNamedAccount.displayLabel(forFileName: "auth.json") == "default")
        #expect(CodexNamedAccount.displayLabel(forFileName: "auth-work.json") == "work")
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
    func `exhausted cards distinguish usage and reset credits and non exhausted show only positive balance`() {
        var rows = QuotaPopupFixture.rows()
        rows[0].quota = QuotaPopupFixture.quota(remaining: 0, credits: .init(
            usageBalance: 250, resetAvailableCount: 1, checkedAt: QuotaPopupFixture.now))
        rows[1].quota = QuotaPopupFixture.quota(remaining: 0)
        rows[2].quota = QuotaPopupFixture.quota(remaining: 0, credits: .init(
            usageBalance: 0, resetAvailableCount: 0, checkedAt: QuotaPopupFixture.now))
        rows[3].quota = QuotaPopupFixture.quota(remaining: 1, credits: .init(
            usageBalance: 999, resetAvailableCount: 2, checkedAt: QuotaPopupFixture.now))
        rows[4].quota = QuotaPopupFixture.quota(remaining: 90, credits: .init(
            usageBalance: 0, resetAvailableCount: 0, checkedAt: QuotaPopupFixture.now))
        let cards = QuotaPopupFixture.presentation(rows: rows).cards
        #expect(cards[0].creditLines == ["Usage credits: 250", "Limit-reset credits: 1"])
        #expect(cards[1].creditLines == ["Usage credits: —", "Limit-reset credits: —"])
        #expect(cards[2].creditLines == ["Usage credits: 0", "Limit-reset credits: 0"])
        #expect(cards[3].creditLines == ["Usage credits: 999"])
        #expect(cards[4].creditLines.isEmpty)
        #expect(cards[5].creditLines.isEmpty)
    }

    @Test
    func `codex plan tinting matches Linux subscription palette and retains unknown default`() {
        var rows = QuotaPopupFixture.rows()
        rows[0].quota = QuotaPopupFixture.quota(remaining: 98, plan: "pro")
        rows[1].quota = QuotaPopupFixture.quota(remaining: 95, plan: "plus")
        rows[2].quota = QuotaPopupFixture.quota(remaining: 80, plan: "team")
        rows[3].quota = QuotaPopupFixture.quota(remaining: 50, plan: "free")
        rows[4].quota = QuotaPopupFixture.quota(remaining: 10, plan: "unknown_tier")
        let cards = QuotaPopupFixture.presentation(rows: rows, showNames: true).cards
        #expect(cards[0].titleColor == 0x285A85)
        #expect(cards[0].planLabel == "Pro")
        #expect(cards[0].titleHelp.contains("fixture-1 · Pro"))
        #expect(CodexPlanStyle(plan: "promax") == CodexPlanStyle(plan: "pro_max"))
        #expect(CodexPlanStyle(plan: "promax").label == "Pro Max")
        #expect(CodexPlanStyle(plan: "promax").color == 0x285A85)
        #expect(cards[1].titleColor == 0x3C6094)
        #expect(cards[1].planLabel == "Plus")
        #expect(cards[2].titleColor == 0x326774)
        #expect(cards[2].planLabel == "Team")
        #expect(cards[3].titleColor == 0x58677A)
        #expect(cards[3].planLabel == "Free")
        #expect(cards[4].titleColor == CodexPlanStyle.defaultInk)
        #expect(cards[4].planLabel == nil)
    }

    @Test
    func `antigravity column shows truthful percentages unused timers hidden disabled bars and two column sizing`() {
        let presentation = QuotaPopupFixture.combinedPresentation()
        #expect(presentation.desiredSize(availableWidth: 1440).width == 740)
        #expect(presentation.desiredSize(availableWidth: 500).width == 420)
        guard let antigravity = presentation.antigravity else {
            Issue.record("Expected Antigravity section")
            return
        }
        #expect(antigravity.metricCount == 4)
        #expect(antigravity.countLabel == "4 metrics")
        #expect(antigravity.cards.map(\.title) == [
            "Gemini 5-hour", "Gemini weekly", "Claude/GPT 5-hour", "Claude/GPT weekly",
        ])
        // Tiny non-zero usage (0.29% used -> 99.71% left) stays ">99%" rather than rounding to 100%.
        #expect(antigravity.cards[3].valueText == ">99%")
        #expect(antigravity.cards[3].valueHelp.contains("99.7100%"))
        #expect(NamedQuotaAntigravityPresentation.percentText(usedPercent: 0.29, showUsed: true) == "<1%")
        #expect(NamedQuotaAntigravityPresentation.percentText(usedPercent: 0, showUsed: false) == "100%")
        // Unstarted full window retains its explicit timer-starts-on-use copy.
        #expect(antigravity.cards[2].valueText == "100%")
        #expect(antigravity.cards[2].note.contains("Quota available · timer starts on use"))
        #expect(antigravity.cards[0].note.contains("Quota checked · "))
        #expect(antigravity.cards[1].paceLine?.text.hasPrefix("At this pace:") == true)
        #expect(antigravity.cards[0].warmupControl?.showsFollowup == true)
        #expect(antigravity.cards[1].warmupControl?.showsFollowup == false)
    }

    @Test
    func `disabled antigravity five hour bucket stays hidden while exhausted weekly remains visible`() {
        let snapshot = UsageSnapshot(
            primary: nil,
            secondary: nil,
            extraRateWindows: [
                NamedRateWindow(
                    id: "antigravity-quota-summary-3p-weekly",
                    title: "Claude/GPT weekly",
                    window: RateWindow(
                        usedPercent: 100,
                        windowMinutes: 10080,
                        resetsAt: QuotaPopupFixture.now.addingTimeInterval(43200),
                        resetDescription: nil),
                    usageKnown: true),
                NamedRateWindow(
                    id: "antigravity-quota-summary-3p-5h",
                    title: "Claude/GPT 5-hour",
                    window: RateWindow(
                        usedPercent: 0,
                        windowMinutes: 300,
                        resetsAt: nil,
                        resetDescription: "Inactive"),
                    usageKnown: false),
            ],
            updatedAt: QuotaPopupFixture.now)
        let presentation = NamedQuotaPopupPresentation(
            rows: QuotaPopupFixture.rows(),
            selectedID: nil,
            showFileNames: false,
            showUsed: false,
            antigravity: NamedQuotaPopupAntigravityInput(snapshot: snapshot),
            now: QuotaPopupFixture.now)
        #expect(presentation.antigravity?.cards.map(\.title) == ["Claude/GPT weekly"])
        #expect(presentation.antigravity?.cards.first?.valueText == "0%")
        #expect(presentation.antigravity?.countLabel == "1 metric")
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
        credits: CodexNamedCredits? = nil,
        plan: String? = nil) -> CodexNamedQuota
    {
        CodexNamedQuota(
            session: nil,
            weekly: .init(
                usedPercent: 100 - remaining,
                windowMinutes: 10080,
                resetsAt: self.now.addingTimeInterval(277_200),
                resetDescription: nil),
            fetchedAt: self.now.addingTimeInterval(-age),
            credits: credits,
            plan: plan)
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

    static func combinedPresentation() -> NamedQuotaPopupPresentation {
        var rows = self.rows()
        rows[0].quota = self.quota(
            remaining: 100,
            credits: .init(usageBalance: 50724, checkedAt: self.now),
            plan: "pro")
        rows[1].quota = CodexNamedQuota(
            session: nil,
            weekly: .init(
                usedPercent: 60,
                windowMinutes: 10080,
                resetsAt: self.now.addingTimeInterval(302_400),
                resetDescription: nil),
            fetchedAt: self.now,
            credits: .init(usageBalance: 41330, checkedAt: self.now),
            plan: "plus")
        rows[2].quota = self.quota(remaining: 98, plan: "team")
        rows[3].quota = self.quota(remaining: 11, plan: "free")
        let snapshot = UsageSnapshot(
            primary: nil,
            secondary: nil,
            extraRateWindows: [
                NamedRateWindow(
                    id: "antigravity-quota-summary-gemini-5h",
                    title: "Gemini 5-hour",
                    window: RateWindow(
                        usedPercent: 3.0,
                        windowMinutes: 300,
                        resetsAt: self.now.addingTimeInterval(14400),
                        resetDescription: nil),
                    usageKnown: true),
                NamedRateWindow(
                    id: "antigravity-quota-summary-gemini-weekly",
                    title: "Gemini weekly",
                    window: RateWindow(
                        usedPercent: 23.3,
                        windowMinutes: 10080,
                        resetsAt: self.now.addingTimeInterval(302_400),
                        resetDescription: nil),
                    usageKnown: true),
                NamedRateWindow(
                    id: "antigravity-quota-summary-3p-5h",
                    title: "Claude/GPT 5-hour",
                    window: RateWindow(
                        usedPercent: 0,
                        windowMinutes: 300,
                        resetsAt: nil,
                        resetDescription: "Quota available · timer starts on use"),
                    usageKnown: true),
                NamedRateWindow(
                    id: "antigravity-quota-summary-3p-weekly",
                    title: "Claude/GPT weekly",
                    window: RateWindow(
                        usedPercent: 0.29,
                        windowMinutes: 10080,
                        resetsAt: self.now.addingTimeInterval(432_000),
                        resetDescription: nil),
                    usageKnown: true),
            ],
            updatedAt: self.now)
        return NamedQuotaPopupPresentation(
            rows: rows,
            selectedID: rows.first?.id,
            showFileNames: true,
            showUsed: false,
            showPace: true,
            antigravity: NamedQuotaPopupAntigravityInput(snapshot: snapshot),
            now: self.now)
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
