#include "UsageSnapshotStore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <algorithm>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
constexpr qint64 retention = 30LL * 86400000;
QVariantList safeRows(const QVariantList &rows) {
    QVariantList result;
    for (const auto &value : rows.mid(0, 100)) {
        const auto row = value.toMap();
        if (row.value("failed").toBool()) continue;
        QVariantMap safe;
        for (const auto &key : {"provider", "windows", "metrics", "plan", "source", "updatedAt", "credits", "resetCredits", "accountKey", "accountNumber"})
            if (row.contains(key)) safe[key] = row.value(key);
        // Activity callers supply only validated numeric summaries/date buckets.
        if (row.contains("activity")) safe["activity"] = row.value("activity");
        // Identity-free numeric/metric projection. No raw provider payload or arbitrary diagnostics.
        safe["failed"] = false;
        safe["error"] = QString();
        safe["details"] = QVariantList{};
        result.append(safe);
    }
    return result;
}
}

QByteArray UsageSnapshotStore::readRegularFile(const QString &path, qint64 maxBytes) {
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return {};
    struct stat info {};
    if (::fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size > maxBytes) { ::close(fd); return {}; }
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) { ::close(fd); return {}; }
    return file.read(maxBytes + 1).left(maxBytes);
}

QString UsageSnapshotStore::digest(const QByteArray &value) {
    return QString::fromLatin1(QCryptographicHash::hash(value, QCryptographicHash::Sha256).toHex());
}

QString UsageSnapshotStore::codexIdentity(const QString &path) {
    const auto bytes = readRegularFile(path);
    const auto document = QJsonDocument::fromJson(bytes);
    if (!document.isObject()) return {};
    const auto root = document.object();
    const auto tokens = root.value("tokens").toObject();
    const auto account = tokens.value("account_id").toString();
    if (account.isEmpty() || tokens.value("access_token").toString().isEmpty() ||
        !root.value("OPENAI_API_KEY").toString().isEmpty() ||
        (!root.value("auth_mode").toString().isEmpty() && root.value("auth_mode").toString() != "chatgpt")) return {};
    const auto parts = tokens.value("id_token").toString().toLatin1().split('.');
    const auto claims = parts.size() > 1 ? QJsonDocument::fromJson(
        QByteArray::fromBase64(parts[1], QByteArray::Base64UrlEncoding)).object() : QJsonObject{};
    if (claims.value("sub").toString().isEmpty()) return {};
    // account_id is the workspace; include the user subject when available. These
    // local claims select a cache, not authorization, and are never written verbatim.
    return digest(QJsonDocument(QJsonArray{account, claims.value("sub").toString()}).toJson(QJsonDocument::Compact));
}

UsageSnapshotStore::UsageSnapshotStore(QString path) : m_path(std::move(path)) {
    const auto document = QJsonDocument::fromJson(readRegularFile(m_path, 8 * 1024 * 1024));
    if (!document.isObject() || document["version"].toInt() != 1 || !document["records"].isObject()) return;
    const auto records = document["records"].toObject();
    if (records.size() > 256) return;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = records.begin(); it != records.end(); ++it) {
        const auto value = it.value().toObject();
        const double at = value.value("fetchedAt").toDouble();
        if (!QRegularExpression("^[a-f0-9]{64}$").match(it.key()).hasMatch() ||
            at <= 0 || at > now + 60000 || now - at > retention || !value["rows"].isArray()) continue;
        const auto rows = safeRows(value["rows"].toArray().toVariantList());
        if (rows.isEmpty()) continue;
        m_records.insert(it.key(), {rows, qint64(at), 0, {}, true, true});
    }
}

QVariantList UsageSnapshotStore::rows(const QString &key, qint64 now, qint64 staleAfter) const {
    if (!m_records.contains(key)) return {};
    const auto record = m_records.value(key);
    auto rows = record.rows;
    if (rows.isEmpty() && !record.error.isEmpty())
        rows.append(QVariantMap{{"windows", QVariantList{}}, {"metrics", QVariantList{}}, {"details", QVariantList{}}});
    for (auto &value : rows) {
        auto row = value.toMap();
        row["lastSuccessAt"] = record.fetchedAt;
        row["lastAttemptAt"] = record.attemptedAt;
        row["lastError"] = record.error;
        row["restored"] = record.restored;
        row["stale"] = record.restored || !record.error.isEmpty() ||
            (record.fetchedAt > 0 && (now < record.fetchedAt || now - record.fetchedAt >= staleAfter));
        row["failed"] = record.fetchedAt == 0 && !record.error.isEmpty();
        if (!record.error.isEmpty()) row["error"] = record.error;
        value = row;
    }
    return rows;
}

void UsageSnapshotStore::success(const QString &key, const QVariantList &rows, qint64 now, bool persistent) {
    if (key.isEmpty() || rows.isEmpty()) return;
    m_records[key] = {rows, now, now, {}, false, persistent};
    if (m_records.size() > 256) {
        auto oldest = std::min_element(m_records.begin(), m_records.end(), [](const Record &a, const Record &b) {
            return a.fetchedAt < b.fetchedAt;
        });
        m_records.erase(oldest);
    }
    if (persistent) save();
}

void UsageSnapshotStore::failure(const QString &key, const QString &error, qint64 now) {
    if (!m_records.contains(key) && m_records.size() >= 256) {
        auto oldest = std::min_element(m_records.begin(), m_records.end(), [](const Record &a, const Record &b) {
            return a.fetchedAt < b.fetchedAt;
        });
        m_records.erase(oldest);
    }
    auto &record = m_records[key];
    record.error = error;
    record.attemptedAt = now;
    // Failures never replace the last-good persisted snapshot or advance its age.
}

void UsageSnapshotStore::save() {
    QJsonObject records;
    const auto now = QDateTime::currentMSecsSinceEpoch();
    for (auto it = m_records.cbegin(); it != m_records.cend(); ++it) {
        if (!it->persistent || now - it->fetchedAt > retention) continue;
        records[it.key()] = QJsonObject{{"fetchedAt", double(it->fetchedAt)},
            {"rows", QJsonArray::fromVariantList(safeRows(it->rows))}};
    }
    QSaveFile file(m_path);
    const auto bytes = QJsonDocument(QJsonObject{{"version", 1}, {"records", records}}).toJson(QJsonDocument::Compact);
    if (bytes.size() > 8 * 1024 * 1024 || QFileInfo(m_path).isSymLink() ||
        !QDir().mkpath(QFileInfo(m_path).absolutePath()) || !file.open(QIODevice::WriteOnly)) {
        m_writeError = "Quota cache could not be saved; live readings remain available."; return;
    }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        m_writeError = "Quota cache could not be saved; live readings remain available."; return;
    }
    m_writeError.clear();
}
