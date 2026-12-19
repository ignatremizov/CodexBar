import Foundation
import Testing
@testable import CodexBarCore

struct NativeWarmupPolicyTests {
    private let now = Date(timeIntervalSince1970: 2_000_000_000)

    @Test
    func `supplemental weekly lanes do not replace the account weekly reset`() {
        let binding = NativeWarmupFixture.binding()
        let base = NativeWarmupFixture.quota(binding, now: self.now)
        let supplemental = RateWindow(
            usedPercent: 20,
            windowMinutes: 10080,
            resetsAt: self.now.addingTimeInterval(4000),
            resetDescription: nil)
        let quota = NativeWarmupQuota(binding: binding, usage: UsageSnapshot(
            primary: base.usage.primary,
            secondary: base.usage.secondary,
            extraRateWindows: [.init(id: "fixture-extra", title: "Fixture model weekly", window: supplemental)],
            updatedAt: self.now))
        #expect(quota.weekly == base.weekly)
        #expect(quota.isFresh(at: self.now))
    }

    @Test
    func `new records and preferences never schedule sends`() throws {
        var record = NativeWarmupRecord()
        let binding = NativeWarmupFixture.binding()
        #expect(!record.preferences.weeklyEnabled)
        #expect(!record.preferences.dailyEnabled)
        #expect(!record.preferences.followupEnabled)
        NativeWarmupPolicy.observe(&record, quota: NativeWarmupFixture.quota(binding, now: self.now), now: self.now)
        #expect(NativeWarmupPolicy.due(
            record: record,
            current: binding,
            now: self.now,
            calendar: NativeWarmupFixture.calendar()) == nil)
        #expect(throws: NativeWarmupError.self) {
            try NativeWarmupPolicy.claim(
                &record,
                current: binding,
                now: self.now,
                calendar: NativeWarmupFixture.calendar())
            { _ in
                Issue.record("Unconsented record must not reach persistence")
            }
        }
    }

    @Test
    func `weekly scheduling waits for the observed reset plus sixty seconds`() throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding, weekly: true)
        record.observedWeeklyReset = self.now
        #expect(NativeWarmupPolicy.due(
            record: record,
            current: binding,
            now: self.now.addingTimeInterval(59),
            calendar: NativeWarmupFixture.calendar()) == nil)
        #expect(NativeWarmupPolicy.due(
            record: record,
            current: binding,
            now: self.now.addingTimeInterval(60),
            calendar: NativeWarmupFixture.calendar())?.kind == .weekly)
    }

    @Test
    func `a sliding unused weekly observation cannot postpone an already due reset`() throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding, weekly: true)
        let expired = self.now.addingTimeInterval(-120)
        record.observedWeeklyReset = expired
        NativeWarmupPolicy.observe(&record, quota: NativeWarmupFixture.quota(binding, now: self.now), now: self.now)
        #expect(record.observedWeeklyReset == expired)
    }

    @Test
    func `unused antigravity quota does not invent a weekly schedule`() throws {
        let binding = NativeWarmupFixture.binding(provider: .antigravity)
        var record = try NativeWarmupFixture.record(binding, weekly: true)
        NativeWarmupPolicy.observe(&record, quota: NativeWarmupFixture.quota(binding, now: self.now), now: self.now)
        #expect(record.observedWeeklyReset == nil)
        NativeWarmupPolicy.observe(
            &record,
            quota: NativeWarmupFixture.quota(binding, now: self.now, weeklyUsed: 20),
            now: self.now)
        #expect(record.observedWeeklyReset == self.now.addingTimeInterval(NativeWarmupPolicy.week))
    }

    @Test(arguments: ["identity", "model", "executable", "fingerprint"])
    func `consent pauses when the identity model or executable changes`(changed: String) throws {
        let original = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(original, weekly: true)
        let current = NativeWarmupBinding(
            provider: .codex,
            pool: .codex,
            identity: changed == "identity" ? "other-fixture" : original.identity,
            model: changed == "model" ? "fixture-other-model" : original.model,
            executablePath: changed == "executable" ? "/fixture/other" : original.executablePath,
            executableFingerprint: changed == "fingerprint" ? "other-digest" : original.executableFingerprint)
        #expect(!NativeWarmupPolicy.validateBinding(&record, current: current))
        #expect(record.paused)
        #expect(record.status == .bindingChanged)
    }

    @Test
    func `durable claim contains occurrence before a permit can be issued`() throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding, weekly: true)
        record.observedWeeklyReset = self.now.addingTimeInterval(-120)
        var saved: Data?
        let permit = try NativeWarmupPolicy.claim(
            &record,
            current: binding,
            now: self.now,
            calendar: NativeWarmupFixture.calendar())
        {
            #expect($0.status == .claimed)
            #expect($0.inFlight?.kind == .weekly)
            #expect($0.claimedWeeklyReset == $0.observedWeeklyReset)
            saved = try JSONEncoder().encode($0)
        }
        var restored = try JSONDecoder().decode(NativeWarmupRecord.self, from: #require(saved))
        NativeWarmupPolicy.recover(&restored)
        #expect(restored.paused)
        #expect(restored.status == .interrupted)
        #expect(permit.consume())
        #expect(!permit.consume())
        // Explicit reconfirmation after inspecting a crash still cannot replay the claimed reset.
        try NativeWarmupPolicy.consent(&restored, binding: binding, preferences: record.preferences)
        #expect(NativeWarmupPolicy.due(
            record: restored,
            current: binding,
            now: self.now.addingTimeInterval(3600),
            calendar: NativeWarmupFixture.calendar()) == nil)
    }

    @Test
    func `failed persistence never issues a permit and pauses the record`() throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding)
        #expect(throws: NativeWarmupError.self) {
            try NativeWarmupPolicy.claim(
                &record,
                current: binding,
                now: self.now,
                calendar: NativeWarmupFixture.calendar(),
                manual: true) { _ in throw NativeWarmupError.persistenceFailed }
        }
        #expect(record.paused)
        #expect(record.status == .persistenceFailed)
        #expect(record.inFlight != nil)
    }

    @Test
    func `manual claims enforce sixty second cooldown and claim an expired weekly deadline`() throws {
        let binding = NativeWarmupFixture.binding()
        var record = try NativeWarmupFixture.record(binding, weekly: true)
        record.observedWeeklyReset = self.now.addingTimeInterval(-120)
        let permit = try NativeWarmupPolicy.claim(
            &record,
            current: binding,
            now: self.now,
            calendar: NativeWarmupFixture.calendar(),
            manual: true) { _ in }
        NativeWarmupPolicy.finish(&record, permit: permit, outcome: NativeWarmupOutcome(.skippedActive))
        #expect(throws: NativeWarmupError.self) {
            try NativeWarmupPolicy.claim(
                &record,
                current: binding,
                now: self.now.addingTimeInterval(59),
                calendar: NativeWarmupFixture.calendar(),
                manual: true) { _ in }
        }
        _ = try NativeWarmupPolicy.claim(
            &record,
            current: binding,
            now: self.now.addingTimeInterval(60),
            calendar: NativeWarmupFixture.calendar(),
            manual: true) { _ in }
        #expect(record.claimedWeeklyReset == self.now.addingTimeInterval(-120))
    }

    @Test
    func `daily schedule has bounded catchup and one claim per local day across toggles`() throws {
        let binding = NativeWarmupFixture.binding(provider: .antigravity)
        var record = try NativeWarmupFixture.record(binding, daily: true)
        let calendar = NativeWarmupFixture.calendar()
        let target = try #require(NativeWarmupPolicy.dailyTarget(time: "06:30", day: self.now, calendar: calendar))
        #expect(NativeWarmupPolicy.due(
            record: record,
            current: binding,
            now: target.addingTimeInterval(-1),
            calendar: calendar) == nil)
        #expect(NativeWarmupPolicy.due(
            record: record,
            current: binding,
            now: target.addingTimeInterval(599),
            calendar: calendar)?.kind == .daily)
        #expect(NativeWarmupPolicy.due(
            record: record,
            current: binding,
            now: target.addingTimeInterval(600),
            calendar: calendar) == nil)
        let permit = try NativeWarmupPolicy.claim(
            &record,
            current: binding,
            now: target,
            calendar: calendar) { _ in }
        NativeWarmupPolicy.finish(&record, permit: permit, outcome: NativeWarmupOutcome(.skippedActive))
        let enabled = record.preferences
        try NativeWarmupPolicy.consent(&record, binding: binding, preferences: NativeWarmupPreferences())
        try NativeWarmupPolicy.consent(&record, binding: binding, preferences: enabled)
        record.preferences.dailyTime = "07:30"
        #expect(NativeWarmupPolicy.due(
            record: record,
            current: binding,
            now: target.addingTimeInterval(3600),
            calendar: calendar) == nil)
    }

    @Test
    func `DST gaps are skipped and a repeated local time chooses only the first instant`() throws {
        let calendar = NativeWarmupFixture.calendar("America/New_York")
        let gap = try #require(NativeWarmupAntigravityQuotaParser.date("2026-03-08T12:00:00Z"))
        #expect(NativeWarmupPolicy.dailyTarget(time: "02:30", day: gap, calendar: calendar) == nil)
        let fold = try #require(NativeWarmupAntigravityQuotaParser.date("2026-11-01T12:00:00Z"))
        #expect(NativeWarmupPolicy.dailyTarget(time: "01:30", day: fold, calendar: calendar)
            == NativeWarmupAntigravityQuotaParser.date("2026-11-01T05:30:00Z"))
        #expect(NativeWarmupPolicy.dailyTarget(time: "24:01", day: gap, calendar: calendar) == nil)
    }

    @Test
    func `only a verified daily send arms one opt in followup and never a followup chain`() throws {
        let binding = NativeWarmupFixture.binding(provider: .antigravity)
        var record = try NativeWarmupFixture.record(binding, daily: true)
        record.preferences.followupEnabled = true
        let calendar = NativeWarmupFixture.calendar()
        let target = try #require(NativeWarmupPolicy.dailyTarget(time: "06:30", day: self.now, calendar: calendar))
        let morning = try NativeWarmupPolicy.claim(
            &record,
            current: binding,
            now: target,
            calendar: calendar) { _ in }
        let morningQuota = NativeWarmupFixture.quota(binding, now: target)
        NativeWarmupPolicy.finish(
            &record,
            permit: morning,
            outcome: NativeWarmupOutcome(.verified, quota: morningQuota))
        let reset = try #require(record.verifiedMorningReset)
        let followup = try NativeWarmupPolicy.claim(
            &record,
            current: binding,
            now: reset.addingTimeInterval(60),
            calendar: calendar) { _ in }
        #expect(followup.occurrence.kind == .followup)
        NativeWarmupPolicy.finish(
            &record,
            permit: followup,
            outcome: NativeWarmupOutcome(
                .verified,
                quota: NativeWarmupFixture.quota(binding, now: reset.addingTimeInterval(60))))
        #expect(record.verifiedMorningReset == reset)
        #expect(record.claimedFollowupReset == reset)
        #expect(NativeWarmupPolicy.due(
            record: record,
            current: binding,
            now: reset.addingTimeInterval(18060),
            calendar: calendar) == nil)
    }

    @Test
    func `ordinary quota observations and manual sends cannot arm morning followup`() throws {
        let binding = NativeWarmupFixture.binding(provider: .antigravity)
        var record = try NativeWarmupFixture.record(binding, daily: true)
        record.preferences.followupEnabled = true
        let quota = NativeWarmupFixture.quota(binding, now: self.now)
        NativeWarmupPolicy.observe(&record, quota: quota, now: self.now)
        let permit = try NativeWarmupPolicy.claim(
            &record,
            current: binding,
            now: self.now,
            calendar: NativeWarmupFixture.calendar(),
            manual: true) { _ in }
        NativeWarmupPolicy.finish(&record, permit: permit, outcome: NativeWarmupOutcome(.verified, quota: quota))
        #expect(record.verifiedMorningReset == nil)
        #expect(record.lastSuccessAt == self.now)
        #expect(record.lastSuccessKind == .manual)
    }

    @Test
    func `argon pool is weekly only suspends when merged and never accepts shared Gemini models`() throws {
        let validArgon = NativeWarmupBinding(
            provider: .antigravity,
            pool: .geminiArgon,
            identity: "fixture-identity",
            model: "gemini-4-argon-low",
            executablePath: "/fixture/native-cli",
            executableFingerprint: "fixture-executable-digest")
        #expect(validArgon.isValid)
        let badShared = NativeWarmupBinding(
            provider: .antigravity,
            pool: .gemini,
            identity: "fixture-identity",
            model: "gemini-4-argon-low",
            executablePath: "/fixture/native-cli",
            executableFingerprint: "fixture-executable-digest")
        #expect(!badShared.isValid)
        var record = NativeWarmupRecord()
        var prefs = NativeWarmupPreferences()
        prefs.weeklyEnabled = true
        prefs.dailyEnabled = true
        prefs.followupEnabled = true
        try NativeWarmupPolicy.consent(&record, binding: validArgon, preferences: prefs)
        #expect(record.preferences.weeklyEnabled)
        #expect(!record.preferences.dailyEnabled)
        #expect(!record.preferences.followupEnabled)
        let argonReset = self.now.addingTimeInterval(3600)
        let presentQuota = NativeWarmupQuota(
            binding: validArgon,
            usage: UsageSnapshot(
                primary: nil,
                secondary: RateWindow(
                    usedPercent: 10,
                    windowMinutes: 10080,
                    resetsAt: argonReset,
                    resetDescription: nil),
                updatedAt: self.now),
            separateArgonPresent: true)
        NativeWarmupPolicy.observe(&record, quota: presentQuota, now: self.now)
        #expect(!record.poolMissing)
        #expect(record.observedWeeklyReset == argonReset)
        let mergedQuota = NativeWarmupQuota(
            binding: validArgon,
            usage: UsageSnapshot(primary: nil, secondary: nil, updatedAt: self.now),
            separateArgonPresent: false)
        NativeWarmupPolicy.observe(&record, quota: mergedQuota, now: self.now)
        #expect(record.poolMissing)
        #expect(NativeWarmupPolicy.due(
            record: record,
            current: validArgon,
            now: argonReset.addingTimeInterval(120),
            calendar: NativeWarmupFixture.calendar()) == nil)
    }

    @Test
    func `antigravity warmup parser accepts omitted unused reset and disabled 5h on exhausted weekly`() throws {
        let binding = NativeWarmupBinding(
            provider: .antigravity,
            pool: .thirdParty,
            identity: "fixture-identity",
            model: "claude-sonnet-5-5-low",
            executablePath: "/fixture/native-cli",
            executableFingerprint: "fixture-executable-digest")
        let futureReset = ISO8601DateFormatter().string(from: self.now.addingTimeInterval(86400))
        let unusedJSON = """
        {"status":"SUCCESS","num_turns":0,"command":{"name":"usage","data":{"groups":[
          {"buckets":[
            {"id":"3p-weekly","remaining_fraction":1.0,"reset_time":"\(futureReset)"},
            {"id":"3p-5h","remaining_fraction":1.0}
          ]}
        ]}}}
        """
        let unusedQuota = try NativeWarmupAntigravityQuotaParser.parse(
            Data(unusedJSON.utf8), binding: binding, now: self.now)
        #expect(unusedQuota.sessionUnstarted)
        #expect(unusedQuota.session?.resetsAt == nil)
        let exhaustedJSON = """
        {"status":"SUCCESS","num_turns":0,"command":{"name":"usage","data":{"groups":[
          {"buckets":[
            {"id":"3p-weekly","remaining_fraction":0.0,"reset_time":"\(futureReset)"},
            {"id":"3p-5h","remaining_fraction":1.0,"disabled":true}
          ]}
        ]}}}
        """
        let exhaustedQuota = try NativeWarmupAntigravityQuotaParser.parse(
            Data(exhaustedJSON.utf8), binding: binding, now: self.now)
        #expect(exhaustedQuota.sessionDisabled)
        #expect(exhaustedQuota.weekly?.usedPercent == 100)
        var record = try NativeWarmupFixture.record(binding, weekly: true)
        let permit = try NativeWarmupPolicy.claim(
            &record, current: binding, now: self.now, calendar: NativeWarmupFixture.calendar(), manual: true) { _ in }
        #expect(exhaustedQuota.preflight(permit: permit, now: self.now) == .skippedExhausted)
    }
}

