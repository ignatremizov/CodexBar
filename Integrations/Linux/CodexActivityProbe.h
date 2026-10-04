#pragma once

#include <QJsonObject>
#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <memory>

// One read-only RPC transaction, always in an owned stdio child. Never connects
// to a daemon, starts a thread, or changes authentication on an existing server.
class CodexActivityProbe final : public QObject {
    Q_OBJECT
public:
    struct Limits {
        int queryMs = 45000;
        int closeMs = 2000;
        int terminateMs = 1000;
        qint64 outputBytes = 4 * 1024 * 1024;
    };
    explicit CodexActivityProbe(QObject *parent = nullptr);
    CodexActivityProbe(Limits limits, QObject *parent);
    ~CodexActivityProbe() override;
    void start(const QString &executable, const QString &authPath);
    void cancel();
    static QString profileId(const QString &authPath);
    static bool normalize(const QJsonObject &result, QJsonObject *activity);

signals:
    // Emitted only once the owned child has exited and temporary files are gone.
    void completed(const QJsonObject &activity, const QString &error);

private:
    enum class Phase { Idle, Initialize, Profile, Usage, Closing, Terminating, Killing, Finished };
    Limits m_limits;
    Phase m_phase = Phase::Idle;
    QProcess m_process;
    QTimer m_deadline;
    std::unique_ptr<QTemporaryDir> m_work;
    QString m_authPath, m_identity, m_error;
    QByteArray m_buffer;
    QJsonObject m_activity;
    qint64 m_bytes = 0, m_group = 0;
    int m_expectedId = 0;
    void send(const QJsonObject &message);
    void receive();
    void handle(const QJsonObject &message);
    void close(const QString &error = {});
    void finish(int exitCode);
    void signalGroup(int signal);
    bool identityMatches() const;
};
