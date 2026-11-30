#include "AntigravityWarmup.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcessEnvironment>
#include <QNetworkAccessManager>
#include <QRegularExpression>
#include <csignal>
#include <unistd.h>

QStringList AntigravityWarmup::quotaArguments(const QString &model) {
    QStringList args{"-p", "/usage", "--output-format", "json", "--print-timeout", "60s"};
    // Validate the exact model in the read-only preflight, before claiming a
    // model request. Never disable slash commands here: /usage would become
    // an inference prompt rather than the native zero-turn quota report.
    if (!model.isEmpty()) args << "--model" << model;
    return args;
}
namespace {
bool writePrivate(const QString &path, const QJsonObject &object) {
    QFile file(path);
    const auto data = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
        file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) && file.write(data) == data.size();
}
}

AntigravityWarmup::AntigravityWarmup(QString home, QString statePath, QObject *parent, Clock clock, TimeZoneSource zone, CredentialReader reader, AccountLookup lookup)
    : QObject(parent), m_home(QDir(home).absolutePath()), m_path(std::move(statePath)),
      m_now(clock ? std::move(clock) : Clock([] { return QDateTime::currentSecsSinceEpoch(); })),
      m_zone(zone ? std::move(zone) : TimeZoneSource([] { return QTimeZone::systemTimeZone(); })),
      m_readCredentials(reader ? std::move(reader) : CredentialReader(readAntigravityCredentials)) {
    if (lookup) m_accountLookup = std::move(lookup);
    else {
        auto *network = new QNetworkAccessManager(this);
        m_accountLookup = [this, network](const QString &token, AntigravityAccountCallback callback) {
            requestAntigravityAccount(*network, this, token, std::move(callback));
        };
    }
    load();
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, [this] {
        if (m_phase == Phase::Identity) { finish("agy account verification timed out; no ping sent", false); return; }
        m_ioFailure = true; killChild();
    });
    connect(&m_child, &QProcess::started, this, [this] { m_pid = m_child.processId(); });
    connect(&m_child, &QProcess::readyReadStandardOutput, this, [this] {
        const auto chunk = m_child.readAllStandardOutput(); m_bytes += chunk.size();
        if (m_bytes <= 1024 * 1024) m_output.append(chunk); else { m_ioFailure = true; killChild(); }
    });
    connect(&m_child, &QProcess::readyReadStandardError, this, [this] {
        const auto chunk = m_child.readAllStandardError(); m_bytes += chunk.size();
        // --help is emitted to stderr by agy. All other stderr is discarded;
        // it can contain credentials, private account names, and backend details.
        if (m_phase == Phase::Help && m_bytes <= 1024 * 1024) m_help.append(chunk);
        if (m_bytes > 1024 * 1024) { m_ioFailure = true; killChild(); }
    });
    connect(&m_child, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (m_pid > 0) ::kill(-m_pid, SIGKILL); // Owned leftover helpers only.
        m_pid = 0;
        completed(code != 0 || status != QProcess::NormalExit || m_ioFailure);
    });
    connect(&m_child, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) completed(true);
    });
}

AntigravityWarmup::~AntigravityWarmup() {
    m_child.disconnect(this); m_deadline.stop();
    killChild(); m_child.waitForFinished(1000);
}

