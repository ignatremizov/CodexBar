#include "DesktopController.h"
#include "UserService.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QDBusPendingCallWatcher>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>
#include <csignal>
#include <memory>
#include <unistd.h>

namespace {
QJSValue module(QJSEngine &engine, const QString &path, const QString &exports) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) qFatal("Missing bundled model");
    auto result = engine.evaluate("(function(){\n" + QString::fromUtf8(file.readAll()) +
        "\nreturn {" + exports + "};})()", path);
    if (result.isError()) qFatal("Unable to load bundled model");
    return result;
}
void stop(QProcess &process) {
    if (process.state() == QProcess::NotRunning) return;
    const auto pid = process.processId();
    if (pid > 0) ::kill(-pid, SIGKILL);
    process.kill();
    process.waitForFinished(1000);
}
}

DesktopController::DesktopController(const QString &cliOverride, QObject *parent, AntigravityWarmup::AccountLookup accountLookup) : QObject(parent) {
    m_usageModel = module(m_engine, ":/Shared/Usage.js", "rows:rows, costs:costs, command:command, summary:summary, resetText:resetText, pace:pace, freshness:freshness, metricText:metricText, metricAutoHidden:metricAutoHidden, orderedMetrics:orderedMetrics, codexPlanStyle:codexPlanStyle, quotaPercentText:quotaPercentText");
    m_noticeModel = module(m_engine, ":/Shared/Notifications.js", "transition:transition, delivered:delivered, summary:summary");
    m_noticeState = m_engine.newObject();
    loadSettings(cliOverride);
    m_snapshots = std::make_unique<UsageSnapshotStore>(
        QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/codexbar/linux-snapshots.json");
    m_activity = new CodexActivity(codexHomePath(),
        QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + "/codexbar/codex-activity.json", this);
    m_activity->configure(m_settings.value("codexWarmupCLI").toString());
    connect(m_activity, &CodexActivity::changed, this, &DesktopController::changed);
    m_warmup = new CodexWarmup(codexHomePath(), QFileInfo(m_configPath).absolutePath() + "/warmup.json", this);
    m_warmup->configure(m_settings.value("codexWarmupCLI").toString(), m_settings.value("executable").toString(),
        m_settings.value("codexWarmupModel").toString());
    connect(m_warmup, &CodexWarmup::changed, this, [this] {
        if (!warmupBusy()) dispatchUsageJobs();
        emit changed();
    });
    connect(m_warmup, &CodexWarmup::quotaReceived, this, [this](const QString &file, const QByteArray &json) {
        const UsageTarget target{"codex", file};
        acceptUsage(target, usageBinding(target), json, false);
        rebuildEntries();
    });
    m_agyWarmup = new AntigravityWarmup(QDir::homePath(), QFileInfo(m_configPath).absolutePath() + "/antigravity-warmup.json", this,
        {}, {}, {}, std::move(accountLookup));
    m_agyWarmup->configure(m_settings.value("antigravityWarmupCLI").toString(),
        m_settings.value("antigravityWarmupGeminiModel").toString(), m_settings.value("antigravityWarmupThirdPartyModel").toString(),
        m_settings.value("antigravityWarmupArgonModel").toString());
    connect(m_agyWarmup, &AntigravityWarmup::changed, this, [this] {
        if (!warmupBusy()) dispatchUsageJobs();
        emit changed();
    });
    loadProviders();
    connect(&m_poll, &QTimer::timeout, this, [this] {
        auto targets = configuredUsageTargets();
        targets.erase(std::remove_if(targets.begin(), targets.end(), [this](const UsageTarget &target) {
            return m_retryAfter.value(usageBinding(target)) > QDateTime::currentMSecsSinceEpoch();
        }), targets.end());
        startUsageTargets(targets);
    });
    m_poll.start(m_settings.value("refreshSeconds").toInt() * 1000);
    connect(&m_clock, &QTimer::timeout, this, &DesktopController::rebuildEntries);
    connect(&m_clock, &QTimer::timeout, this, [this] {
        if (!m_configBlocked && !warmupBusy()) m_warmup->checkDue();
        if (!m_configBlocked && !busy()) m_agyWarmup->checkDue();
    });
    m_clock.start(30000);
    connect(&m_warmupMonitor, &QTimer::timeout, this, &DesktopController::monitorAutoPingAccounts);
    connect(&m_warmupMonitor, &QTimer::timeout, this, &DesktopController::monitorAntigravityAutoPing);
    m_warmupMonitor.start(60 * 60 * 1000);
    QTimer::singleShot(60000, this, &DesktopController::monitorAutoPingAccounts);
    QTimer::singleShot(60000, this, &DesktopController::monitorAntigravityAutoPing);
    rebuildEntries();
    QTimer::singleShot(0, this, &DesktopController::refresh);
}

DesktopController::~DesktopController() {
    delete m_agyWarmup; m_agyWarmup = nullptr;
    delete m_activity; m_activity = nullptr;
    delete m_warmup; m_warmup = nullptr;
    stop(m_catalog);
    auto processes = m_usageJobs.values();
    processes.append(m_costJobs.values());
    for (auto *process : processes) {
        process->disconnect(this);
        stop(*process);
    }
}

QJSValue DesktopController::call(const QJSValue &model, const QString &function, const QJSValueList &args) const {
    return model.property(function).call(args);
}

QVariantMap DesktopController::codexPlanStyle(const QString &plan) const {
    return call(m_usageModel, "codexPlanStyle", {plan}).toVariant().toMap();
}

bool DesktopController::validate(QVariantMap &values) {
    if (!QRegularExpression("^[a-z0-9-]{1,80}$").match(values.value("provider").toString()).hasMatch()) {
        m_configError = "Enter a provider ID such as codex, claude, both, or enabled."; return false;
    }
    if (!QStringList{"auto", "oauth", "cli", "api", "web"}.contains(values.value("source").toString())) {
        m_configError = "Unsupported provider source."; return false;
    }
    if (values.value("executable").toString().trimmed().isEmpty()) {
        m_configError = "Specify the CodexBar CLI executable."; return false;
    }
    for (const auto &key : {"refreshSeconds", "accountIndex", "notifyThreshold"}) {
        bool ok = false;
        const int number = values.value(key).toInt(&ok);
        const int min = QString(key) == "refreshSeconds" ? 60 : QString(key) == "notifyThreshold" ? 1 : 0;
        const int max = QString(key) == "refreshSeconds" ? 3600 : QString(key) == "notifyThreshold" ? 99 : 999;
        if (!ok || number < min || number > max) { m_configError = QString("Invalid %1.").arg(key); return false; }
        values[key] = number;
    }
    const auto order = values.value("providerOrder").toStringList();
    if (order.size() > 80 || (values.value("provider") == "custom" && order.isEmpty())) {
        m_configError = "Choose at least one provider (maximum 80)."; return false;
    }
    QStringList unique;
    for (const auto &id : order) {
        if (!QRegularExpression("^[a-z0-9-]{1,80}$").match(id).hasMatch() ||
            QStringList{"all", "both", "enabled", "custom"}.contains(id) || unique.contains(id)) {
            m_configError = "The provider list contains an invalid or duplicate ID."; return false;
        }
        unique.append(id);
    }
    values["providerOrder"] = unique;
    if (!QStringList{"remaining", "used"}.contains(values.value("quotaDisplay").toString()) ||
        !QStringList{"countdown", "absolute", "both"}.contains(values.value("resetDisplay").toString()) ||
        !QStringList{"meters", "icon"}.contains(values.value("trayStyle").toString())) {
        m_configError = "Unsupported display preference."; return false;
    }
    for (const auto &key : {"allAccounts", "showIdentity", "showCosts", "showStatus", "notifications", "notifyLow", "notifyPace", "notifyReset", "showTray", "refreshOnOpen", "showPace", "warningColors", "followOmarchyTheme"})
        values[key] = values.value(key).toBool();
    for (const auto &key : {"hiddenMetrics", "metricOrder"}) {
        const auto list = values.value(key).toStringList();
        if (list.size() > 512 || std::any_of(list.cbegin(), list.cend(), [](const QString &s) {
            return s.size() > 240 || s.contains(QRegularExpression("[\\x{0000}-\\x{001f}]"));
        })) { m_configError = "Invalid metric preferences."; return false; }
        values[key] = list;
    }
    const auto authFile = values.value("codexAuthFile").toString().trimmed();
    if (!authFile.isEmpty() && (authFile.contains('/') || authFile.contains('\\') || authFile == "." || authFile == ".." ||
        std::any_of(authFile.begin(), authFile.end(), [](QChar character) {
            return character.category() == QChar::Other_Control;
        }))) {
        m_configError = "Codex auth file must be a filename inside CODEX_HOME."; return false;
    }
    values["codexAuthFile"] = authFile;
    const auto accountOrder = values.value("codexAccountOrder");
    if (accountOrder.typeId() != QMetaType::QStringList && accountOrder.typeId() != QMetaType::QVariantList) {
        m_configError = "Codex account order must be a list of account filenames."; return false;
    }
    const auto orderedFiles = accountOrder.toList();
    if (orderedFiles.size() > 512) { m_configError = "Too many accounts in the Codex account order."; return false; }
    QStringList uniqueFiles;
    for (const auto &value : orderedFiles) {
        const auto name = value.toString();
        if (value.typeId() != QMetaType::QString || name.size() > 255 || !name.startsWith("auth") ||
            !name.endsWith(".json") || name.contains('/') || name.contains('\\') || uniqueFiles.contains(name) ||
            std::any_of(name.cbegin(), name.cend(), [](QChar character) {
                return character.category() == QChar::Other_Control;
            })) {
            m_configError = "Codex account order contains an invalid or duplicate filename."; return false;
        }
        uniqueFiles.append(name);
    }
    values["codexAccountOrder"] = uniqueFiles;
    const auto cli = values.value("codexWarmupCLI").toString().trimmed();
    const auto model = values.value("codexWarmupModel").toString().trimmed();
    if (cli.isEmpty() || cli.size() > 4096 || cli.contains('\n') || cli.contains(QChar(0)) ||
        (!model.isEmpty() && !QRegularExpression("^[a-zA-Z0-9_.-]{1,100}$").match(model).hasMatch())) {
        m_configError = "Enter a Codex executable and a valid warm-up model (or leave model blank)."; return false;
    }
    values["codexWarmupCLI"] = cli;
    values["codexWarmupModel"] = model.isEmpty() ? QString(CodexWarmup::defaultModel) : model;
    const auto agy = values.value("antigravityWarmupCLI").toString().trimmed();
    if (agy.isEmpty() || agy.size() > 4096 || agy.contains('\n') || agy.contains(QChar(0))) {
        m_configError = "Specify the agy executable for Antigravity warm-up."; return false;
    }
    values["antigravityWarmupCLI"] = agy;
    for (const auto &key : {"antigravityWarmupGeminiModel", "antigravityWarmupThirdPartyModel", "antigravityWarmupArgonModel"}) {
        const auto slug = values.value(key).toString().trimmed();
        const auto family = QString(key).contains("Argon") ? QString("gemini-argon") :
            QString(key).contains("Gemini") ? QString("gemini") : QString("third-party");
        if (!AntigravityWarmup::modelMatchesFamily(family, slug)) {
            m_configError = "Specify an explicit model matching the shared Gemini, Gemini 4 Argon, or Claude/GPT pool."; return false;
        }
        values[key] = slug;
    }
    return true;
}

void DesktopController::loadSettings(const QString &cliOverride) {
    m_settings = {{"executable", "codexbar"}, {"provider", "codex"}, {"source", "auto"},
        {"refreshSeconds", 300}, {"accountIndex", 0}, {"notifyThreshold", 10}, {"allAccounts", false},
        {"showIdentity", false}, {"showCosts", true}, {"showStatus", true}, {"notifications", false}, {"showTray", true}, {"refreshOnOpen", false}, {"providerOrder", QStringList{}},
        {"quotaDisplay", "remaining"}, {"resetDisplay", "countdown"}, {"showPace", true},
        {"notifyLow", true}, {"notifyPace", true}, {"notifyReset", true},
        {"hiddenMetrics", QStringList{}}, {"metricOrder", QStringList{}},
        {"warningColors", true}, {"trayStyle", "meters"}, {"followOmarchyTheme", false}, {"codexAuthFile", ""},
        {"codexAccountOrder", QStringList{}},
        {"codexWarmupCLI", "codex"}, {"codexWarmupModel", CodexWarmup::defaultModel},
        {"antigravityWarmupCLI", qEnvironmentVariable("ANTIGRAVITY_CLI_PATH", "agy")},
        {"antigravityWarmupGeminiModel", "gemini-3.8-flash-medium"}, {"antigravityWarmupThirdPartyModel", "claude-sonnet-5-5-low"},
        {"antigravityWarmupArgonModel", "gemini-4-argon-low"}};
    m_configPath = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/codexbar/linux.json";
    QFile file(m_configPath);
    QVariantMap candidate = m_settings;
    if (file.open(QIODevice::ReadOnly)) {
        QJsonParseError parse;
        const auto document = QJsonDocument::fromJson(file.readAll(), &parse);
        if (parse.error != QJsonParseError::NoError || !document.isObject()) {
            m_configBlocked = true;
            m_configError = "Invalid linux.json. Fix or remove it and restart CodexBar before saving.";
        } else {
            const auto loaded = document.object().toVariantMap();
            for (auto it = loaded.begin(); it != loaded.end(); ++it) if (candidate.contains(it.key())) candidate[it.key()] = it.value();
            if (validate(candidate)) m_settings = candidate;
            else m_configBlocked = true;
        }
    }
    if (file.exists() && !file.isOpen()) {
        m_configBlocked = true;
        m_configError = "Cannot read linux.json. Check permissions and restart CodexBar.";
    }
    if (!cliOverride.isEmpty()) m_settings["executable"] = cliOverride;
}

bool DesktopController::saveSettings(const QVariantMap &changes) {
    if (m_configBlocked) { emit settingsChanged(); return false; }
    if (warmupBusy() && (changes.contains("codexWarmupCLI") || changes.contains("codexWarmupModel") || changes.contains("executable") ||
        changes.contains("antigravityWarmupCLI") || changes.contains("antigravityWarmupGeminiModel") || changes.contains("antigravityWarmupThirdPartyModel") || changes.contains("antigravityWarmupArgonModel"))) {
        m_configError = "Wait for the current ping to finish before changing its settings."; emit settingsChanged(); return false;
    }
    QVariantMap next = m_settings;
    for (auto it = changes.begin(); it != changes.end(); ++it) {
        if (!next.contains(it.key())) { m_configError = "Unknown setting: " + it.key(); emit settingsChanged(); return false; }
        next[it.key()] = it.value();
    }
    if (!validate(next)) { emit settingsChanged(); return false; }
    if (!writeSettingsFile(next)) { emit settingsChanged(); return false; }
    bool queryChanged = false;
    for (const auto &key : {"provider", "providerOrder", "source", "executable", "accountIndex", "allAccounts", "showIdentity", "showStatus", "showCosts", "codexAuthFile"})
        queryChanged = queryChanged || next.value(key) != m_settings.value(key);
    m_settings = next; m_configError.clear();
    m_activity->configure(m_settings.value("codexWarmupCLI").toString());
    m_agyWarmup->configure(m_settings.value("antigravityWarmupCLI").toString(),
        m_settings.value("antigravityWarmupGeminiModel").toString(), m_settings.value("antigravityWarmupThirdPartyModel").toString(),
        m_settings.value("antigravityWarmupArgonModel").toString());
    m_warmup->configure(m_settings.value("codexWarmupCLI").toString(), m_settings.value("executable").toString(),
        m_settings.value("codexWarmupModel").toString());
    if (queryChanged) {
        ++m_generation;
        m_pendingTargets.clear();
        m_showAllCodexEntries = false;
        m_spending.clear(); m_costErrors.clear(); m_costError.clear(); m_costUpdated = 0;
    }
    if (changes.contains("notifications")) m_noticeState = m_engine.newObject();
    m_poll.start(m_settings.value("refreshSeconds").toInt() * 1000);
    rebuildEntries();
    emit settingsChanged(); emit changed(); if (queryChanged) refresh();
    return true;
}

bool DesktopController::writeSettingsFile(const QVariantMap &settings) {
    QDir().mkpath(QFileInfo(m_configPath).absolutePath());
    QSaveFile file(m_configPath);
    if (!file.open(QIODevice::WriteOnly)) { m_configError = "Cannot write application settings."; return false; }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    const auto encoded = QJsonDocument::fromVariant(settings).toJson(QJsonDocument::Indented);
    if (file.write(encoded) != encoded.size() || !file.commit()) {
        m_configError = "Cannot save application settings."; return false;
    }
    return true;
}

bool DesktopController::stale() const {
    const auto rows = usageEntries();
    return std::any_of(rows.cbegin(), rows.cend(), [](const QVariant &row) { return row.toMap().value("stale").toBool(); });
}

QString DesktopController::updated() const {
    return m_updated ? QDateTime::fromMSecsSinceEpoch(m_updated).toLocalTime().toString("HH:mm") : QString();
}

QString DesktopController::codexHomePath() const {
    auto path = qEnvironmentVariable("CODEX_HOME").trimmed();
    if (path.isEmpty()) path = QDir::homePath() + "/.codex";
    return QDir::cleanPath(path);
}

QString DesktopController::selectedCodexAuthFile() const {
    auto selected = m_settings.value("codexAuthFile").toString().trimmed();
    if (selected.isEmpty()) {
        const auto inherited = qEnvironmentVariable("CODEX_AUTH_FILE").trimmed();
        if (!inherited.isEmpty()) {
            if (QFileInfo(inherited).isAbsolute()) selected = inherited;
            else if (!inherited.contains('/') && !inherited.contains('\\')) selected = inherited;
        }
    }
    return selected.isEmpty() ? QStringLiteral("auth.json") : selected;
}

QString DesktopController::codexAuthLabel(const QString &fileName) const {
    const auto baseName = QFileInfo(fileName).fileName();
    if (baseName == "auth.json") return "default";
    auto label = baseName;
    if (label.startsWith("auth-")) label.remove(0, 5);
    if (label.endsWith(".json")) label.chop(5);
    return label.isEmpty() ? fileName : label;
}

QString DesktopController::codexAuthUsageSummary(const QString &fileName) const {
    const auto rows = targetRows({"codex", fileName});
    if (rows.isEmpty()) return {};
    const auto windows = rows.first().toMap().value("windows").toList();
    QStringList parts;
    for (const auto &value : windows.mid(0, 3)) {
        const auto window = value.toMap();
        const auto remaining = qBound(0, window.value("remaining").toInt(), 100);
        const auto resetsAt = window.value("resetsAt").toString();
        auto reset = call(m_usageModel, "resetText",
            {resetsAt, double(QDateTime::currentMSecsSinceEpoch()), QStringLiteral("countdown")}).toString();
        if (reset == "Reset time unavailable") reset = "Reset unknown";
        parts.append(QString("%1 · %2% left").arg(reset).arg(remaining));
    }
    return parts.join(" · ");
}

QVariantList DesktopController::codexAuthFiles() const {
    QVariantList result;
    const auto selected = selectedCodexAuthFile();
    QDir directory(codexHomePath());
    const auto entries = directory.entryInfoList({"auth*.json"}, QDir::Files | QDir::Readable, QDir::Name);
    for (const auto &entry : entries) {
        if (entry.isSymLink() || !entry.isFile()) continue;
        const auto name = entry.fileName();
        const bool isSelected = QFileInfo(selected).isAbsolute()
            ? QFileInfo(selected).absoluteFilePath() == entry.absoluteFilePath()
            : name == selected;
        QVariant remaining;
        const auto rows = targetRows({"codex", name});
        if (!rows.isEmpty()) {
            const auto windows = rows.first().toMap().value("windows").toList();
            if (!windows.isEmpty()) remaining = windows.first().toMap().value("remaining");
        }
        result.append(QVariantMap{{"file", name}, {"label", codexAuthLabel(name)}, {"selected", isSelected},
            {"usageSummary", codexAuthUsageSummary(name)}, {"remaining", remaining}});
    }
    const auto order = m_settings.value("codexAccountOrder").toStringList();
    const auto rank = [&](const QVariant &account) {
        const int index = order.indexOf(account.toMap().value("file").toString());
        return index < 0 ? order.size() : index;
    };
    std::stable_sort(result.begin(), result.end(), [&](const QVariant &a, const QVariant &b) {
        return rank(a) < rank(b);
    });
    return result;
}

QVariantList DesktopController::usageEntries() const {
    const auto provider = m_settings.value("provider").toString();
    const bool includesCodex = provider == "codex" ||
        (provider == "custom" && m_settings.value("providerOrder").toStringList().contains("codex"));
    if (!includesCodex) return m_entries;

    QVariantList result;
    const auto accounts = codexAuthFiles();
    if (accounts.isEmpty()) return m_entries;
    for (const auto &value : accounts) {
        const auto account = value.toMap();
        const auto fileName = account.value("file").toString();
        auto rows = targetRows({"codex", fileName});
        if (rows.isEmpty()) {
            result.append(QVariantMap{
                {"provider", "codex"},
                {"accountLabel", account.value("label")},
                {"authFile", fileName},
                {"selected", account.value("selected")},
                {"windows", QVariantList{}},
                {"metrics", QVariantList{}},
                {"details", QVariantList{}},
                {"error", "Not checked yet"},
                {"failed", false},
            });
            continue;
        }
        for (auto &rowValue : rows) {
            auto row = rowValue.toMap();
            row["selected"] = account.value("selected");
            rowValue = row;
            result.append(rowValue);
        }
    }
    if (provider == "custom") {
        for (const auto &entry : m_entries) {
            if (entry.toMap().value("provider").toString() != "codex") result.append(entry);
        }
    }
    return result;
}

bool DesktopController::isDiscoveredCodexAuthFile(const QString &fileName) const {
    for (const auto &entry : codexAuthFiles())
        if (entry.toMap().value("file").toString() == fileName) return true;
    return false;
}

QVariantList DesktopController::codexWarmupAccounts() const {
    auto accounts = codexAuthFiles();
    for (auto &value : accounts) {
        auto account = value.toMap();
        const auto state = m_warmup->state(account.value("file").toString());
        for (auto it = state.cbegin(); it != state.cend(); ++it) account[it.key()] = it.value();
        value = account;
    }
    return accounts;
}

QVariantMap DesktopController::codexWarmupState(const QString &file) const { return m_warmup->state(file); }

bool DesktopController::pingCodexAccount(const QString &file) {
    return !m_configBlocked && !busy() && isDiscoveredCodexAuthFile(file) && m_warmup->ping(file);
}

bool DesktopController::setCodexAutoPing(const QString &file, bool enabled) {
    if (m_configBlocked || busy() || !isDiscoveredCodexAuthFile(file)) return false;
    if (!m_warmup->setEnabled(file, enabled)) return false;
    m_warmup->observe(file, targetRows({"codex", file}));
    return true;
}

void DesktopController::monitorAutoPingAccounts() {
    if (m_configBlocked) return;
    if (warmupBusy()) {
        QTimer::singleShot(60000, this, &DesktopController::monitorAutoPingAccounts);
        return;
    }
    QSet<QString> discovered;
    for (const auto &account : codexAuthFiles()) discovered.insert(account.toMap().value("file").toString());
    QList<UsageTarget> targets;
    for (const auto &file : m_warmup->monitoredFiles())
        if (discovered.contains(file) && !checkingCodexAuthFile(file)) targets.append({"codex", file});
    if (!targets.isEmpty()) startUsageTargets(targets);
}

void DesktopController::updateNotifications(const QVariantList &entries) {
    const auto result = call(m_noticeModel, "transition", {m_noticeState, m_engine.toScriptValue(entries),
        m_settings.value("notifyThreshold").toInt(), m_engine.toScriptValue(QVariantMap{
            {"low", m_settings.value("notifyLow")}, {"pace", m_settings.value("notifyPace")}, {"reset", m_settings.value("notifyReset")}})});
    if (result.isError()) return;
    m_noticeState = result.property("state");
    if (!m_settings.value("notifications").toBool()) return;
    for (const auto &item : result.property("events").toVariant().toList()) {
        const auto event = item.toMap();
        const auto id = event.value("id").toString();
        if (m_pendingNotices.contains(id)) continue;
        m_pendingNotices.insert(id);
        auto message = QDBusMessage::createMethodCall("org.freedesktop.Notifications", "/org/freedesktop/Notifications",
            "org.freedesktop.Notifications", "Notify");
        message.setArguments({"CodexBar", uint(0), "codexbar", "CodexBar · " + event.value("provider").toString(),
            (event.value("accountLabel").toString() + " · " + event.value("message").toString()).toHtmlEscaped(),
            QStringList(), QVariantMap(), 8000});
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, event, id] {
            m_pendingNotices.remove(id);
            if (!watcher->isError() && !watcher->reply().arguments().isEmpty())
                m_noticeState = call(m_noticeModel, "delivered", {m_noticeState, m_engine.toScriptValue(event)});
            watcher->deleteLater();
        });
    }
}

