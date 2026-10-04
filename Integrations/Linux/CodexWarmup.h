#pragma once

#include <QByteArray>
#include <QMap>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVariant>
#include <functional>
#include <memory>

class QTemporaryDir;

// Quota-consuming requests are deliberately separate from read-only refreshes.
// Automatic sends require per-identity consent and a durably claimed reset.
class CodexWarmup final : public QObject {
    Q_OBJECT
public:
    using Clock = std::function<qint64()>;
    static constexpr auto defaultModel = "gpt-5.6-luna";
    CodexWarmup(QString codexHome, QString statePath, QObject *parent = nullptr, Clock clock = {});
    ~CodexWarmup() override;
    void configure(const QString &codex, const QString &quotaCLI, const QString &model);
    void observe(const QString &file, const QVariantList &rows);
    bool setEnabled(const QString &file, bool enabled);
    bool ping(const QString &file);
    void checkDue();
    QStringList monitoredFiles() const;
    bool busy() const;
    QVariantMap state(const QString &file) const;
    static QStringList pingArguments(const QString &model, const QString &cataloguePath);

signals:
    void changed();
    void quotaReceived(const QString &file, const QByteArray &json);

private:
    struct Record {
        QString identity;
        bool enabled = false;
        bool paused = false;
        qint64 reset = 0;
        qint64 claimed = 0;
        qint64 attempted = 0;
        int resetCredits = -1;
        bool freshResetPending = false;
        QString status;
    };
    enum class Phase { Idle, Help, Preflight, Ping, Verify };
    QString identity(const QString &file) const;
    bool save();
    void load();
    bool start(const QString &file, bool automatic);
    void run(Phase phase, const QString &program, const QStringList &args);
    void completed(bool failed);
    void finish(const QString &status, bool pause = false);
    void killChild();
    QString m_home, m_path, m_codex = "codex", m_quotaCLI, m_model = defaultModel, m_cataloguePath;
    QMap<QString, Record> m_records;
    Clock m_now;
    QProcess m_process;
    QTimer m_deadline;
    std::unique_ptr<QTemporaryDir> m_work;
    QByteArray m_output;
    qint64 m_outputBytes = 0;
    bool m_ioFailure = false, m_blocked = false, m_automatic = false;
    Phase m_phase = Phase::Idle;
    QString m_file, m_identity;
    qint64 m_reset = 0;
};