bool AntigravityWarmup::start(Operation operation, const QString &family) {
    if (busy() || m_blocked || (operation != Operation::Monitor && !families().contains(family))) return false;
    if ((operation == Operation::Morning || operation == Operation::Followup) && !supportsMorning(family)) return false;
    refreshCredentials(true);
    const auto current = binding();
    if (current.isEmpty()) return false;
    if ((operation == Operation::Automatic || operation == Operation::Morning || operation == Operation::Followup) &&
        state(family)["paused"].toBool() && !canVerifyAccount(family)) return false;
    if (operation != Operation::Monitor) {
        const auto model = m_models.value(family);
        if (!modelMatchesFamily(family, model)) {
            m_records[family].status = "Choose an explicit model from this quota family in Settings";
            emit changed(); return false;
        }
        auto &r = m_records[family];
        if (operation == Operation::Manual && (r.binding != current || r.model != model) && !canVerifyAccount(family))
            r = Record{};
        if (r.binding.isEmpty()) { r.binding = current; r.model = model; }
        // A manual ping cannot be repeated by a rapid double-click.
        if (r.attempted > 0 && m_now() - r.attempted < 60) return false;
    }
    m_operation = operation; m_family = family; m_binding = current;
    m_triggerReset = family.isEmpty() ? 0 : m_records[family].reset;
    m_followupReset = operation == Operation::Followup ? m_records[family].morningReset : 0;
    if (operation == Operation::Followup) {
        auto &r = m_records[family];
        // A crash or duplicate tick cannot replay this occurrence, including a
        // preflight that failed before any model request. Never rearm on verify.
        r.followupClaimed = m_followupReset;
        r.followupStatus = "Checking quota after the morning reset…";
        if (!save()) { finish("Cannot persist follow-up attempt; nothing sent", true); return false; }
    }
    if (operation == Operation::Morning) {
        auto &r = m_records[family];
        r.morningHandledDate = QDateTime::fromSecsSinceEpoch(m_now(), m_zone()).date().toString(Qt::ISODate);
        r.morningStatus = "Checking quota for the " + r.morningTime + " daily ping…";
        // Claim before starting even the read-only preflight. A crash, repeated
        // clock tick, or restart cannot replay this morning's operation.
        if (!save()) { finish("Cannot persist daily attempt; nothing sent", true); return false; }
    }
    m_work = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/codexbar-agy-XXXXXX");
    if (!m_work->isValid() || !QDir(m_work->path()).mkdir("work")) {
        finish("Cannot prepare a private agy directory; nothing sent", false); return false;
    }
    if (!family.isEmpty()) m_records[family].status = "Checking agy support and credentials…";
    run(Phase::Version, {"--version"}, true);
    return true;
}

bool AntigravityWarmup::preparePrivateProfile() {
    const auto source = credentials();
    const auto token = source["token"].toObject();
    const auto expires = QDateTime::fromString(token["expiry"].toString(), Qt::ISODate);
    if (!sameBinding() || !expires.isValid() || expires.toSecsSinceEpoch() <= m_now() + 240) return false;
    m_profileAccessToken = token["access_token"].toString();
    const auto root = m_work->path();
    for (const auto &dir : {"home/.gemini/antigravity-cli", "home/.gemini/config", "config", "data", "state", "cache", "runtime", "tmp"})
        if (!QDir().mkpath(root + "/" + dir)) return false;
    // agy owns refresh of the native file. The isolated model run gets only a
    // currently valid access token, never a refresh credential or a keyring bus.
    const QJsonObject snapshot{{"auth_method", source["auth_method"]}, {"token", QJsonObject{
        {"access_token", token["access_token"]}, {"token_type", token["token_type"]}, {"expiry", token["expiry"]}}}};
    const QJsonArray deny{"read_file(*)", "write_file(*)", "command(*)", "unsandboxed(*)", "mcp(*)",
        "read_url(*)", "execute_url(*)"};
    // Do not use plan mode: agy prepends /plan prose in that mode. A deny-all
    // policy keeps the literal ping minimal without granting tools or writes.
    const QJsonObject settings{{"agentMode", "default"}, {"toolPermission", "strict"},
        {"enableTerminalSandbox", true}, {"allowNonWorkspaceAccess", false}, {"useG1Credits", false},
        {"enableTelemetry", false}, {"notifications", false},
        {"permissions", QJsonObject{{"deny", deny}, {"allow", QJsonArray{}}, {"ask", QJsonArray{}}}}};
    return writePrivate(root + "/home/.gemini/antigravity-cli/antigravity-oauth-token", snapshot) &&
        writePrivate(root + "/home/.gemini/antigravity-cli/settings.json", settings) &&
        writePrivate(root + "/home/.gemini/config/config.json", settings);
}

