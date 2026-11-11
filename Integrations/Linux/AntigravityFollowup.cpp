#include "AntigravityWarmup.h"

namespace {
constexpr qint64 graceSeconds = 60;
constexpr qint64 catchupSeconds = 10 * 60;
}

QDateTime AntigravityWarmup::followupTarget(const Record &r) const {
    // Only a verified Morning operation sets morningReset. Never infer it from
    // shared quota readings or the last manual/weekly/follow-up ping.
    if (!r.morningEnabled || !r.followupEnabled || r.morningReset <= 0 ||
        r.morningReset <= r.followupClaimed) return {};
    return QDateTime::fromSecsSinceEpoch(r.morningReset + graceSeconds, Qt::UTC);
}

bool AntigravityWarmup::setFollowupEnabled(const QString &family, bool enabled) {
    if (busy() || m_blocked || !supportsMorning(family)) return false;
    refreshCredentials(true);
    auto &r = m_records[family];
    // A follow-up switch cannot enable morning/weekly sending or authorize
    // changed credentials. Reconfirm the main daily schedule for a new profile.
    if (enabled && (!r.morningEnabled || state(family)["paused"].toBool() || binding().isEmpty())) return false;
    r.followupEnabled = enabled;
    r.followupStatus = enabled ? "Follow-up on; waits for a confirmed morning reset" : "Follow-up off";
    const bool ok = save(); emit changed(); return ok;
}

bool AntigravityWarmup::checkFollowupDue(const QString &family) {
    if (!supportsMorning(family)) return false;
    auto &r = m_records[family];
    if (state(family)["paused"].toBool() && !canVerifyAccount(family)) return false;
    const auto target = followupTarget(r);
    if (!target.isValid() || m_now() < target.toSecsSinceEpoch()) return false;
    if (m_now() >= target.toSecsSinceEpoch() + catchupSeconds) {
        r.followupClaimed = r.morningReset;
        r.followupStatus = "Missed morning-reset follow-up; no late ping";
        save(); emit changed(); return false;
    }
    return start(Operation::Followup, family);
}

bool AntigravityWarmup::allowFollowupPing(const Quota &quota) {
    const auto &r = m_records[m_family];
    // The captured reset survives claiming the occurrence before preflight. Do
    // not recompute its time from today's preferences, TZ, or a new quota read.
    const auto at = m_followupReset + graceSeconds;
    if (!r.followupEnabled || !r.morningEnabled || m_followupReset <= 0 ||
        r.morningReset != m_followupReset || m_now() < at || m_now() >= at + catchupSeconds) {
        finish("Follow-up window ended or changed; no late ping", false); return false;
    }
    return allowFreshSessionPing(quota, "Follow-up");
}
