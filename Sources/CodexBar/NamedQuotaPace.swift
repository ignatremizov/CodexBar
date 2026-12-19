import CodexBarCore
import Foundation

/// Named-file accounts have no owned historical curve. Use the shared elapsed-window
/// calculation and the same duration formatter as UsagePaceText, at the observation time.
enum NamedQuotaPace {
    struct Line: Identifiable, Equatable {
        let id: String
        let text: String
        let help: String
    }

    static func lines(
        quota: CodexNamedQuota?,
        visible: Bool,
        workDays: Int?,
        now: Date,
        calendar: Calendar = .current) -> [Line]
    {
        guard visible, let quota,
              now.timeIntervalSinceReferenceDate.isFinite,
              quota.fetchedAt.timeIntervalSinceReferenceDate.isFinite,
              quota.fetchedAt <= now
        else { return [] }
        let windows: [(id: String, title: String, window: RateWindow)] = [
            quota.session.map { (id: "session", title: "Session", window: $0) },
            quota.weekly.map { (id: "weekly", title: "Weekly", window: $0) },
        ].compactMap(\.self).filter { !$0.window.isSyntheticPlaceholder }
        return windows.compactMap { lane in
            guard let reset = lane.window.resetsAt, reset > now,
                  let summary = self.summary(
                      window: lane.window,
                      observedAt: quota.fetchedAt,
                      workDays: lane.id == "weekly" ? workDays : nil,
                      calendar: calendar)
            else { return nil }
            let prefix = windows.count > 1 ? "\(lane.title) · " : ""
            return Line(
                id: lane.id,
                text: "\(prefix)Pace at last check: \(summary)",
                help: "\(lane.title) forecast from this account's last successful quota reading. " +
                    "Not a live countdown or a shared spending/history estimate. Check again to update.")
        }
    }

    static func antigravityLine(
        entry: NamedRateWindow,
        observedAt: Date,
        visible: Bool,
        now: Date) -> Line?
    {
        let window = entry.window
        guard visible,
              now.timeIntervalSinceReferenceDate.isFinite,
              observedAt.timeIntervalSinceReferenceDate.isFinite,
              observedAt <= now,
              !window.isSyntheticPlaceholder,
              window.usedPercent.isFinite, window.usedPercent > 0, window.usedPercent < 100,
              let minutes = window.windowMinutes, minutes > 0,
              let reset = window.resetsAt, reset.timeIntervalSinceReferenceDate.isFinite,
              reset > now
        else { return nil }
        let duration = TimeInterval(minutes) * 60
        let remainingTime = reset.timeIntervalSince(observedAt)
        let elapsed = duration - remainingTime
        guard duration.isFinite, duration < TimeInterval(Int.max),
              remainingTime > 0, elapsed >= max(60, duration * 0.01), elapsed <= duration
        else { return nil }
        let projected = window.usedPercent * duration / elapsed
        let text: String
        if projected > 100 {
            let eta = (100 - window.usedPercent) * elapsed / window.usedPercent
            guard eta.isFinite, eta >= 0, eta < duration else { return nil }
            let countdown = UsageFormatter.resetCountdownDescription(
                from: observedAt.addingTimeInterval(eta), now: observedAt)
            text = "At this pace: runs out \(countdown)"
        } else {
            let leftAtReset = Int(max(0, 100 - projected).rounded())
            text = "At this pace: ~\(leftAtReset)% left at reset"
        }
        return Line(
            id: entry.id,
            text: text,
            help: "\(entry.title) elapsed-window forecast from the latest Antigravity quota check.")
    }

    private static func summary(
        window: RateWindow,
        observedAt: Date,
        workDays: Int?,
        calendar: Calendar) -> String?
    {
        // The meter already communicates empty/full. Only add a line when
        // there is an actual forward-looking pace estimate.
        guard window.usedPercent.isFinite, window.usedPercent > 0, window.usedPercent < 100,
              let minutes = window.windowMinutes, minutes > 0,
              let reset = window.resetsAt, reset.timeIntervalSinceReferenceDate.isFinite
        else { return nil }
        let duration = TimeInterval(minutes) * 60
        let remainingTime = reset.timeIntervalSince(observedAt)
        guard duration.isFinite, duration < TimeInterval(Int.max),
              remainingTime > 0, remainingTime <= duration
        else { return nil }
        // Match the Linux fallback's coarse-percentage early-window guard.
        guard duration - remainingTime >= max(60, duration * 0.01),
              let pace = UsagePace.weekly(
                  window: window, now: observedAt, workDays: workDays, calendar: calendar)
        else { return nil }
        if pace.willLastToReset { return "lasts until reset" }
        guard let eta = pace.etaSeconds, eta.isFinite, eta >= 0, eta < duration else { return nil }
        let countdown = UsageFormatter.resetCountdownDescription(
            from: observedAt.addingTimeInterval(eta), now: observedAt)
        return "runs out \(countdown)"
    }
}
