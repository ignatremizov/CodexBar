#include "AntigravityWarmup.h"
#include "UsageSnapshotStore.h"
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>

bool AntigravityWarmup::canVerifyAccount(const QString &family) const {
    const auto r = m_records.value(family);
    const auto current = binding();
    if (m_blocked || r.paused || r.accountKey.isEmpty() || current.isEmpty() ||
        r.model != m_models.value(family)) return false;
    // A proven different account requires consent; transient lookup failures do not.
    return m_verifiedBinding != current || m_verifiedAccount == r.accountKey;
}

bool AntigravityWarmup::acceptsAccount(const QString &family) const {
    const auto r = m_records.value(family);
    return m_verifiedBinding == m_binding && !r.accountKey.isEmpty() &&
        r.accountKey == m_verifiedAccount && r.binding == m_binding && r.model == m_models.value(family);
}

void AntigravityWarmup::verifyAccount() {
    m_phase = Phase::Identity;
    m_deadline.start(15000);
    // Cache only for the same refresh credential and execution context. A new
    // credential must prove the same immutable Google subject, not the same email.
    if (m_verifiedBinding == m_binding && !m_verifiedAccount.isEmpty()) {
        accountVerified({}, {}); return;
    }
    const auto expected = m_binding;
    const auto sequence = ++m_identitySequence;
    QPointer<AntigravityWarmup> self(this);
    m_accountLookup(m_profileAccessToken, [self, expected, sequence](const QString &subject, const QString &error) {
        if (!self || self->m_phase != Phase::Identity || self->m_binding != expected || self->m_identitySequence != sequence) return;
        self->accountVerified(subject, error);
    });
    emit changed();
}

void AntigravityWarmup::accountVerified(const QString &subject, const QString &error) {
    m_deadline.stop();
    if (!sameBinding()) { finish("agy sign-in changed during account verification; no ping sent", false); return; }
    if (!error.isEmpty() || (subject.isEmpty() && m_verifiedBinding != m_binding)) {
        // Do not persist injected/raw provider error strings.
        finish("Cannot verify agy account with Google; no ping sent. Read-only retry later", false); return;
    }
    if (!subject.isEmpty()) {
        if (!QRegularExpression("^[!-~]{1,255}$").match(subject).hasMatch()) {
            finish("Invalid agy account identity; no ping sent", false); return;
        }
        const QJsonArray identity{"agy-google-account-v2", m_home, QFileInfo(m_cli).absoluteFilePath(),
            credentials()["auth_method"], subject};
        m_verifiedAccount = UsageSnapshotStore::digest(QJsonDocument(identity).toJson(QJsonDocument::Compact));
        m_verifiedBinding = m_binding;
    }
    for (auto it = m_records.begin(); it != m_records.end(); ++it) {
        auto &r = it.value();
        const bool sameAccount = r.accountKey.isEmpty() ? r.binding == m_binding : r.accountKey == m_verifiedAccount;
        if (!sameAccount || r.model != m_models.value(it.key())) continue;
        // Preserve schedules, pauses, occurrence claims, and confirmed history.
        // Legacy entries migrate only while their original credential matches.
        r.binding = m_binding; r.accountKey = m_verifiedAccount;
    }
    if (!save()) { finish("Cannot persist verified agy account; no ping sent", true); return; }
    if (!m_family.isEmpty() && !acceptsAccount(m_family)) {
        finish("agy account changed; re-enable to confirm the new account", false); return;
    }
    bool allowed = !m_family.isEmpty();
    for (const auto &family : families())
        allowed |= acceptsAccount(family) && !m_records[family].paused &&
            (m_records[family].enabled || m_records[family].morningEnabled);
    if (!allowed) { finish({}, false); return; }
    run(Phase::Quota, quotaArguments(m_models.value(m_family)), true);
}
