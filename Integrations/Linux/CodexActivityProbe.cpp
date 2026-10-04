#include "CodexActivityProbe.h"
#include "UsageSnapshotStore.h"

#include <QCryptographicHash>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QProcessEnvironment>
#include <QtEndian>
#include <cmath>
#include <csignal>
#include <unistd.h>

namespace {
bool optionalCount(const QJsonValue &value) {
    return value.isNull() || value.isUndefined() || (value.isDouble() &&
        std::isfinite(value.toDouble()) && value.toDouble() >= 0 &&
        value.toDouble() <= 9007199254740991.0 && std::floor(value.toDouble()) == value.toDouble());
}
}

CodexActivityProbe::CodexActivityProbe(QObject *parent) : CodexActivityProbe(Limits{}, parent) {}

CodexActivityProbe::CodexActivityProbe(Limits limits, QObject *parent) : QObject(parent), m_limits(limits) {
    m_deadline.setSingleShot(true);
    connect(&m_process, &QProcess::started, this, [this] {
        m_group = m_process.processId();
        send({{"id", 1}, {"method", "initialize"}, {"params", QJsonObject{
            {"clientInfo", QJsonObject{{"name", "codexbar_activity"}, {"version", "1.0"}}}}}});
    });
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &CodexActivityProbe::receive);
    connect(&m_process, &QProcess::readyReadStandardError, this, [this] {
        // Drain, but never publish or persist CLI diagnostics (may contain credentials).
        m_bytes += m_process.readAllStandardError().size();
        if (m_bytes > m_limits.outputBytes) close("Codex activity response exceeded the output limit.");
    });
    connect(&m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        receive();
        finish(status == QProcess::NormalExit ? code : -1);
    });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_error = "Could not start Codex. Check the Codex executable in Settings → Providers.";
            finish(-1);
        } else if (error == QProcess::WriteError || error == QProcess::ReadError) {
            close("The Codex activity connection closed unexpectedly.");
        }
    });
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        if (m_phase == Phase::Closing) {
            m_phase = Phase::Terminating;
            signalGroup(SIGTERM);
            m_deadline.start(m_limits.terminateMs);
        } else if (m_phase == Phase::Terminating) {
            m_phase = Phase::Killing;
            signalGroup(SIGKILL);
        } else if (m_phase != Phase::Finished) {
            close("Codex account activity timed out. Retry this account.");
        }
    });
}

CodexActivityProbe::~CodexActivityProbe() {
    m_deadline.stop();
    m_process.disconnect(this);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.closeWriteChannel();
        if (!m_process.waitForFinished(200)) {
            signalGroup(SIGTERM);
            if (!m_process.waitForFinished(200)) {
                signalGroup(SIGKILL);
                m_process.waitForFinished(1000);
            }
        }
    }
    signalGroup(SIGKILL); // Any remaining descendants belong exclusively to this probe.
}

QString CodexActivityProbe::profileId(const QString &authPath) {
    // Match this fork's login/src/auth_profile.rs. The immutable selected-file
    // profile is different from a default/keyring profile, even for auth.json.
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const auto &part : {QByteArray("codex-auth-profile-v1"), QByteArray("linux"),
            QByteArray("selected"), QByteArray("file"), QFile::encodeName(authPath)}) {
        const quint64 length = qToLittleEndian(quint64(part.size()));
        hash.addData(QByteArrayView(reinterpret_cast<const char *>(&length), sizeof(length)));
        hash.addData(part);
    }
    return QString::fromLatin1(hash.result().toHex());
}

