#pragma once

#include "AntigravityCredentials.h"
#include "AntigravityAccountIdentity.h"
#include <QElapsedTimer>

#include <QJsonObject>
#include <QDateTime>
#include <QMap>
#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <QTimeZone>
#include <QVariant>
#include <functional>
#include <memory>

// agy has independent shared Gemini, Argon, and Claude/GPT pools. A scheduled warm-up is one
// quota-consuming operation; read-only monitoring and ordinary quota UI stay separate.
class AntigravityWarmup final : public QObject {
    Q_OBJECT
public:
    using Clock = std::function<qint64()>;
    using TimeZoneSource = std::function<QTimeZone()>;
    using CredentialReader = std::function<AntigravityCredentialResult(const QString &)>;
    using AccountLookup = std::function<void(const QString &, AntigravityAccountCallback)>;
    AntigravityWarmup(QString home, QString statePath, QObject *parent = nullptr, Clock clock = {}, TimeZoneSource zone = {}, CredentialReader reader = {}, AccountLookup lookup = {});
    ~AntigravityWarmup() override;
    void configure(const QString &cli, const QString &geminiModel, const QString &thirdPartyModel,
                   const QString &argonModel = QStringLiteral("gemini-4-argon-low"));
    bool setEnabled(const QString &family, bool enabled);
    bool setMorningEnabled(const QString &family, bool enabled, const QString &time = {});
    bool setFollowupEnabled(const QString &family, bool enabled);
    bool ping(const QString &family);
    bool monitor();
    void checkDue();
    bool busy() const;
    QVariantMap state(const QString &family) const;
    static QStringList families();
    static QString familyLabel(const QString &family);
    static bool supportsMorning(const QString &family);
    static bool modelMatchesFamily(const QString &family, const QString &model);
    static QString familyForWindow(const QString &key);
    static bool isMorningWindow(const QString &key);

signals:
    void changed();

private:
    struct Window { double remaining = -1; qint64 reset = 0; bool unstarted = false, inactive = false; };
    struct Quota { Window weekly, session; };
    struct Record {
        QString binding, model, status;
        bool enabled = false, paused = false, pending = false;
        qint64 reset = 0, claimed = 0, attempted = 0, checked = 0;
        double remaining = -1;
        bool morningEnabled = false;
        QString morningTime = "06:30", morningHandledDate{}, morningStatus{};
        qint64 sessionReset = 0;
        bool followupEnabled = false;
        qint64 morningReset = 0, followupClaimed = 0;
        QString followupStatus{};
        qint64 lastSuccess = 0;
        QString lastSuccessKind{};
        QString accountKey{};
        bool poolMissing = false;
    };
    enum class Phase { Idle, Version, Help, Bootstrap, Identity, Quota, Ping, Verify };
    enum class Operation { Monitor, Manual, Automatic, Morning, Followup };
    QString m_home, m_path, m_cli = "agy", m_family, m_binding;
    QMap<QString, QString> m_models;
    QMap<QString, Record> m_records;
    Clock m_now;
    TimeZoneSource m_zone;
    CredentialReader m_readCredentials;
    AccountLookup m_accountLookup;
    QString m_verifiedBinding, m_verifiedAccount, m_profileAccessToken;
    quint64 m_identitySequence = 0;
    mutable AntigravityCredentialResult m_credentials;
    mutable QElapsedTimer m_credentialsAge;
    Phase m_phase = Phase::Idle;
    Operation m_operation = Operation::Monitor;
    QProcess m_child;
    QTimer m_deadline;
    std::unique_ptr<QTemporaryDir> m_work;
    QByteArray m_output, m_help;
    qint64 m_bytes = 0, m_pid = 0, m_nextMonitor = 0, m_triggerReset = 0;
    qint64 m_followupReset = 0;
    bool m_blocked = false, m_ioFailure = false;
    void refreshCredentials(bool force = false) const;
    QJsonObject credentials() const;
    QString binding() const;
    QString bindingForExecutable(const QString &path) const;
    bool sameBinding() const;
    bool canVerifyAccount(const QString &family) const;
    bool acceptsAccount(const QString &family) const;
    static QStringList quotaArguments(const QString &model = {});
    void verifyAccount();
    void accountVerified(const QString &subject, const QString &error);
    QDateTime morningTarget(const Record &record, const QDate &date) const;
    QDateTime nextMorning(const Record &record) const;
    bool checkMorningDue(const QString &family);
    bool allowMorningPing(const Quota &quota);
    bool allowFreshSessionPing(const Quota &quota, const QString &label);
    QDateTime followupTarget(const Record &record) const;
    bool checkFollowupDue(const QString &family);
    bool allowFollowupPing(const Quota &quota);
    bool start(Operation operation, const QString &family);
    bool preparePrivateProfile();
    void run(Phase phase, const QStringList &arguments, bool privateProfile);
    void completed(bool failed);
    void finish(const QString &status, bool pause);
    void killChild();
    bool decodeQuota(const QJsonObject &report, QMap<QString, Quota> &quotas, bool &separateArgonReported) const;
    void observe(const QMap<QString, Quota> &quotas, bool separateArgonReported);
    void addPresentation(QVariantMap &state, const Record &record) const;
    void load();
    bool save();
};
