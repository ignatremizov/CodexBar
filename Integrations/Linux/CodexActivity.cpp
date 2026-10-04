#include "CodexActivity.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTimer>
#include <algorithm>

CodexActivity::CodexActivity(QString home, QString cachePath, QObject *parent)
    : QObject(parent), m_home(std::move(home)), m_cache(std::move(cachePath)) {}

CodexActivity::~CodexActivity() {
    m_pending.clear();
    for (auto *probe : m_jobs) {
        probe->disconnect(this);
        delete probe;
    }
}

QString CodexActivity::path(const QString &file) const {
    return QDir(m_home).absoluteFilePath(file);
}

QString CodexActivity::binding(const QString &file) const {
    const auto identity = UsageSnapshotStore::codexIdentity(path(file));
    if (identity.isEmpty()) return {};
    return UsageSnapshotStore::digest(QJsonDocument(QJsonArray{
        "codex-account-activity-v1", QDir(m_home).absolutePath(), identity, m_executable
    }).toJson(QJsonDocument::Compact));
}

void CodexActivity::configure(const QString &executable) {
    if (m_executable == executable) return;
    ++m_generation;
    m_executable = executable;
    m_pending.clear();
    const auto jobs = m_jobs.values();
    for (auto *probe : jobs) probe->cancel();
    emit changed();
}

QVariantMap CodexActivity::state(const QString &file) const {
    const auto key = binding(file);
    const auto rows = key.isEmpty() ? QVariantList{} : m_cache.rows(key, QDateTime::currentMSecsSinceEpoch(), 300000);
    auto row = rows.isEmpty() ? QVariantMap{} : rows.first().toMap();
    QJsonObject canonical;
    if (row.contains("activity")) {
        if (!CodexActivityProbe::normalize(QJsonObject::fromVariantMap(row.value("activity").toMap()), &canonical)) row.clear();
        else row["activity"] = canonical.toVariantMap();
    }
    row["provider"] = "codex";
    row["accountKey"] = key;
    row["eligible"] = !key.isEmpty();
    row["checking"] = m_jobs.contains(key) || std::any_of(m_pending.cbegin(), m_pending.cend(), [&](const Target &target) {
        return target.key == key;
    });
    if (key.isEmpty()) row["error"] = "Sign in to this named ChatGPT auth file to read account activity.";
    return row;
}

bool CodexActivity::request(const QString &file) {
    // Only direct named files are accepted. The original absolute path is passed
    // to the child; the private CODEX_HOME never contains a copy of credentials.
    if (file.isEmpty() || QFileInfo(file).fileName() != file || !file.startsWith("auth") || !file.endsWith(".json")) return false;
    const auto key = binding(file);
    if (key.isEmpty() || m_jobs.contains(key) || m_pending.size() >= 128 ||
        std::any_of(m_pending.cbegin(), m_pending.cend(), [&](const Target &target) { return target.key == key; })) return false;
    m_pending.append({file, key, UsageSnapshotStore::codexIdentity(path(file))});
    dispatch();
    emit changed();
    return true;
}

void CodexActivity::dispatch() {
    while (m_jobs.size() < 4 && !m_pending.isEmpty()) {
        const auto target = m_pending.takeFirst();
        if (binding(target.file) != target.key || UsageSnapshotStore::codexIdentity(path(target.file)) != target.identity) continue;
        auto *probe = new CodexActivityProbe(this);
        const int generation = m_generation;
        m_jobs.insert(target.key, probe);
        connect(probe, &CodexActivityProbe::completed, this,
            [this, probe, target, generation](const QJsonObject &activity, const QString &error) {
            m_jobs.remove(target.key);
            if (generation == m_generation && binding(target.file) == target.key &&
                UsageSnapshotStore::codexIdentity(path(target.file)) == target.identity) {
                const auto now = QDateTime::currentMSecsSinceEpoch();
                if (error.isEmpty()) {
                    m_cache.success(target.key, {QVariantMap{{"provider", "codex"}, {"activity", activity.toVariantMap()}}}, now, true);
                } else m_cache.failure(target.key, error, now);
            }
            probe->deleteLater();
            QTimer::singleShot(0, this, [this] { dispatch(); emit changed(); });
            emit changed();
        });
        probe->start(m_executable, path(target.file));
    }
}
