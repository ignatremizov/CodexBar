import CodexBarCore
import Foundation
import Testing
@testable import CodexBar

@MainActor
struct NamedQuotaPaceTests {
    private let now = QuotaPopupFixture.now
    private let week: TimeInterval = 7 * 86400

    @Test
    func `weekly forecast reuses core pace and native days hours formatting`() throws {
        let window = self.window(used: 60, resetIn: self.week / 2)
        let quota = self.quota(weekly: window)
        let line = try #require(self.lines(quota).first)
        let pace = try #require(UsagePace.weekly(window: window, now: self.now))
        let eta = try #require(pace.etaSeconds)
        #expect(abs(eta - (2 * 86400 + 8 * 3600)) < 1)
        #expect(line.id == "weekly")
        #expect(line.text == "Pace at last check: runs out in 2d 8h")
        let native = CodexBarLocalizationOverride.$appLanguage.withValue("en") {
            UsagePaceText.weeklyDetail(provider: .codex, pace: pace, now: self.now).rightLabel
        }
        let nativeLabel = try #require(native)
        #expect(line.text.hasSuffix(nativeLabel.lowercased()))
    }

    @Test
    func `zero and exhausted meters do not add redundant pace text`() {
        for used in [0.0, 100, 125] {
            let lines = self.lines(self.quota(weekly: self.window(used: used, resetIn: self.week / 2)))
            #expect(lines.isEmpty)
        }
        let lasting = self.lines(self.quota(weekly: self.window(used: 10, resetIn: self.week / 2)))
        #expect(lasting.map(\.text) == ["Pace at last check: lasts until reset"])
    }

    @Test(arguments: [
        "nan",
        "infinity",
        "negative",
        "missing reset",
        "invalid reset",
        "expired",
        "reset due",
        "outside window",
        "missing duration",
        "zero duration",
        "negative duration",
        "enormous duration",
        "placeholder",
        "early"
    ])
    func `unknown invalid or unstable quota does not invent a forecast`(scenario: String) {
        let used: Double = switch scenario {
        case "nan": .nan
        case "infinity": .infinity
        case "negative": -1
        default: 60
        }
        let reset: Date? = switch scenario {
        case "missing reset": nil
        case "invalid reset": Date(timeIntervalSince1970: .infinity)
        case "expired": self.now.addingTimeInterval(-1)
        case "reset due": self.now
        case "outside window": self.now.addingTimeInterval(self.week + 1)
        case "early": self.now.addingTimeInterval(self.week - 30)
        default: self.now.addingTimeInterval(self.week / 2)
        }
        let minutes: Int? = switch scenario {
        case "missing duration": nil
        case "zero duration": 0
        case "negative duration": -1
        case "enormous duration": .max
        default: 10080
        }
        let window = RateWindow(
            usedPercent: used,
            windowMinutes: minutes,
            resetsAt: reset,
            resetDescription: nil,
            isSyntheticPlaceholder: scenario == "placeholder")
        let quota = self.quota(weekly: window)
        #expect(self.lines(quota).isEmpty)
        // Invalid reset values must also remain renderable by the containing card.
        var rows = QuotaPopupFixture.rows()
        rows[0].quota = quota
        #expect(QuotaPopupFixture.presentation(rows: rows).cards[0].paceLines.isEmpty)
    }