void DesktopController::copySummary() {
    QGuiApplication::clipboard()->setText(call(m_noticeModel, "summary", {m_engine.toScriptValue(usageEntries())}).toString());
}

void DesktopController::showWindow(const QString &page) {
    if (page == "activity") {
        const auto state = m_activity->state(QFileInfo(selectedCodexAuthFile()).fileName());
        if (state.value("lastSuccessAt").toLongLong() <= 0 || state.value("stale").toBool()) refreshAccountActivity();
    }
    if (page == "spending" && QDateTime::currentMSecsSinceEpoch() - m_costUpdated > 300000) refreshCosts();
    if (page == "usage" && m_settings.value("refreshOnOpen").toBool()) refresh();
    emit windowRequested(page);
}

QJsonObject DesktopController::snapshot() const {
    QJsonArray compact;
    for (const auto &entry : m_entries) {
        auto row = entry.toMap();
        QJsonArray windows;
        for (const auto &item : row.value("windows").toList()) {
            auto window = item.toMap();
            const auto remaining = window.value("remaining").toDouble();
            window["displayValue"] = m_settings.value("quotaDisplay") == "used" ? 100 - remaining : remaining;
            window["displaySuffix"] = m_settings.value("quotaDisplay") == "used" ? "used" : "left";
            window["warning"] = m_settings.value("warningColors").toBool() && remaining <= m_settings.value("notifyThreshold").toInt();
            // This model contains no identity; display fields keep adapters consistent with native windows.
            window["resetText"] = call(m_usageModel, "resetText",
                {window.value("resetsAt").toString(), double(QDateTime::currentMSecsSinceEpoch()), m_settings.value("resetDisplay").toString(),
                    window.value("resetDescription").toString()}).toString();
            windows.append(QJsonObject::fromVariantMap(window));
        }
        compact.append(QJsonObject{{"provider", row.value("provider").toString()},
            {"accountKey", row.value("accountKey").toString()},
            {"lastSuccessAt", double(row.value("lastSuccessAt").toLongLong())},
            {"lastAttemptAt", double(row.value("lastAttemptAt").toLongLong())},
            {"stale", row.value("stale").toBool()}, {"restored", row.value("restored").toBool()},
            {"checking", row.value("checking").toBool()},
            {"metrics", QJsonArray::fromVariantList(row.value("metrics").toList())},
            {"windows", windows},
            {"error", row.value("error").toString()}});
    }
    return {{"schemaVersion", 1}, {"pid", QCoreApplication::applicationPid()}, {"summary", m_summary},
        {"entries", compact}, {"quotaDisplay", m_settings.value("quotaDisplay").toString()}, {"busy", busy()}, {"stale", stale()}, {"error", m_error},
        {"updated", updated()}, {"costBusy", costBusy()}, {"costProviders", m_spending.size()}, {"costError", m_costError},
        {"activityBusy", activityBusy()}};
}