enum NativeWarmupFixture {
    static func binding(provider: NativeWarmupProvider = .codex) -> NativeWarmupBinding {
        NativeWarmupBinding(
            provider: provider,
            pool: provider == .codex ? .codex : .gemini,
            identity: "fixture-identity",
            model: provider == .codex ? "fixture-model" : "gemini-fixture",
            executablePath: "/fixture/native-cli",
            executableFingerprint: "fixture-executable-digest")
    }

    static func calendar(_ zone: String = "UTC") -> Calendar {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(identifier: zone) ?? TimeZone(secondsFromGMT: 0)!
        return calendar
    }

    static func record(
        _ binding: NativeWarmupBinding,
        weekly: Bool = false,
        daily: Bool = false) throws -> NativeWarmupRecord
    {
        var record = NativeWarmupRecord()
        var preferences = NativeWarmupPreferences()
        preferences.weeklyEnabled = weekly
        preferences.dailyEnabled = daily
        try NativeWarmupPolicy.consent(&record, binding: binding, preferences: preferences)
        return record
    }

    static func quota(
        _ binding: NativeWarmupBinding,
        now: Date,
        weeklyUsed: Double = 0,
        sessionUsed: Double = 0) -> NativeWarmupQuota
    {
        NativeWarmupQuota(binding: binding, usage: UsageSnapshot(
            primary: RateWindow(
                usedPercent: sessionUsed,
                windowMinutes: 300,
                resetsAt: now.addingTimeInterval(NativeWarmupPolicy.session),
                resetDescription: nil),
            secondary: RateWindow(
                usedPercent: weeklyUsed,
                windowMinutes: 10080,
                resetsAt: now.addingTimeInterval(NativeWarmupPolicy.week),
                resetDescription: nil),
            updatedAt: now))
    }
}