    @Test
    func `unchecked or invalid observation times stay unknown`() {
        #expect(self.lines(nil).isEmpty)
        for date in [Date(timeIntervalSince1970: .nan), self.now.addingTimeInterval(60)] {
            let quota = CodexNamedQuota(
                session: nil, weekly: self.window(used: 60, resetIn: self.week / 2), fetchedAt: date)
            #expect(self.lines(quota).isEmpty)
        }
        #expect(NamedQuotaPace.lines(
            quota: self.quota(weekly: self.window(used: 60, resetIn: self.week / 2)),
            visible: true,
            workDays: nil,
            now: Date(timeIntervalSince1970: .nan)).isEmpty)
    }

    @Test
    func `cached observations freeze at last check and disappear after their window expires`() {
        let quota = self.quota(weekly: self.window(used: 60, resetIn: self.week / 2))
        let original = self.lines(quota)
        let later = NamedQuotaPace.lines(
            quota: quota, visible: true, workDays: nil, now: self.now.addingTimeInterval(3 * 86400))
        #expect(later == original)
        #expect(later.first?.text.contains("last check") == true)
        #expect(NamedQuotaPace.lines(
            quota: quota, visible: true, workDays: nil, now: self.now.addingTimeInterval(self.week / 2)).isEmpty)
        var rows = QuotaPopupFixture.rows()
        rows[0].quota = quota
        rows[0].restored = true
        rows[0].quotaError = "Synthetic offline error"
        let card = QuotaPopupFixture.presentation(rows: rows).cards[0]
        #expect(card.paceLines == original)
        #expect(card.note.contains("last-known reading"))
        #expect(card.note.contains("Cached"))
    }

    @Test
    func `session and weekly forecasts keep separate values and stable identities`() {
        let session = self.window(used: 75, resetIn: 3 * 3600, minutes: 300)
        let weekly = self.window(used: 10, resetIn: self.week / 2)
        let lines = self.lines(self.quota(session: session, weekly: weekly))
        #expect(lines.map(\.id) == ["session", "weekly"])
        #expect(lines.map(\.text) == [
            "Session · Pace at last check: runs out in 40m",
            "Weekly · Pace at last check: lasts until reset",
        ])
    }

    @Test
    func `Show Pace hides only forecasts without changing account quota credits or row order`() {
        let rows = QuotaPopupFixture.rows()
        let shown = QuotaPopupFixture.presentation(rows: rows)
        let hidden = QuotaPopupFixture.presentation(rows: rows, showPace: false)
        #expect(shown.cards.contains { !$0.paceLines.isEmpty })
        let allForecastsHidden = hidden.cards.allSatisfy(\.paceLines.isEmpty)
        #expect(allForecastsHidden)
        #expect(hidden.cards.map(\.id) == shown.cards.map(\.id))
        #expect(hidden.cards.map(\.value) == shown.cards.map(\.value))
        #expect(hidden.cards.map(\.note) == shown.cards.map(\.note))
        #expect(hidden.cards.map(\.creditLines) == shown.cards.map(\.creditLines))
        #expect(shown.desiredSize.height > hidden.desiredSize.height)
        #expect(shown.cards[0].accessibilityLabel.contains("Pace at last check"))
        #expect(!hidden.cards[0].accessibilityLabel.contains("Pace at last check"))
    }

    @Test
    func `each forecast belongs to its own named quota rather than the selected account`() {
        var rows = QuotaPopupFixture.rows()
        rows[0].quota = self.quota(weekly: self.window(used: 60, resetIn: self.week / 2))
        rows[1].quota = self.quota(weekly: self.window(used: 10, resetIn: self.week / 2))
        rows[2].quota = nil
        let cards = QuotaPopupFixture.presentation(rows: rows).cards
        #expect(cards[0].paceLines.first?.text.contains("runs out in 2d 8h") == true)
        #expect(cards[1].paceLines.first?.text.contains("lasts until reset") == true)
        #expect(cards[2].paceLines.isEmpty)
        rows[0].quota = self.quota(weekly: self.window(used: 100, resetIn: self.week / 2))
        #expect(QuotaPopupFixture.presentation(rows: rows).cards[1].paceLines == cards[1].paceLines)
    }

    @Test
    func `weekly workday preference uses the shared calculator without affecting session`() throws {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = .gmt
        let observed = try #require(ISO8601DateFormatter().date(from: "2026-06-12T12:00:00Z"))
        let reset = try #require(ISO8601DateFormatter().date(from: "2026-06-17T00:00:00Z"))
        let weekly = RateWindow(usedPercent: 60, windowMinutes: 10080, resetsAt: reset, resetDescription: nil)
        let session = RateWindow(
            usedPercent: 75,
            windowMinutes: 300,
            resetsAt: observed.addingTimeInterval(3 * 3600),
            resetDescription: nil)
        let quota = CodexNamedQuota(session: session, weekly: weekly, fetchedAt: observed)
        let scheduled = NamedQuotaPace.lines(
            quota: quota, visible: true, workDays: 5, now: observed, calendar: calendar)
        let automatic = NamedQuotaPace.lines(
            quota: quota, visible: true, workDays: nil, now: observed, calendar: calendar)
        let core = try #require(UsagePace.weekly(window: weekly, now: observed, workDays: 5, calendar: calendar))
        let eta = try #require(core.etaSeconds)
        let text = UsageFormatter.resetCountdownDescription(from: observed.addingTimeInterval(eta), now: observed)
        #expect(scheduled[1].text == "Weekly · Pace at last check: runs out \(text)")
        #expect(scheduled[1] != automatic[1])
        #expect(scheduled[0] == automatic[0])
    }

    private func lines(_ quota: CodexNamedQuota?) -> [NamedQuotaPace.Line] {
        NamedQuotaPace.lines(quota: quota, visible: true, workDays: nil, now: self.now)
    }

    private func quota(session: RateWindow? = nil, weekly: RateWindow?) -> CodexNamedQuota {
        CodexNamedQuota(session: session, weekly: weekly, fetchedAt: self.now)
    }

    private func window(used: Double, resetIn: TimeInterval, minutes: Int = 10080) -> RateWindow {
        RateWindow(
            usedPercent: used,
            windowMinutes: minutes,
            resetsAt: self.now.addingTimeInterval(resetIn),
            resetDescription: nil)
    }
}
