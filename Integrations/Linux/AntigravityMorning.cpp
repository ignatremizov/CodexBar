#include "AntigravityWarmup.h"

#include <QRegularExpression>

namespace {
constexpr qint64 catchupSeconds = 10 * 60;
constexpr qint64 sessionSeconds = 5 * 3600;
}

bool AntigravityWarmup::isMorningWindow(const QString &key) {
    return key == "antigravity-quota-summary-gemini-5h" || key == "antigravity-quota-summary-3p-5h";
}

QDateTime AntigravityWarmup::morningTarget(const Record &record, const QDate &date) const {
    const auto time = QTime::fromString(record.morningTime, "HH:mm");
    const QDateTime target(date, time, m_zone());
    // A user-selected time in a DST gap must not silently move the send.
    return target.isValid() && target.date() == date && target.time() == time ? target : QDateTime{};
}

QDateTime AntigravityWarmup::nextMorning(const Record &record) const {
    if (!record.morningEnabled) return {};
    auto date = QDateTime::fromSecsSinceEpoch(m_now(), m_zone()).date();
    const auto handled = QDate::fromString(record.morningHandledDate, Qt::ISODate);
    if (handled.isValid() && handled >= date) date = handled.addDays(1);
    // Use local calendar days, not 86400 seconds, across timezone/DST changes.
    for (int day = 0; day < 3; ++day, date = date.addDays(1)) {
        const auto target = morningTarget(record, date);
        if (target.isValid() && m_now() < target.toSecsSinceEpoch() + catchupSeconds) return target;
    }
    return {};
}

bool AntigravityWarmup::setMorningEnabled(const QString &family, bool enabled, const QString &time) {
    if (busy() || m_blocked || !supportsMorning(family)) return false;
    refreshCredentials(true);
    const auto current = binding();
    if (enabled && current.isEmpty()) return false;
    const auto selectedTime = time.isEmpty() ? m_records.value(family).morningTime : time;
    if (!QRegularExpression("^(?:[01][0-9]|2[0-3]):[0-5][0-9]$").match(selectedTime).hasMatch()) return false;
    auto &r = m_records[family];
    if (enabled && (r.binding != current || r.model != m_models.value(family))) r = Record{};
    if (enabled) { r.binding = current; r.model = m_models.value(family); r.paused = false; }
    r.morningEnabled = enabled; r.morningTime = selectedTime;
    if (!enabled) {
        r.followupEnabled = false;
        r.followupStatus = "Follow-up off; daily warm-up disabled";
    }
    // Changing the time or toggling off/on cannot rearm a handled calendar day.
    r.morningStatus = enabled ? "Daily " + selectedTime + " local · targets reset about five hours later" : "Daily ping off";
    const bool ok = save(); emit changed(); return ok;
}

bool AntigravityWarmup::checkMorningDue(const QString &family) {
    if (!supportsMorning(family)) return false;
    auto &r = m_records[family];
    if (!r.morningEnabled || (state(family)["paused"].toBool() && !canVerifyAccount(family))) return false;
    const auto localNow = QDateTime::fromSecsSinceEpoch(m_now(), m_zone());
    const auto date = localNow.date().toString(Qt::ISODate);
    if (!r.morningHandledDate.isEmpty() && date <= r.morningHandledDate) return false;
    const auto target = morningTarget(r, localNow.date());
    if (!target.isValid() || m_now() < target.toSecsSinceEpoch()) return false;
    if (m_now() >= target.toSecsSinceEpoch() + catchupSeconds) {
        r.morningHandledDate = date;
        r.morningStatus = "Missed " + r.morningTime + " window; no late ping";
        save(); emit changed(); return false;
    }
    return start(Operation::Morning, family);
}

bool AntigravityWarmup::allowMorningPing(const Quota &quota) {
    const auto &r = m_records[m_family];
    const auto date = QDate::fromString(r.morningHandledDate, Qt::ISODate);
    const auto target = morningTarget(r, date);
    // Slow auth/eligibility/quota checks cannot turn a morning schedule into a
    // late send or leak it across a timezone/date change.
    if (!r.morningEnabled || !target.isValid() || m_now() < target.toSecsSinceEpoch() ||
        m_now() >= target.toSecsSinceEpoch() + catchupSeconds) {
        finish("Morning window ended; no late ping", false); return false;
    }
    return allowFreshSessionPing(quota, "Morning");
}

bool AntigravityWarmup::allowFreshSessionPing(const Quota &quota, const QString &label) {
    const auto &r = m_records[m_family];
    const bool priorPingActive = r.attempted > 0 && r.sessionReset > m_now();
    // A full meter can be rounded. An earlier concrete reset also indicates an
    // existing session; only a fresh full five-hour window is eligible.
    if (priorPingActive || quota.session.remaining != 1 ||
        (!quota.session.unstarted && quota.session.reset < m_now() + sessionSeconds - 120)) {
        finish(label + " ping skipped; five-hour window already active or not fresh", false); return false;
    }
    if (quota.session.reset > m_now() + sessionSeconds + 120) {
        finish(label + " ping skipped; five-hour reset time uncertain", false); return false;
    }
    return true;
}
