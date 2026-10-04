#include "CodexWarmup.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <csignal>
#include <cmath>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
constexpr qint64 graceSeconds = 60;
constexpr qint64 weekSeconds = 7 * 86400;
bool validFile(const QString &file) {
    return QRegularExpression("^auth[^/\\\\\\x{0000}-\\x{001f}]*\\.json$").match(file).hasMatch();
}
qint64 epoch(const QString &iso) {
    const auto date = QDateTime::fromString(iso, Qt::ISODate);
    return date.isValid() ? date.toSecsSinceEpoch() : 0;
}
QVariantMap weekly(const QVariantList &rows) {
    if (rows.size() != 1 || rows.first().toMap().value("provider") != "codex" ||
        rows.first().toMap().value("failed").toBool()) return {};
    for (const auto &value : rows.first().toMap().value("windows").toList()) {
        const auto window = value.toMap();
        if (window.value("windowMinutes").toInt() == 10080 && epoch(window.value("resetsAt").toString()) > 0)
            return window;
    }
    return {};
}
}

CodexWarmup::CodexWarmup(QString home, QString path, QObject *parent, Clock clock)
    : QObject(parent), m_home(QDir(home).absolutePath()), m_path(std::move(path)),
      m_now(clock ? std::move(clock) : Clock([] { return QDateTime::currentSecsSinceEpoch(); })) {
    load();
    m_deadline.setSingleShot(true);
    connect(&m_deadline, &QTimer::timeout, this, [this] { m_ioFailure = true; killChild(); });
    connect(&m_process, &QProcess::readyReadStandardOutput, this, [this] {
        const auto chunk = m_process.readAllStandardOutput();
        m_outputBytes += chunk.size();
        if (m_outputBytes <= 1024 * 1024) m_output.append(chunk);
        else { m_ioFailure = true; killChild(); }
    });
    connect(&m_process, &QProcess::readyReadStandardError, this, [this] {
        // CLI stderr may contain account details. Never store or display it.
        m_outputBytes += m_process.readAllStandardError().size();
        if (m_outputBytes > 1024 * 1024) { m_ioFailure = true; killChild(); }
    });
    connect(&m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        completed(code != 0 || status != QProcess::NormalExit || m_ioFailure);
    });
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) completed(true);
    });
}

CodexWarmup::~CodexWarmup() {
    m_process.disconnect(this);
    killChild();
    m_process.waitForFinished(1000);
}

void CodexWarmup::configure(const QString &codex, const QString &quotaCLI, const QString &model) {
    m_codex = codex; m_quotaCLI = quotaCLI;
    m_model = model.trimmed().isEmpty() ? QString(defaultModel) : model.trimmed();
}

bool CodexWarmup::busy() const { return m_phase != Phase::Idle; }