void AntigravityWarmup::run(Phase phase, const QStringList &arguments, bool privateProfile) {
    m_phase = phase; m_output.clear(); m_help.clear(); m_bytes = 0; m_ioFailure = false; m_pid = 0;
    QProcessEnvironment env;
    const auto inherited = QProcessEnvironment::systemEnvironment();
    for (const auto &key : {"PATH", "LANG", "LC_ALL", "TZ", "HTTPS_PROXY", "HTTP_PROXY", "ALL_PROXY", "NO_PROXY",
            "https_proxy", "http_proxy", "all_proxy", "no_proxy", "SSL_CERT_FILE", "SSL_CERT_DIR"})
        if (inherited.contains(key)) env.insert(key, inherited.value(key));
    if (privateProfile) {
        env.insert("HOME", m_work->filePath("home"));
        for (const auto &pair : {qMakePair("XDG_CONFIG_HOME", "config"), qMakePair("XDG_DATA_HOME", "data"),
                qMakePair("XDG_STATE_HOME", "state"), qMakePair("XDG_CACHE_HOME", "cache"),
                qMakePair("XDG_RUNTIME_DIR", "runtime"), qMakePair("TMPDIR", "tmp")})
            env.insert(pair.first, m_work->filePath(pair.second));
    } else {
        env.insert("HOME", m_home);
        for (const auto &key : {"DBUS_SESSION_BUS_ADDRESS", "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME",
                "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"}) if (inherited.contains(key)) env.insert(key, inherited.value(key));
    }
    // No API-key, custom backend, agent, project, remote-control, or selected
    // Codex/OAuth-account environment is inherited into agy.
    m_child.setProcessEnvironment(env);
    m_child.setWorkingDirectory(m_work->filePath("work"));
    m_child.setChildProcessModifier([] { ::setsid(); });
    m_child.setStandardInputFile(QProcess::nullDevice());
    auto args = arguments;
    if (phase != Phase::Help && phase != Phase::Version) args << "--log-file" << m_work->filePath("agy.log");
    if (m_operation == Operation::Morning && (phase == Phase::Ping || phase == Phase::Verify))
        m_records[m_family].morningStatus = m_records[m_family].status;
    m_deadline.start(phase == Phase::Help || phase == Phase::Version ? 10000 : 90000);
    m_child.start(m_cli, args);
    emit changed();
}

void AntigravityWarmup::killChild() {
    if (m_pid > 0) ::kill(-m_pid, SIGKILL);
    if (m_child.state() != QProcess::NotRunning) m_child.kill();
}