bool DesktopController::listen(const QString &socketPath) {
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    QLocalServer::removeServer(socketPath); // Caller holds the exclusive application lock.
    if (!m_server.listen(socketPath)) return false;
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (auto *socket = m_server.nextPendingConnection()) {
            socket->setReadBufferSize(65537);
            auto input = std::make_shared<QByteArray>();
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(3000, socket, [socket] { socket->disconnectFromServer(); });
            connect(socket, &QLocalSocket::readyRead, this, [this, socket, input] {
                input->append(socket->readAll());
                if (input->size() > 65536) { socket->disconnectFromServer(); return; }
                if (!input->contains('\n')) return;
                const auto request = QJsonDocument::fromJson(input->left(input->indexOf('\n'))).object();
                const auto command = request.value("command").toString();
                QJsonObject response{{"ok", true}};
                if (command == "snapshot" || command == "background") response = snapshot();
                else if (command == "autostart") {
                    const auto action = request.value("action").toString();
                    const bool ok = action == "status" || ((action == "enable" || action == "disable") && setLaunchAtLogin(action == "enable"));
                    response = {{"ok", ok}, {"enabled", launchAtLogin()}};
                }
                else if (command == "refresh") { refresh(); refreshCosts(); }
                else if (command == "settings" || command == "usage" || command == "spending" || command == "activity" || command == "popup") showWindow(command);
                else if (command == "configure" && request.value("settings").isObject()) {
                    const bool ok = saveSettings(request.value("settings").toObject().toVariantMap());
                    response = {{"ok", ok}, {"error", m_configError}};
                } else if (command == "quit") QTimer::singleShot(100, qApp, &QCoreApplication::quit);
                else response = {{"ok", false}, {"error", "Unknown command"}};
                socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n');
                socket->disconnectFromServer();
            });
        }
    });
    return true;
}