QString CodexWarmup::identity(const QString &file) const {
    if (!validFile(file)) return {};
    const auto path = QDir(m_home).filePath(file);
    const int fd = ::open(QFile::encodeName(path).constData(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return {};
    struct stat info {};
    if (::fstat(fd, &info) || !S_ISREG(info.st_mode) || info.st_size > 1024 * 1024) { ::close(fd); return {}; }
    QFile input;
    if (!input.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) { ::close(fd); return {}; }
    const auto root = QJsonDocument::fromJson(input.readAll()).object();
    const auto tokens = root.value("tokens").toObject();
    const auto account = tokens.value("account_id").toString();
    if (account.isEmpty() || tokens.value("access_token").toString().isEmpty() ||
        !root.value("OPENAI_API_KEY").toString().isEmpty() ||
        (!root.value("auth_mode").toString().isEmpty() && root.value("auth_mode").toString() != "chatgpt")) return {};
    // Stable across token refreshes; credentials never enter the persisted state.
    return QString::fromLatin1(QCryptographicHash::hash(account.toUtf8(), QCryptographicHash::Sha256).toHex());
}

void CodexWarmup::load() {
    QFile file(m_path);
    if (!file.exists()) return;
    if (QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) { m_blocked = true; return; }
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(file.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject() || document["version"].toInt() != 1 ||
        !document["accounts"].isObject()) { m_blocked = true; return; }
    const auto accounts = document["accounts"].toObject();
    if (accounts.size() > 256) { m_blocked = true; return; }
    for (auto it = accounts.begin(); it != accounts.end(); ++it) {
        if (!validFile(it.key()) || !it.value().isObject()) { m_blocked = true; m_records.clear(); return; }
        const auto r = it.value().toObject();
        bool valid = r["enabled"].isBool() && r["paused"].isBool() && r["inFlight"].isBool() &&
            r["identity"].isString() && r["status"].isString() && r["status"].toString().size() <= 1000;
        for (const auto &key : {"reset", "claimed", "attempted"}) {
            const auto n = r[key].toDouble(-1);
            valid &= r[key].isDouble() && std::isfinite(n) && n >= 0 && n <= 253402300000.0 && std::floor(n) == n;
        }
        if (r["enabled"].toBool()) valid &= QRegularExpression("^[0-9a-f]{64}$").match(r["identity"].toString()).hasMatch();
        const int resetCredits = r["resetCredits"].isDouble() ? r["resetCredits"].toInt(-1) : -1;
        const bool freshResetPending = r["freshResetPending"].isBool() && r["freshResetPending"].toBool();
        valid &= resetCredits >= -1;
        if (!valid) { m_blocked = true; m_records.clear(); return; }
        Record record{r["identity"].toString(), r["enabled"].toBool(), r["paused"].toBool(),
            qint64(r["reset"].toDouble()), qint64(r["claimed"].toDouble()), qint64(r["attempted"].toDouble()),
            resetCredits, freshResetPending, r["status"].toString()};
        if (r["inFlight"].toBool()) { record.paused = true; record.status = "Interrupted attempt; check manually before re-enabling"; }
        m_records.insert(it.key(), record);
    }
}

bool CodexWarmup::save() {
    if (m_blocked) return false;
    QJsonObject accounts;
    for (auto it = m_records.cbegin(); it != m_records.cend(); ++it) {
        const auto &r = it.value();
        accounts[it.key()] = QJsonObject{{"identity", r.identity}, {"enabled", r.enabled}, {"paused", r.paused},
            {"reset", double(r.reset)}, {"claimed", double(r.claimed)}, {"attempted", double(r.attempted)},
            {"resetCredits", r.resetCredits}, {"freshResetPending", r.freshResetPending},
            {"status", r.status}, {"inFlight", busy() && m_file == it.key()}};
    }
    QSaveFile file(m_path);
    const auto encoded = QJsonDocument(QJsonObject{{"version", 1}, {"accounts", accounts}}).toJson();
    if (!QDir().mkpath(QFileInfo(m_path).absolutePath()) || QFileInfo(m_path).isSymLink() ||
        !file.open(QIODevice::WriteOnly)) { m_blocked = true; return false; }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (file.write(encoded) != encoded.size() || !file.commit()) { m_blocked = true; return false; }
    return true;
}

QVariantMap CodexWarmup::state(const QString &file) const {
    const auto r = m_records.value(file);
    return {{"enabled", r.enabled}, {"paused", r.paused}, {"resetAt", r.reset ?
        QDateTime::fromSecsSinceEpoch(r.reset + graceSeconds).toUTC().toString(Qt::ISODate) : QString()},
        {"busy", busy() && m_file == file}, {"status", m_blocked ? "Warm-up state unavailable; no pings will be sent" : r.status}};
}

void CodexWarmup::observe(const QString &file, const QVariantList &rows) {
    if (!m_records.contains(file) || (busy() && file == m_file)) return;
    const auto window = weekly(rows);
    const auto reset = epoch(window.value("resetsAt").toString());
    if (!reset || reset > m_now() + weekSeconds + 3600) return;
    auto &r = m_records[file];
    bool creditsKnown = false;
    const int credits = rows.size() == 1 ? rows.first().toMap().value("resetCredits").toInt(&creditsKnown) : -1;
    const bool redeemedBankedReset = creditsKnown && r.resetCredits >= 0 && credits < r.resetCredits;
    const auto used = window.value("usedPercent", -1).toDouble();
    const bool freshWeeklyWindow = r.enabled && !r.paused && r.reset > m_now() + graceSeconds &&
        reset > r.reset + 3600 && reset >= m_now() + 6 * 86400 && used == 0;
    if (creditsKnown) r.resetCredits = credits;
    if (r.reset == reset) { save(); return; }
    if (freshWeeklyWindow) {
        if (redeemedBankedReset) {
            r.reset = reset;
            r.freshResetPending = false;
            r.status = "Banked reset detected; automatic ping skipped. Next weekly reset scheduled";
        } else {
            // Keep the prior reset as the comparison baseline. The automatic
            // preflight must see a newer, unused weekly window before it sends.
            r.freshResetPending = true;
            r.status = "Fresh weekly reset detected; automatic ping queued";
        }
        save(); emit changed(); return;
    }
    // Some providers expose an unstarted window as now+7d. A read-only refresh
    // racing our due timer must not postpone an already scheduled warm-up.
    const bool dueUnclaimed = r.enabled && !r.paused && r.reset > 0 && r.reset != r.claimed && m_now() >= r.reset;
    if (dueUnclaimed && reset > r.reset && window.value("usedPercent", -1).toDouble() == 0) return;
    r.reset = reset;
    r.freshResetPending = false;
    save();
    emit changed();
}

bool CodexWarmup::setEnabled(const QString &file, bool enabled) {
    if (m_blocked || !validFile(file) || busy()) return false;
    const auto current = identity(file);
    if (enabled && current.isEmpty()) {
        m_records[file].status = "A regular ChatGPT auth file with an account ID is required";
        emit changed(); return false;
    }
    auto &r = m_records[file];
    if (enabled && r.identity != current) r = Record{};
    r.identity = current;
    r.enabled = enabled;
    r.paused = false;
    if (!enabled) r.freshResetPending = false;
    r.status = enabled ? "Auto-ping enabled; waiting for a known weekly reset" : "Auto-ping off";
    const bool ok = save();
    emit changed();
    return ok;
}

bool CodexWarmup::ping(const QString &file) { return start(file, false); }

QStringList CodexWarmup::monitoredFiles() const {
    QStringList result;
    QSet<QString> identities;
    for (auto it = m_records.cbegin(); it != m_records.cend(); ++it) {
        const auto &r = it.value();
        if (!r.enabled || r.paused || r.identity.isEmpty() || identities.contains(r.identity)) continue;
        identities.insert(r.identity);
        result.append(it.key());
    }
    return result;
}

void CodexWarmup::checkDue() {
    if (busy() || m_blocked) return;
    for (auto it = m_records.cbegin(); it != m_records.cend(); ++it) {
        const auto &r = it.value();
        if (r.enabled && !r.paused && r.freshResetPending &&
            (!r.attempted || m_now() - r.attempted >= 86400)) { start(it.key(), true); return; }
        if (r.enabled && !r.paused && r.reset > 0 && r.reset != r.claimed && m_now() >= r.reset + graceSeconds &&
            (!r.attempted || m_now() - r.attempted >= 86400)) { start(it.key(), true); return; }
    }
}

bool CodexWarmup::start(const QString &file, bool automatic) {
    if (busy() || m_blocked || !validFile(file)) return false;
    const auto current = identity(file);
    auto &r = m_records[file];
    if (current.isEmpty() || (automatic && current != r.identity)) {
        r.paused = true; r.status = "Account missing or changed; automatic ping paused"; save(); emit changed(); return false;
    }
    for (const auto &other : std::as_const(m_records)) {
        if (other.identity != current) continue;
        if ((other.attempted && m_now() - other.attempted < (automatic ? 86400 : graceSeconds)) ||
            (automatic && other.claimed == r.reset && r.reset > 0)) {
            if (automatic) r.claimed = r.reset;
            r.status = "This account/reset has already been attempted"; save(); emit changed(); return false;
        }
    }
    if (r.identity != current) r = Record{};
    r.identity = current;
    m_file = file; m_identity = current; m_automatic = automatic; m_reset = r.reset;
    if (automatic) r.freshResetPending = false;
    m_work = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/codexbar-ping-XXXXXX");
    if (!m_work->isValid()) { finish("Cannot create an empty working directory", true); return false; }
    // Package the catalogue with the app, not a source-checkout or user config
    // path. Each attempt owns its copy, alongside (not inside) the empty cwd.
    QFile source(":/ping.models.json");
    if (!source.open(QIODevice::ReadOnly)) { finish("Minimal ping catalogue unavailable; nothing sent", true); return false; }
    const auto catalogue = source.readAll();
    const auto models = QJsonDocument::fromJson(catalogue).object().value("models").toArray();
    if (models.size() != 1 || models.first().toObject().value("slug").toString() != m_model) {
        finish(QString("No minimal catalogue for %1; choose %2. Nothing sent").arg(m_model, defaultModel), true);
        return false;
    }
    m_cataloguePath = m_work->filePath("ping.models.json");
    QFile target(m_cataloguePath);
    if (!QDir(m_work->path()).mkdir("work") || !target.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
        !target.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) || target.write(catalogue) != catalogue.size()) {
        finish("Cannot prepare minimal ping catalogue; nothing sent", true); return false;
    }
    target.close();
    m_phase = Phase::Help;
    // Claim before spawning anything. A crash/timeout must not repeatedly consume quota.
    if (automatic) r.claimed = m_reset;
    r.status = "Checking Codex CLI support…";
    if (!save()) { finish("Cannot persist ping state; nothing sent", true); return false; }
    run(Phase::Help, m_codex, {"exec", "--help"});
    return true;
}

QStringList CodexWarmup::pingArguments(const QString &model, const QString &cataloguePath) {
    // Empty instructions override the model's default coding prompt. Disable the
    // separately injected context too; the only conversation text should be ping.
    // Keep these invocation-local: --ignore-user-config also skips -p profiles.
    QStringList args{"exec", "--ephemeral", "--ignore-user-config", "--skip-git-repo-check",
        "--sandbox", "read-only", "--color", "never", "--json"};
    args << "--model" << (model.trimmed().isEmpty() ? QString(defaultModel) : model.trimmed());
    // JSON string quoting is also valid TOML for these paths, including quotes,
    // backslashes, and spaces; QProcess passes it as one argument, without a shell.
    const auto quotedPath = QJsonDocument(QJsonArray{cataloguePath}).toJson(QJsonDocument::Compact);
    args << "-c" << "model_catalog_json=" + QString::fromUtf8(quotedPath.mid(1, quotedPath.size() - 2));
    for (const auto &setting : {"approval_policy=\"never\"", "forced_login_method=\"chatgpt\"",
            "model_provider=\"openai\"", "cli_auth_credentials_store=\"file\"", "project_doc_max_bytes=0",
            "model_reasoning_effort=\"low\"", "model_verbosity=\"low\"", "history.persistence=\"none\"",
            "web_search=\"disabled\"", "features.shell_tool=false", "features.unified_exec=false",
            "features.plugins=false", "features.hooks=false", "features.apps=false", "features.memories=false",
            "features.multi_agent=false", "features.multi_agent_v2=false", "agents.enabled=false",
            "features.browser_use=false", "features.computer_use=false",
            "features.js_repl=false", "features.code_mode=false", "features.code_mode_host=false", "features.code_mode_only=false",
            "features.view_image=false", "features.sleep_tool=false",
            "features.image_generation=false", "features.skip_host_skill_discovery=true",
            "skills.bundled.enabled=false", "skills.include_instructions=false",
            "tools.update_plan.enabled=false", "tools.experimental_request_user_input.enabled=false",
            "instructions=\"\"", "developer_instructions=\"\"",
            "include_permissions_instructions=false", "include_apps_instructions=false",
            "include_collaboration_mode_instructions=false", "include_environment_context=false"})
        args << "-c" << setting;
    args << "ping";
    return args;
}

void CodexWarmup::run(Phase phase, const QString &program, const QStringList &args) {
    m_phase = phase; m_ioFailure = false; m_output.clear(); m_outputBytes = 0;
    // Whitelist instead of inheriting API-key, provider, profile, and agent env overrides.
    QProcessEnvironment env;
    const auto source = QProcessEnvironment::systemEnvironment();
    for (const auto &key : {"HOME", "PATH", "LANG", "LC_ALL", "TZ", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
            "XDG_STATE_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR", "HTTPS_PROXY", "HTTP_PROXY", "ALL_PROXY",
            "NO_PROXY", "https_proxy", "http_proxy", "all_proxy", "no_proxy", "SSL_CERT_FILE", "SSL_CERT_DIR"})
        if (source.contains(key)) env.insert(key, source.value(key));
    env.insert("CODEX_HOME", m_home);
    env.insert("CODEX_AUTH_FILE", QDir(m_home).filePath(m_file));
    m_process.setProcessEnvironment(env);
    m_process.setWorkingDirectory(m_work->filePath("work"));
    m_process.setChildProcessModifier([] { ::setsid(); });
    m_process.setStandardInputFile(QProcess::nullDevice());
    m_deadline.start(phase == Phase::Ping ? 90000 : 60000);
    m_process.start(program, args);
    emit changed();
}

void CodexWarmup::killChild() {
    if (m_process.state() == QProcess::NotRunning) return;
    if (m_process.processId() > 0) ::kill(-m_process.processId(), SIGKILL);
    m_process.kill();
}

void CodexWarmup::completed(bool failed) {
    if (!busy()) return;
    m_deadline.stop();
    m_output.append(m_process.readAllStandardOutput());
    if (identity(m_file) != m_identity) { finish("Account changed during check; auto-ping paused", true); return; }
    if (failed || m_output.size() > 1024 * 1024) {
        finish(m_phase == Phase::Ping ? "Ping failed/timed out; quota may have been used. No automatic retry" :
            m_phase == Phase::Verify ? "Ping sent; quota verification failed. Check manually" : "Preflight failed; no ping sent", true);
        return;
    }
    auto &r = m_records[m_file];
    const QStringList quotaArgs{"usage", "--provider", "codex", "--source", "oauth", "--format", "json", "--json-only"};
    if (m_phase == Phase::Help) {
        if (!m_output.contains("--ephemeral") || !m_output.contains("--ignore-user-config")) {
            finish("Codex CLI must support --ephemeral and --ignore-user-config; nothing sent", true); return;
        }
        r.status = "Checking account quota…";
        run(Phase::Preflight, m_quotaCLI, quotaArgs); return;
    }
    if (m_phase == Phase::Ping) {
        bool turnCompleted = false, error = false;
        for (const auto &line : m_output.split('\n')) {
            const auto event = QJsonDocument::fromJson(line).object();
            const auto type = event["type"].toString();
            turnCompleted |= type == "turn.completed";
            error |= type == "turn.failed" || type == "error";
        }
        if (!turnCompleted || error) { finish("Ping result uncertain; no automatic retry", true); return; }
        r.status = "Ping completed; verifying quota…";
        run(Phase::Verify, m_quotaCLI, quotaArgs); return;
    }
    const auto document = QJsonDocument::fromJson(m_output);
    const auto array = document.array();
    const auto entry = array.size() == 1 ? array.first().toObject() : QJsonObject{};
    const auto usage = entry["usage"].toObject();
    if (entry["provider"] != "codex" || !entry["error"].isUndefined() || usage.isEmpty()) {
        finish(m_phase == Phase::Verify ? "Ping sent; quota unavailable. Check manually" : "Quota unavailable; no ping sent", true); return;
    }
    qint64 reset = 0;
    double weeklyUsed = -1;
    bool blocked = false;
    bool validWindow = false, malformedWindow = false;
    for (const auto &key : {"primary", "secondary", "tertiary"}) {
        const auto window = usage[key].toObject();
        const auto at = epoch(window["resetsAt"].toString());
        if (!window["usedPercent"].isDouble()) continue;
        const auto used = window["usedPercent"].toDouble();
        if (!std::isfinite(used) || used < 0 || used > 100) { malformedWindow = true; continue; }
        validWindow = true;
        blocked |= used >= 100 && (at == 0 || at > m_now());
        if (window["windowMinutes"].toInt() == 10080) { reset = at; weeklyUsed = used; }
    }
    if (!validWindow || malformedWindow) {
        finish(m_phase == Phase::Verify ? "Ping sent; quota response invalid. Check manually" : "Quota response invalid; no ping sent", true); return;
    }
    emit quotaReceived(m_file, m_output);
    if (m_phase == Phase::Verify) {
        if ((!m_automatic || reset > m_reset) && reset > m_now() && reset <= m_now() + weekSeconds + 3600) {
            r.reset = reset; finish("Ping completed; weekly reset recorded");
        } else finish("Ping completed; timer not confirmed. Check quota before re-enabling", true);
        return;
    }
    if (blocked) { finish("Quota is still exhausted; no ping sent", true); return; }
    if (m_automatic && (reset <= 0 || weeklyUsed < 0 || reset > m_now() + weekSeconds + 3600)) {
        finish("Weekly reset unknown; no automatic ping sent", true); return;
    }
    if (m_automatic && reset > m_reset + graceSeconds && weeklyUsed > 0) {
        r.reset = reset; finish("Weekly window already active; ping skipped"); return;
    }
    // Manual ping also claims the expired reset, preventing an automatic duplicate.
    if (reset > 0 && reset <= m_now()) r.claimed = reset;
    r.attempted = m_now(); r.status = "Sending one ephemeral ping…";
    if (!save()) { finish("Cannot persist attempt; no ping sent", true); return; }
    run(Phase::Ping, m_codex, pingArguments(m_model, m_cataloguePath));
}

void CodexWarmup::finish(const QString &status, bool pause) {
    m_deadline.stop();
    if (!m_file.isEmpty()) {
        auto &r = m_records[m_file]; r.status = status; r.paused |= pause;
    }
    m_phase = Phase::Idle;
    m_work.reset();
    m_cataloguePath.clear();
    save();
    emit changed();
}
