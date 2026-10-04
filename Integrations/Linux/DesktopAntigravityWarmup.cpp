#include "DesktopController.h"

QVariantList DesktopController::antigravityWarmupPools() const {
    QVariantList pools;
    for (const auto &family : AntigravityWarmup::families()) {
        auto state = antigravityWarmupState(family);
        state["label"] = family == "gemini" ? "Gemini" : "Claude/GPT";
        pools.append(state);
    }
    return pools;
}

QVariantMap DesktopController::antigravityWarmupState(const QString &family) const {
    return m_agyWarmup->state(family);
}

bool DesktopController::pingAntigravity(const QString &family) {
    return !m_configBlocked && !busy() && m_agyWarmup->ping(family);
}

bool DesktopController::setAntigravityAutoPing(const QString &family, bool enabled) {
    if (m_configBlocked || busy() || !m_agyWarmup->setEnabled(family, enabled)) return false;
    if (enabled) m_agyWarmup->monitor(); // Read-only; establishes this agy profile's baseline.
    return true;
}

bool DesktopController::setAntigravityMorningPing(const QString &family, bool enabled, const QString &time) {
    // Arming a daily schedule never launches a model or an immediate quota
    // request. Its own contained preflight runs at the chosen local time.
    return !m_configBlocked && !busy() && m_agyWarmup->setMorningEnabled(family, enabled, time);
}

bool DesktopController::setAntigravityFollowupPing(const QString &family, bool enabled) {
    return !m_configBlocked && !busy() && m_agyWarmup->setFollowupEnabled(family, enabled);
}

void DesktopController::monitorAntigravityAutoPing() {
    if (m_configBlocked) return;
    if (warmupBusy() || checkingProvider("antigravity")) {
        QTimer::singleShot(60000, this, &DesktopController::monitorAntigravityAutoPing);
        return;
    }
    m_agyWarmup->monitor();
}