void AntigravityWarmup::completed(bool failed) {
    if (!busy()) return;
    m_deadline.stop(); m_output.append(m_child.readAllStandardOutput());
    if (!sameBinding()) {
        // Native read-only credential renewal may rotate its refresh credential.
        // Reverify the resulting account before using the new private profile.
        if (m_phase == Phase::Bootstrap && !binding().isEmpty()) m_binding = binding();
        else {
            const bool sent = m_phase == Phase::Ping || m_phase == Phase::Verify;
            finish(sent ? "agy sign-in changed during a ping; check before re-enabling" :
                "agy sign-in changed during quota check; account will be verified again", sent);
            return;
        }
    }
    const auto report = m_output.size() <= 1024 * 1024 ? QJsonDocument::fromJson(m_output).object() : QJsonObject{};
    if (failed || m_output.size() > 1024 * 1024 || report["status"] == "ERROR") {
        const bool sent = m_phase == Phase::Ping || m_phase == Phase::Verify;
        const auto stage = m_phase == Phase::Version ? QString("version check") : m_phase == Phase::Help ?
            QString("capability check") : m_phase == Phase::Bootstrap ? QString("native sign-in refresh") :
            m_phase == Phase::Ping ? QString("ping") : m_phase == Phase::Verify ? QString("post-ping quota verification") :
            QString("private quota check");
        auto reason = m_child.error() == QProcess::FailedToStart ? QString("could not start executable") :
            m_ioFailure ? QString("timeout or output limit") : QString("exit %1").arg(m_child.exitCode());
        // Classify only known errors into fixed text. Backend diagnostics may
        // contain tokens, paths, or account details and must not be persisted.
        if (report["error"].toString().startsWith("invalid model selection (")) {
            const auto model = m_models.value(m_family);
            reason += "; model selection rejected" + (model.isEmpty() ? QString() : " (" + model + ")") +
                "; run agy models and update the model in Settings";
        }
        const auto next = sent ? QString("quota may have been used. No automatic retry") :
            m_operation == Operation::Monitor || m_operation == Operation::Automatic ?
                QString("no ping sent. Read-only retry on next monitor") : QString("no ping sent");
        finish("agy " + stage + " failed (" + reason + "); " + next, sent); return;
    }
    if (m_phase == Phase::Version) {
        const auto match = QRegularExpression("^([0-9]+)\\.([0-9]+)\\.([0-9]+)$").match(QString::fromUtf8(m_output).trimmed());
        if (!match.hasMatch() || (match.captured(1).toUInt() < 1) ||
            (match.captured(1).toUInt() == 1 && (match.captured(2).toUInt() < 1 ||
                (match.captured(2).toUInt() == 1 && match.captured(3).toUInt() < 11)))) {
            finish("agy 1.1.11 or later required for read-only /usage; nothing sent", true); return;
        }
        run(Phase::Help, {"--help"}, true); return;
    }
    if (m_phase == Phase::Help) {
        const auto help = m_output + m_help;
        for (const auto &flag : {"--output-format", "--print-timeout", "--sandbox", "--model", "--disable-slash-commands"})
            if (!help.contains(flag)) { finish("Update agy: required headless safeguards unavailable", true); return; }
        const auto expiry = QDateTime::fromString(credentials()["token"].toObject()["expiry"].toString(), Qt::ISODate);
        if (expiry.isValid() && expiry.toSecsSinceEpoch() > m_now() + 240) {
            if (!preparePrivateProfile()) { finish("Cannot prepare isolated agy credentials; nothing sent", false); return; }
            verifyAccount(); return;
        }
        // Only ask native agy to refresh credentials when necessary. Ordinary
        // checks do not load the user's hooks, statusline, or project settings.
        run(Phase::Bootstrap, quotaArguments(), false); return;
    }
    if (m_phase == Phase::Bootstrap) {
        if (report["status"] != "SUCCESS" || report["command"].toObject()["name"] != "usage" ||
            report["num_turns"].toDouble(-1) != 0 || report.contains("error") || !preparePrivateProfile()) {
            finish("Fresh native agy sign-in required; no ping sent", false); return;
        }
        verifyAccount(); return;
    }
    if (m_phase == Phase::Ping) {
        if (report["status"] != "SUCCESS" || report["num_turns"].toDouble(-1) != 1 ||
            report.contains("error") || report.contains("command") || !report["response"].isString()) {
            finish("Ping result uncertain; no automatic retry", true); return;
        }
        m_records[m_family].status = "Ping completed; verifying agy quota…";
        run(Phase::Verify, quotaArguments(m_models.value(m_family)), true); return;
    }
    QMap<QString, Quota> quotas;
    bool separateArgonReported = false;
    if (!decodeQuota(report, quotas, separateArgonReported) || (!m_family.isEmpty() && !quotas.contains(m_family))) {
        finish(m_phase == Phase::Verify ? "Ping sent; quota unavailable. Check manually" :
            m_family == "gemini-argon" ? "Known separate Argon weekly quota required; nothing sent" :
                "Known weekly and five-hour quotas required; nothing sent", m_phase == Phase::Verify); return;
    }
    m_nextMonitor = 0;
    if (m_operation == Operation::Monitor) {
        observe(quotas, separateArgonReported); finish({}, false); return;
    }
    auto &r = m_records[m_family];
    const auto q = quotas[m_family];
    r.checked = m_now();
    if (m_phase == Phase::Verify) {
        r.pending = false; r.remaining = q.weekly.remaining;
        if (m_operation == Operation::Morning || m_operation == Operation::Followup) {
            if (q.weekly.reset <= m_now() || q.session.reset <= m_now() ||
                q.session.reset < r.attempted + 5 * 3600 - 120 || q.session.reset > r.attempted + 5 * 3600 + 120) {
                finish("Ping sent; five-hour reset not confirmed. Check manually", true); return;
            }
            r.reset = q.weekly.reset; r.sessionReset = q.session.reset;
            if (m_operation == Operation::Morning) {
                r.morningReset = q.session.reset;
                if (r.followupEnabled) r.followupStatus = "Waiting for the confirmed morning reset";
            }
            r.lastSuccess = r.attempted;
            r.lastSuccessKind = m_operation == Operation::Morning ? "morning" : "followup";
            // A follow-up's reset is display data, not another scheduled send.
            finish(QString(m_operation == Operation::Morning ? "Morning" : "Follow-up") + " ping completed · reported reset " +
                QDateTime::fromSecsSinceEpoch(q.session.reset, m_zone()).toString("ddd HH:mm"), false); return;
        }
        if (q.weekly.reset <= m_now() || (m_operation == Operation::Automatic && q.weekly.reset <= m_triggerReset + 60)) {
            finish("Ping completed; weekly timer not confirmed. Check manually", true); return;
        }
        r.reset = q.weekly.reset;
        r.sessionReset = q.session.reset;
        r.lastSuccess = r.attempted;
        r.lastSuccessKind = m_operation == Operation::Automatic ? "weekly" : "manual";
        finish("Ping completed; next reported weekly reset recorded", false); return;
    }
    // A read reporting exhausted quota is never permission to use paid credits,
    // even when its countdown has just expired. Wait for actual available quota.
    if (q.weekly.remaining <= 0 || (supportsMorning(m_family) && q.session.remaining <= 0)) {
        finish("Quota still exhausted; no ping sent. Waiting for available quota", false); return;
    }
    if (m_operation == Operation::Morning && !allowMorningPing(q)) return;
    if (m_operation == Operation::Followup && !allowFollowupPing(q)) return;
    if (m_operation == Operation::Automatic) {
        if (q.weekly.remaining < 1 && q.weekly.reset > m_triggerReset + 60) {
            r.reset = q.weekly.reset; r.remaining = q.weekly.remaining; r.pending = false;
            finish("Weekly window already active; ping skipped", false); return;
        }
        if (q.weekly.remaining != 1 || (!r.pending && m_now() < m_triggerReset + 60)) {
            finish("Waiting for a fresh unused weekly window; nothing sent", false); return;
        }
    }
    // A morning/manual ping inside an active weekly window must not claim its
    // future reset and suppress next week's automatic warm-up.
    if (m_operation == Operation::Automatic || (m_triggerReset > 0 && m_triggerReset <= m_now())) r.claimed = m_triggerReset;
    r.attempted = m_now(); r.pending = false;
    r.status = "Sending one agy ping…";
    m_phase = Phase::Ping; // Persist the paid attempt before spawning it.
    if (!save()) { finish("Cannot persist attempt; nothing sent", true); return; }
    // The selected slug is authoritative, including its effort preset. Do not
    // combine a pinned model with a blanket effort override or silently fall back
    // to another model when the provider no longer offers the chosen slug.
    run(Phase::Ping, {"-p", "ping", "--model", m_models[m_family],
        "--sandbox", "--disable-slash-commands", "--output-format", "json", "--print-timeout", "60s"}, true);
}

