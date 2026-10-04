#pragma once

#include <QHash>
#include <QString>
#include <QVariant>

// Last-good display data only. Credentials and account names never enter this file.
// A caller must resolve the current credential identity before looking up a record.
class UsageSnapshotStore {
public:
    explicit UsageSnapshotStore(QString path);
    QVariantList rows(const QString &key, qint64 now, qint64 staleAfter) const;
    void success(const QString &key, const QVariantList &rows, qint64 now, bool persistent);
    void failure(const QString &key, const QString &error, qint64 now);
    QString writeError() const { return m_writeError; }
    static QString digest(const QByteArray &value);
    static QByteArray readRegularFile(const QString &path, qint64 maxBytes = 1024 * 1024);
    static QString codexIdentity(const QString &path);

private:
    struct Record {
        QVariantList rows;
        qint64 fetchedAt = 0, attemptedAt = 0;
        QString error;
        bool restored = false, persistent = false;
    };
    QString m_path, m_writeError;
    QHash<QString, Record> m_records;
    void save();
};
