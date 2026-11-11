#pragma once

#include "CodexWarmup.h"
#include "AntigravityWarmup.h"
#include "CodexActivity.h"
#include "UsageSnapshotStore.h"

#include <QJSEngine>
#include <QJsonObject>
#include <QHash>
#include <QLocalServer>
#include <QObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QSet>
#include <QTimer>
#include <QVariant>

class DesktopController : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList providers READ providers NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList codexAuthFiles READ codexAuthFiles NOTIFY codexAuthFilesChanged)
    Q_PROPERTY(QVariantList codexWarmupAccounts READ codexWarmupAccounts NOTIFY changed)
    Q_PROPERTY(QVariantList antigravityWarmupPools READ antigravityWarmupPools NOTIFY changed)
    Q_PROPERTY(QVariantList usageEntries READ usageEntries NOTIFY changed)
    Q_PROPERTY(bool launchAtLogin READ launchAtLogin NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList entries READ entries NOTIFY changed)
    Q_PROPERTY(QVariantList spending READ spending NOTIFY changed)
    Q_PROPERTY(QVariantList accountActivity READ accountActivity NOTIFY changed)
    Q_PROPERTY(bool activityBusy READ activityBusy NOTIFY changed)
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString costError READ costError NOTIFY changed)
    Q_PROPERTY(QString configError READ configError NOTIFY settingsChanged)
    Q_PROPERTY(QString summary READ summary NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool costBusy READ costBusy NOTIFY changed)
    Q_PROPERTY(bool stale READ stale NOTIFY changed)
    Q_PROPERTY(QString updated READ updated NOTIFY changed)
    Q_PROPERTY(QString cacheError READ cacheError NOTIFY changed)
    Q_PROPERTY(bool warmupBusy READ warmupBusy NOTIFY changed)

public:
    explicit DesktopController(const QString &cliOverride, QObject *parent = nullptr, AntigravityWarmup::AccountLookup accountLookup = {});
    ~DesktopController() override;
    bool listen(const QString &socket);
    QVariantList providers() const { return m_providers; }
    QVariantList codexAuthFiles() const;
    QVariantList codexWarmupAccounts() const;
    QVariantMap codexWarmupState(const QString &file) const;
    Q_INVOKABLE bool pingCodexAccount(const QString &file);
    Q_INVOKABLE bool setCodexAutoPing(const QString &file, bool enabled);
    QVariantList antigravityWarmupPools() const;
    QVariantMap antigravityWarmupState(const QString &family) const;
    Q_INVOKABLE bool setAntigravityMorningPing(const QString &family, bool enabled, const QString &time);
    Q_INVOKABLE bool setAntigravityFollowupPing(const QString &family, bool enabled);
    Q_INVOKABLE bool pingAntigravity(const QString &family);
    Q_INVOKABLE bool setAntigravityAutoPing(const QString &family, bool enabled);
    QVariantList usageEntries() const;
    bool launchAtLogin() const;
    Q_INVOKABLE bool setLaunchAtLogin(bool enabled);
    Q_INVOKABLE bool accountAction(const QString &provider, const QString &action);
    Q_INVOKABLE bool checkCodexAuthFile(const QString &fileName);
    Q_INVOKABLE bool checkAllCodexAuthFiles();
    Q_INVOKABLE bool checkProvider(const QString &provider);
    bool checkingCodexAuthFile(const QString &fileName) const;
    bool checkingProvider(const QString &provider) const;
    Q_INVOKABLE bool metricVisible(const QString &provider, const QString &key) const;
    Q_INVOKABLE bool setMetricVisible(const QString &provider, const QString &key, bool visible);
    Q_INVOKABLE bool moveMetric(const QString &provider, const QString &key, int direction);
    QVariantMap codexPlanStyle(const QString &plan) const;
    QVariantList entries() const { return m_entries; }
    QVariantList spending() const { return m_spending; }
    QVariantMap settings() const { return m_settings; }
    QString error() const { return m_error; }
    QString costError() const { return m_costError; }
    QString configError() const { return m_configError; }
    QString summary() const { return m_summary; }
    QString cacheError() const { return m_snapshots ? m_snapshots->writeError() : QString(); }
    bool warmupBusy() const { return (m_warmup && m_warmup->busy()) || (m_agyWarmup && m_agyWarmup->busy()); }
    bool busy() const { return !m_usageJobs.isEmpty() || !m_pendingTargets.isEmpty() || warmupBusy(); }
    bool costBusy() const { return !m_costJobs.isEmpty(); }
    bool stale() const;
    QString updated() const;
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void refreshCosts();
    Q_INVOKABLE bool checkAccountActivity(const QString &file);
    Q_INVOKABLE void checkAllAccountActivity();
    Q_INVOKABLE void refreshAccountActivity();
    QVariantList accountActivity() const;
    bool activityBusy() const { return m_activity && m_activity->busy(); }
    Q_INVOKABLE void showWindow(const QString &page);
    Q_INVOKABLE bool saveSettings(const QVariantMap &changes);
    Q_INVOKABLE void copySummary();
    QJsonObject snapshot() const;

signals:
    void changed();
    void settingsChanged();
    void codexAuthFilesChanged();
    void windowRequested(const QString &page);

private:
    mutable QJSEngine m_engine; // Pure display projection allocates JS values in const getters.
    QJSValue m_usageModel, m_noticeModel, m_noticeState;
    QProcess m_catalog;
    QVariantList m_providers;
    struct UsageTarget {
        QString provider;
        QString codexAuthFile;
    };
    QList<UsageTarget> m_pendingTargets;
    bool m_showAllCodexEntries = false;
    void dispatchUsageJobs();
    void startUsageTargets(const QList<UsageTarget> &targets);
    QList<UsageTarget> configuredUsageTargets() const;
    QString usageBinding(const UsageTarget &target, bool *persistent = nullptr) const;
    QVariantList targetRows(const UsageTarget &target) const;
    void rebuildEntries();
    void acceptUsage(const UsageTarget &target, const QString &binding, const QByteArray &json, bool failed);
    void startUsageProbe(const UsageTarget &target);
    void loadProviders();
    QTimer m_poll, m_clock, m_warmupMonitor;
    QLocalServer m_server;
    QVariantMap m_settings;
    QVariantList m_entries, m_spending;
    std::unique_ptr<UsageSnapshotStore> m_snapshots;
    QHash<QString, QProcess *> m_usageJobs, m_costJobs;
    QHash<QString, qint64> m_retryAfter;
    QHash<QString, QString> m_costErrors;
    QSet<QString> m_pendingNotices;
    QString m_configPath, m_error, m_costError, m_configError, m_summary;
    qint64 m_updated = 0, m_costUpdated = 0;
    int m_generation = 0;
    bool m_configBlocked = false;
    CodexWarmup *m_warmup = nullptr;
    AntigravityWarmup *m_agyWarmup = nullptr;
    CodexActivity *m_activity = nullptr;
    void loadSettings(const QString &cliOverride);
    bool validate(QVariantMap &settings);
    QString codexHomePath() const;
    QString selectedCodexAuthFile() const;
    QString codexAuthLabel(const QString &fileName) const;
    QString codexAuthUsageSummary(const QString &fileName) const;
    bool isDiscoveredCodexAuthFile(const QString &fileName) const;
    bool writeSettingsFile(const QVariantMap &settings);
    void updateNotifications(const QVariantList &entries);
    void monitorAutoPingAccounts();
    void monitorAntigravityAutoPing();
    QJSValue call(const QJSValue &module, const QString &function, const QJSValueList &args) const;
};