bool CodexActivityProbe::normalize(const QJsonObject &result, QJsonObject *activity) {
    if (!result.value("summary").isObject() || (!result.value("threadUsage").isNull() &&
        !result.value("threadUsage").isUndefined())) return false;
    const auto source = result.value("summary").toObject();
    QJsonObject summary;
    for (const auto &key : {"lifetimeTokens", "peakDailyTokens", "longestRunningTurnSec", "currentStreakDays", "longestStreakDays"}) {
        const auto value = source.value(key);
        if (!optionalCount(value)) return false;
        summary[key] = value.isUndefined() ? QJsonValue(QJsonValue::Null) : value;
    }
    const auto daily = result.value("dailyUsageBuckets");
    if (!daily.isArray() && !daily.isNull() && !daily.isUndefined()) return false;
    if (daily.toArray().size() > 10000) return false;
    QMap<QString, QJsonValue> days;
    for (const auto &value : daily.toArray()) {
        if (!value.isObject()) return false;
        const auto item = value.toObject();
        const auto day = item.value("startDate").toString();
        const auto date = QDate::fromString(day, Qt::ISODate);
        const auto tokens = item.value("tokens");
        if (day.size() != 10 || !date.isValid() || date.toString(Qt::ISODate) != day ||
            !tokens.isDouble() || !optionalCount(tokens) || days.contains(day)) return false;
        days.insert(day, tokens);
    }
    QJsonArray buckets;
    for (auto it = days.cbegin(); it != days.cend(); ++it)
        buckets.append(QJsonObject{{"startDate", it.key()}, {"tokens", it.value()}});
    *activity = {{"summary", summary}, {"dailyUsageBuckets", daily.isArray() ? QJsonValue(buckets) : QJsonValue(QJsonValue::Null)}};
    return true;
}

bool CodexActivityProbe::identityMatches() const {
    return !m_identity.isEmpty() && UsageSnapshotStore::codexIdentity(m_authPath) == m_identity;
}