void DesktopController::loadProviders() {
    for (const auto &id : {"codex", "claude", "cursor", "gemini", "copilot", "antigravity"})
        m_providers.append(QVariantMap{{"provider", id}, {"displayName", QString(id)}});
    auto output = std::make_shared<QByteArray>();
    auto *deadline = new QTimer(&m_catalog);
    deadline->setSingleShot(true);
    connect(deadline, &QTimer::timeout, &m_catalog, [this] { stop(m_catalog); });
    connect(&m_catalog, &QProcess::readyReadStandardOutput, this, [this, output] {
        output->append(m_catalog.readAllStandardOutput());
        if (output->size() > 1024 * 1024) stop(m_catalog);
    });
    connect(&m_catalog, &QProcess::readyReadStandardError, this, [this] { m_catalog.readAllStandardError(); });
    connect(&m_catalog, &QProcess::finished, this, [this, output, deadline](int code, QProcess::ExitStatus status) {
        deadline->stop();
        if (code || status != QProcess::NormalExit || output->size() > 1024 * 1024) return;
        const auto document = QJsonDocument::fromJson(*output);
        if (!document.isArray()) return;
        QVariantList providers;
        for (const auto &item : document.array()) {
            const auto row = item.toObject();
            const auto id = row.value("provider").toString();
            const auto name = row.value("displayName").toString();
            if (QRegularExpression("^[a-z0-9-]{1,80}$").match(id).hasMatch() && !name.isEmpty())
                providers.append(QVariantMap{{"provider", id}, {"displayName", name.left(100)}});
        }
        if (!providers.isEmpty()) { m_providers = providers; emit settingsChanged(); }
    });
    m_catalog.setChildProcessModifier([] { ::setsid(); });
    m_catalog.start(m_settings.value("executable").toString(), {"config", "providers", "--format", "json"});
    deadline->start(10000);
}