void AntigravityWarmup::finish(const QString &status, bool pause) {
    ++m_identitySequence;
    m_deadline.stop();
    for (const auto &family : families()) {
        if (!m_family.isEmpty() && m_family != family) continue;
        auto &r = m_records[family];
        // The shared monitor is not a retry for paused or mismatched pools.
        // Retain their original failure/uncertainty reason and consent state.
        if (m_family.isEmpty() && ((!r.enabled && !r.morningEnabled) || r.paused ||
                (state(family)["paused"].toBool() && !canVerifyAccount(family)))) continue;
        if (!status.isEmpty()) {
            if (m_operation == Operation::Morning) r.morningStatus = status;
            else if (m_operation == Operation::Followup) r.followupStatus = status;
            else r.status = status;
            if (pause) r.status = status; // A pool-wide pause must expose its reason on both schedules.
        }
        r.paused |= pause;
    }
    // Only read-only failure retries are delayed. Successful quota observations
    // must not postpone a due weekly ping until the next hourly poll.
    if (!pause && !status.isEmpty() && m_phase != Phase::Verify && m_phase != Phase::Ping)
        m_nextMonitor = m_now() + 300;
    m_phase = Phase::Idle;
    m_work.reset(); m_output.clear(); m_help.clear(); m_profileAccessToken.clear();
    save(); emit changed();
}