void CodexActivityProbe::start(const QString &executable, const QString &authPath) {
    if (m_phase != Phase::Idle) return;
    m_authPath = QFileInfo(authPath).absoluteFilePath();
    m_identity = UsageSnapshotStore::codexIdentity(m_authPath);
    if (m_identity.isEmpty()) {
        m_error = "A regular named ChatGPT auth file with a known account identity is required.";
        finish(-1); return;
    }
    m_work = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/codexbar-activity-XXXXXX");
    if (!m_work->isValid()) { m_error = "Cannot create the private activity-check directory."; finish(-1); return; }
    QProcessEnvironment env;
    const auto inherited = QProcessEnvironment::systemEnvironment();
    for (const auto &key : {"PATH", "LANG", "LC_ALL", "TZ", "HTTPS_PROXY", "HTTP_PROXY", "ALL_PROXY", "NO_PROXY",
            "https_proxy", "http_proxy", "all_proxy", "no_proxy", "SSL_CERT_FILE", "SSL_CERT_DIR"})
        if (inherited.contains(key)) env.insert(key, inherited.value(key));
    // An absolute auth selector works with a separate Codex home. No shared
    // config, environment definitions, logs, state DB, or daemon sockets are read.
    for (const auto &key : {"HOME", "CODEX_HOME", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME",
            "XDG_CACHE_HOME", "XDG_RUNTIME_DIR", "TMPDIR"}) {
        const auto path = m_work->filePath(QString(key).toLower());
        if (!QDir().mkpath(path) || !QFile::setPermissions(path,
                QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
            m_error = "Cannot initialize the private activity-check directory."; finish(-1); return;
        }
        env.insert(key, path);
    }
    env.insert("CODEX_AUTH_FILE", m_authPath);
    env.insert("CODEX_INTERNAL_APP_SERVER_REMOTE_CONTROL_DISABLED", "1");
    QStringList args{"-s", "read-only", "-a", "never"};
    for (const auto &setting : {"forced_login_method=\"chatgpt\"", "cli_auth_credentials_store=\"file\"",
            "analytics.enabled=false", "feedback.enabled=false", "history.persistence=\"none\"",
            "features.plugins=false", "features.hooks=false", "features.apps=false", "features.memories=false",
            "features.code_mode_host=false", "features.skip_host_skill_discovery=true", "skills.bundled.enabled=false"})
        args << "-c" << setting;
    args << "app-server" << "--stdio";
    m_process.setProcessEnvironment(env);
    m_process.setWorkingDirectory(m_work->path());
    m_process.setChildProcessModifier([] { if (::setsid() < 0) ::_exit(127); });
    m_phase = Phase::Initialize; m_expectedId = 1;
    m_deadline.start(m_limits.queryMs);
    m_process.start(executable, args);
}

void CodexActivityProbe::send(const QJsonObject &message) {
    const auto bytes = QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
    if (m_process.write(bytes) != bytes.size()) close("Cannot send the read-only Codex activity request.");
}

void CodexActivityProbe::receive() {
    const auto bytes = m_process.readAllStandardOutput();
    m_bytes += bytes.size();
    if (m_phase >= Phase::Closing) return;
    if (m_bytes > m_limits.outputBytes) { close("Codex activity response exceeded the output limit."); return; }
    m_buffer.append(bytes);
    int newline;
    while (m_phase < Phase::Closing && (newline = m_buffer.indexOf('\n')) >= 0) {
        const auto line = m_buffer.left(newline).trimmed();
        m_buffer.remove(0, newline + 1);
        if (line.isEmpty()) continue;
        const auto json = QJsonDocument::fromJson(line);
        if (!json.isObject()) { close("Codex returned malformed activity RPC data."); return; }
        handle(json.object());
    }
}

void CodexActivityProbe::handle(const QJsonObject &message) {
    if (!identityMatches()) { close("Account credentials changed during the check; result discarded."); return; }
    if (message.contains("method")) {
        if (message.contains("id")) close("Codex requested an interactive action; the activity checker cannot approve it.");
        return; // Unsolicited notifications never satisfy a request.
    }
    if (!message.value("id").isDouble() || message.value("id").toDouble() != m_expectedId) return;
    if (message.contains("error")) {
        const auto code = message.value("error").toObject().value("code").toInt();
        close(code == -32601 ? "This Codex binary lacks named-account activity RPC support. Update the Codex executable." :
            "Codex could not read this account's activity. Check sign-in and retry.");
        return;
    }
    if (!message.value("result").isObject()) { close("Codex returned an invalid activity response."); return; }
    const auto result = message.value("result").toObject();
    if (m_phase == Phase::Initialize) {
        if (QDir::cleanPath(result.value("codexHome").toString()) != QDir::cleanPath(m_work->filePath("codex_home"))) {
            close("Codex did not initialize in the private check directory; nothing queried."); return;
        }
        m_phase = Phase::Profile; m_expectedId = 2;
        send({{"method", "initialized"}, {"params", QJsonObject{}}});
        if (m_phase == Phase::Profile) send({{"id", 2}, {"method", "server/read"}, {"params", QJsonObject{}}});
    } else if (m_phase == Phase::Profile) {
        if (result.value("authProfile").toObject().value("profileOpaqueId").toString() != profileId(m_authPath)) {
            close("Codex selected a different auth profile; nothing queried."); return;
        }
        m_phase = Phase::Usage; m_expectedId = 3;
        send({{"id", 3}, {"method", "account/usage/read"}});
    } else if (m_phase == Phase::Usage) {
        if (!normalize(result, &m_activity)) { close("Codex returned invalid account activity values."); return; }
        close();
    }
}

void CodexActivityProbe::close(const QString &error) {
    if (m_phase == Phase::Finished) return;
    if (!error.isEmpty()) { m_error = error; m_activity = {}; }
    if (m_phase >= Phase::Closing) return;
    m_phase = Phase::Closing;
    m_buffer.clear();
    m_process.closeWriteChannel();
    m_deadline.start(m_limits.closeMs);
    if (m_process.state() == QProcess::NotRunning) finish(m_process.exitCode());
}

void CodexActivityProbe::cancel() { close("Account activity check cancelled."); }

void CodexActivityProbe::signalGroup(int signal) {
    if (m_group > 0) ::kill(-m_group, signal);
    if (m_process.state() != QProcess::NotRunning) {
        if (signal == SIGKILL) m_process.kill();
        else m_process.terminate();
    }
}

void CodexActivityProbe::finish(int exitCode) {
    if (m_phase == Phase::Finished) return;
    m_deadline.stop();
    if (m_error.isEmpty() && !identityMatches()) m_error = "Account credentials changed during the check; result discarded.";
    if (m_error.isEmpty() && (m_activity.isEmpty() || (exitCode != 0 && m_phase < Phase::Terminating)))
        m_error = "Codex exited before completing the activity check.";
    signalGroup(SIGKILL);
    m_group = 0;
    m_phase = Phase::Finished;
    m_work.reset();
    if (!m_error.isEmpty()) m_activity = {};
    emit completed(m_activity, m_error);
}