bool DesktopController::launchAtLogin() const {
    if (UserService::installed()) return UserService::enabled();
    QFile file(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
        "/autostart/com.steipete.CodexBar.desktop");
    if (!file.open(QIODevice::ReadOnly)) return false;
    return !QString::fromUtf8(file.readAll()).contains(QRegularExpression("(^|\n)Hidden\\s*=\\s*true(\n|$)"));
}

bool DesktopController::setLaunchAtLogin(bool enabled) {
    if (UserService::installed()) {
        const bool ok = UserService::setEnabled(enabled);
        m_configError = ok ? QString() : QString("Cannot update codexbar.service login startup.");
        emit settingsChanged(); return ok;
    }
    const auto path = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
        "/autostart/com.steipete.CodexBar.desktop";
    QDir().mkpath(QFileInfo(path).absolutePath());
    QString executable = QCoreApplication::applicationFilePath();
    if (executable.contains('\n') || executable.contains('\r')) return false;
    executable.replace("%", "%%");
    for (const auto &character : {QString("\\"), QString("\""), QString("`"), QString("$")})
        executable.replace(character, "\\" + character);
    const auto content = QString("[Desktop Entry]\nType=Application\nName=CodexBar\nExec=\"%1\" --background\nIcon=codexbar\nTerminal=false\nHidden=%2\n")
        .arg(executable, enabled ? "false" : "true").toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size() || !file.commit()) {
        m_configError = "Cannot update login startup."; emit settingsChanged(); return false;
    }
    m_configError.clear(); emit settingsChanged(); return true;
}

bool DesktopController::accountAction(const QString &provider, const QString &action) {
    if (!QStringList{"codex", "claude"}.contains(provider) || !QStringList{"login", "logout"}.contains(action)) return false;
    const auto terminal = QStandardPaths::findExecutable("xdg-terminal-exec");
    const auto cli = QStandardPaths::findExecutable(provider);
    if (terminal.isEmpty() || cli.isEmpty()) {
        m_configError = "Install xdg-terminal-exec and the provider CLI to manage sign-in.";
        emit settingsChanged(); return false;
    }
    QStringList arguments{"--hold", "--", cli};
    if (provider == "claude") arguments.append("auth");
    arguments.append(action);
    if (!QProcess::startDetached(terminal, arguments)) {
        m_configError = "Could not open the sign-in terminal."; emit settingsChanged(); return false;
    }
    m_configError.clear(); emit settingsChanged(); return true;
}
