#include "AntigravityWarmup.h"

// Presentation only: quota checks, attempted sends, verified sends, and conditional
// future schedules are deliberately different. Never infer a ping from a full meter.
void AntigravityWarmup::addPresentation(QVariantMap &state, const Record &r) const {
    const auto stamp = [this](qint64 at) {
        return QDateTime::fromSecsSinceEpoch(at, m_zone()).toString("ddd d MMM HH:mm");
    };
    const auto fromState = [&](const QString &key) {
        return QDateTime::fromString(state.value(key).toString(), Qt::ISODate);
    };
    const bool paused = state.value("paused").toBool();
    const auto morning = fromState("morningNextAt");
    const auto followup = fromState("followupNextAt");
    QString weekly = "Weekly auto: off";
    if (r.enabled) {
        if (paused) weekly = "Weekly auto: paused";
        else if (r.pending) weekly = "Weekly auto: on · reset detected; quota check due";
        else if (!r.reset) weekly = "Weekly auto: on · waiting for first use; ▶ starts timer";
        else if (r.reset + 60 <= m_now()) weekly = "Weekly auto: on · due; waiting for eligible quota";
        else weekly = "Weekly auto: on · next reset check " + stamp(r.reset + 60) + " local";
    }
    QString daily = "Morning ping: off";
    if (r.morningEnabled) daily = paused ? "Morning ping: paused" : morning.isValid() ?
        "Next morning ping: " + stamp(morning.toSecsSinceEpoch()) + " local" :
        "Morning ping: on · waiting for a valid local time";
    QString after = "After-reset ping: off";
    if (r.followupEnabled) {
        if (paused) after = "After-reset ping: paused";
        else if (followup.isValid()) after = "After-reset ping: " + stamp(followup.toSecsSinceEpoch()) + " local · quota check first";
        else if (morning.isValid()) after = "After-reset ping: ~" + stamp(morning.toSecsSinceEpoch() + 5 * 3600 + 60) +
            " local · after morning succeeds";
        else after = "After-reset ping: on · waiting for a verified morning ping";
    }
    if (r.poolMissing) weekly = "Weekly auto: inactive · separate Argon quota not reported";
    state["weeklySummary"] = weekly;
    state["morningSummary"] = daily;
    state["followupSummary"] = after;

    QString last;
    if (r.lastSuccess > 0) {
        const auto kind = r.lastSuccessKind == "followup" ? QString("after-reset") : r.lastSuccessKind;
        last = "Last confirmed ping: " + stamp(r.lastSuccess) + " · " + kind;
    } else if (r.morningStatus.startsWith("Morning ping completed") && r.morningReset > 0) {
        // Older files have no explicit success timestamp. Retain their confirmed
        // morning result without relabeling an attempt/monitor as a successful send.
        last = "Last confirmed morning: " + QDate::fromString(r.morningHandledDate, Qt::ISODate).toString("ddd d MMM") +
            " · reset " + QDateTime::fromSecsSinceEpoch(r.morningReset, m_zone()).toString("HH:mm");
    }
    state["lastPingText"] = last;
    state["lastSuccessAt"] = double(r.lastSuccess * 1000);
    const auto status = state.value("status").toString();
    const bool routine = status.isEmpty() || status.startsWith("Waiting for weekly reset") ||
        status.startsWith("Auto-ping on") || status == "Auto-ping off" || status.startsWith("Weekly quota unused") ||
        status.startsWith("Fresh weekly quota") || status.startsWith("Ping completed; next reported");
    state["weeklyDetail"] = routine && !paused ? QString() : status;
    QString morningDetail;
    if (paused) morningDetail = status;
    else if (!r.morningStatus.isEmpty() && !r.morningStatus.startsWith("Daily ") &&
             !r.morningStatus.startsWith("Morning ping completed"))
        morningDetail = "Morning " + r.morningHandledDate + ": " + r.morningStatus;
    state["morningDetail"] = morningDetail;
    const bool followupRoutine = r.followupStatus.isEmpty() || r.followupStatus.startsWith("Follow-up on") ||
        r.followupStatus.startsWith("Follow-up off") || r.followupStatus.startsWith("Waiting for") ||
        r.followupStatus.startsWith("Follow-up ping completed");
    state["followupDetail"] = r.followupStatus.startsWith("Missed morning-reset") && r.morningReset > 0 ?
        "Follow-up window " + stamp(r.morningReset + 60) + " passed; no late ping" :
        followupRoutine ? QString() : r.followupStatus;
}
