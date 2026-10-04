#pragma once

#include "CodexActivityProbe.h"
#include "UsageSnapshotStore.h"
#include <QHash>
#include <QObject>
#include <QVariant>

// Account activity is provider-reported history, never combined with inferred
// rollout ownership or local list-price estimates. No timer initiates reads.
class CodexActivity final : public QObject {
    Q_OBJECT
public:
    CodexActivity(QString home, QString cachePath, QObject *parent = nullptr);
    ~CodexActivity() override;
    void configure(const QString &executable);
    bool request(const QString &file);
    bool busy() const { return !m_jobs.isEmpty() || !m_pending.isEmpty(); }
    QVariantMap state(const QString &file) const;
    QString cacheError() const { return m_cache.writeError(); }

signals:
    void changed();

private:
    struct Target { QString file, key, identity; };
    QString m_home, m_executable = "codex";
    UsageSnapshotStore m_cache;
    QList<Target> m_pending;
    QHash<QString, CodexActivityProbe *> m_jobs;
    int m_generation = 0;
    QString path(const QString &file) const;
    QString binding(const QString &file) const;
    void dispatch();
};
