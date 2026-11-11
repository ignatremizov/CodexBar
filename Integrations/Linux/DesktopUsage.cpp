#include "DesktopController.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>
#include <algorithm>
#include <csignal>
#include <functional>
#include <unistd.h>

namespace {
using Completion = std::function<void(const QByteArray &, bool)>;
void launch(QProcess *process, QObject *owner, const QStringList &command,
            const QProcessEnvironment &environment, Completion complete) {
    auto output = std::make_shared<QByteArray>();
    auto done = std::make_shared<bool>(false);
    auto failed = std::make_shared<bool>(false);
    auto *timer = new QTimer(process);
    timer->setSingleShot(true);
    const auto kill = [process, failed] {
        *failed = true;
        if (process->processId() > 0) ::kill(-process->processId(), SIGKILL);
        process->kill();
    };
    QObject::connect(timer, &QTimer::timeout, owner, kill);
    QObject::connect(process, &QProcess::readyReadStandardOutput, owner, [process, output, kill] {
        const auto bytes = process->readAllStandardOutput();
        if (output->size() + bytes.size() > 8 * 1024 * 1024) { kill(); return; }
        output->append(bytes);
    });
    QObject::connect(process, &QProcess::readyReadStandardError, owner, [process] { process->readAllStandardError(); });
    const auto finish = [process, output, done, failed, timer, complete](bool error) {
        if (*done) return;
        *done = true;
        timer->stop();
        output->append(process->readAllStandardOutput());
        complete(*output, error || *failed || output->size() > 8 * 1024 * 1024);
        process->deleteLater();
    };
    QObject::connect(process, &QProcess::finished, owner, [finish](int code, QProcess::ExitStatus status) {
        finish(code != 0 || status != QProcess::NormalExit);
    });
    QObject::connect(process, &QProcess::errorOccurred, owner, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish(true);
    });
    process->setProcessEnvironment(environment);
    process->setChildProcessModifier([] { ::setsid(); });
    process->setStandardInputFile(QProcess::nullDevice());
    timer->start(60000);
    process->start(command.first(), command.mid(1));
}
}

QList<DesktopController::UsageTarget> DesktopController::configuredUsageTargets() const {
    const auto mode = m_settings.value("provider").toString();
    const auto providers = mode == "custom" ? m_settings.value("providerOrder").toStringList() :
        mode == "both" ? QStringList{"codex", "claude"} : QStringList{mode};
    QList<UsageTarget> targets;
    for (const auto &provider : providers) {
        const bool includesCodex = QStringList{"codex", "all", "enabled"}.contains(provider);
        targets.append({provider, includesCodex ? selectedCodexAuthFile() : QString()});
    }
    return targets;
}

QString DesktopController::usageBinding(const UsageTarget &target, bool *persistent) const {
    bool bound = false;
    QJsonArray context{target.provider, m_settings.value("source").toString(), m_settings.value("executable").toString()};
    if (target.provider == "codex") {
        const auto path = QDir(codexHomePath()).absoluteFilePath(target.codexAuthFile);
        const auto identity = UsageSnapshotStore::codexIdentity(path);
        bound = !identity.isEmpty();
        context.append(QDir(codexHomePath()).absolutePath());
        // Unknown credentials are session-only and remain distinct by path.
        context.append(bound ? identity : path + ":" + UsageSnapshotStore::digest(UsageSnapshotStore::readRegularFile(path)));
    } else {
        if (!target.codexAuthFile.isEmpty()) {
            const auto path = QDir(codexHomePath()).absoluteFilePath(target.codexAuthFile);
            context.append(path);
            context.append(UsageSnapshotStore::codexIdentity(path));
        }
        context.append(m_settings.value("provider") == "custom" ? 0 : m_settings.value("accountIndex").toInt());
        context.append(m_settings.value("provider") != "custom" && m_settings.value("allAccounts").toBool());
        const auto env = QProcessEnvironment::systemEnvironment();
        for (const auto &name : env.keys()) {
            if (!name.startsWith(target.provider.toUpper() + "_")) continue;
            context.append(name); context.append(UsageSnapshotStore::digest(env.value(name).toUtf8()));
            if (!env.value(name).trimmed().isEmpty() && (name.endsWith("_API_KEY") || name.endsWith("_TOKEN") ||
                name.endsWith("_CREDENTIALS_JSON") || name == "FIREWORKS_KEY")) bound = true;
        }
        const QStringList configs{
            QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/codexbar/config.json",
            QDir::homePath() + "/.codexbar/config.json"};
        for (const auto &path : configs) {
            const auto config = QJsonDocument::fromJson(UsageSnapshotStore::readRegularFile(path)).object();
            for (const auto &item : config["providers"].toArray()) {
                const auto provider = item.toObject();
                if (provider["provider"].toString() != target.provider && provider["id"].toString() != target.provider) continue;
                context.append(UsageSnapshotStore::digest(QJsonDocument(provider).toJson(QJsonDocument::Compact)));
                bound |= !provider["apiKey"].toString().isEmpty();
            }
        }
        if (target.provider == "antigravity") {
            const auto bytes = UsageSnapshotStore::readRegularFile(QDir::homePath() + "/.codexbar/antigravity/oauth_creds.json");
            if (!bytes.isEmpty()) {
                const auto oauth = QJsonDocument::fromJson(bytes).object();
                const auto identity = oauth["email"].toString();
                context.append(UsageSnapshotStore::digest((identity.isEmpty() ? bytes :
                    (identity + "\n" + oauth["project_id"].toString()).toUtf8())));
                bound |= !oauth["access_token"].toString().isEmpty() &&
                    (!identity.isEmpty() || !oauth["refresh_token"].toString().isEmpty());
            }
        }
    }
    if (persistent) *persistent = bound;
    if (!bound) context.append(double(QCoreApplication::applicationPid()));
    return UsageSnapshotStore::digest(QJsonDocument(context).toJson(QJsonDocument::Compact));
}

QVariantList DesktopController::targetRows(const UsageTarget &target) const {
    if (!m_snapshots) return {};
    auto rows = m_snapshots->rows(usageBinding(target), QDateTime::currentMSecsSinceEpoch(),
        qMax(600000, m_settings.value("refreshSeconds").toInt() * 2000));
    for (auto &value : rows) {
        auto row = value.toMap();
        if (row.value("provider").toString().isEmpty()) row["provider"] = target.provider;
        if (target.provider == "codex") {
            row["authFile"] = target.codexAuthFile;
            row["accountLabel"] = codexAuthLabel(target.codexAuthFile);
            row["selected"] = QFileInfo(QDir(codexHomePath()).filePath(selectedCodexAuthFile())).absoluteFilePath() ==
                QFileInfo(QDir(codexHomePath()).filePath(target.codexAuthFile)).absoluteFilePath();
        } else if (!m_settings.value("showIdentity").toBool()) row.remove("accountLabel");
        row["checking"] = target.provider == "codex" ? checkingCodexAuthFile(target.codexAuthFile) : checkingProvider(target.provider);
        for (const auto &field : {"windows", "metrics"}) {
            auto items = row.value(field).toList();
            const auto order = m_settings.value("metricOrder").toStringList();
            for (auto &item : items) {
                auto metric = item.toMap();
                metric["visible"] = metricVisible(row.value("provider").toString(), metric.value("key").toString()) &&
                    !call(m_usageModel, "metricAutoHidden", {row.value("provider").toString(), m_engine.toScriptValue(metric)}).toBool();
                if (QString(field) == "windows") {
                    if (target.provider == "antigravity")
                        metric["displayPercentText"] = call(m_usageModel, "quotaPercentText", {
                            m_engine.toScriptValue(metric), m_settings.value("quotaDisplay").toString()}).toString();
                    metric["paceInfo"] = call(m_usageModel, "pace", {m_engine.toScriptValue(metric),
                        double(QDateTime::currentMSecsSinceEpoch())}).toVariant();
                } else metric["displayValue"] = call(m_usageModel, "metricText", {m_engine.toScriptValue(metric)}).toString();
                item = metric;
            }
            std::stable_sort(items.begin(), items.end(), [&](const QVariant &a, const QVariant &b) {
                const auto rank = [&](const QVariant &v) {
                    const int i = order.indexOf(row.value("provider").toString() + "/" + v.toMap().value("key").toString());
                    return i < 0 ? 10000 : i;
                };
                return rank(a) < rank(b);
            });
            row[field] = items;
        }
        row["freshness"] = call(m_usageModel, "freshness", {m_engine.toScriptValue(row),
            double(QDateTime::currentMSecsSinceEpoch())}).toString();
        row["displayMetrics"] = call(m_usageModel, "orderedMetrics", {m_engine.toScriptValue(row),
            m_engine.toScriptValue(m_settings.value("metricOrder"))}).toVariant();
        value = row;
    }
    return rows;
}

void DesktopController::rebuildEntries() {
    m_entries.clear();
    m_error.clear(); m_updated = 0;
    for (const auto &target : configuredUsageTargets()) {
        if (target.provider == "codex" && m_showAllCodexEntries) {
            for (const auto &account : codexAuthFiles()) m_entries.append(targetRows({"codex", account.toMap().value("file").toString()}));
        } else m_entries.append(targetRows(target));
    }
    for (const auto &value : usageEntries()) {
        const auto row = value.toMap();
        m_updated = qMax(m_updated, row.value("lastSuccessAt").toLongLong());
        if (!row.value("lastError").toString().isEmpty()) m_error = "Some checks failed; last-known values are shown with their age.";
    }
    m_summary = call(m_usageModel, "summary", {m_engine.toScriptValue(m_entries), m_settings.value("quotaDisplay").toString()}).toString();
    emit codexAuthFilesChanged(); emit changed();
}

void DesktopController::refresh() {
    if (warmupBusy()) return;
    m_showAllCodexEntries = false;
    startUsageTargets(configuredUsageTargets());
}

void DesktopController::startUsageTargets(const QList<UsageTarget> &targets) {
    if (warmupBusy()) return;
    for (const auto &target : targets) {
        const bool queued = std::any_of(m_pendingTargets.cbegin(), m_pendingTargets.cend(), [&](const UsageTarget &other) {
            return target.provider == other.provider && target.codexAuthFile == other.codexAuthFile;
        });
        if (!queued && !(target.provider == "codex" ? checkingCodexAuthFile(target.codexAuthFile) : checkingProvider(target.provider)))
            m_pendingTargets.append(target);
    }
    dispatchUsageJobs();
    rebuildEntries();
}

void DesktopController::dispatchUsageJobs() {
    // All seven named sessions can run together, without unbounded provider fanout.
    while (!warmupBusy() && m_usageJobs.size() < 8 && !m_pendingTargets.isEmpty()) startUsageProbe(m_pendingTargets.takeFirst());
}

void DesktopController::startUsageProbe(const UsageTarget &target) {
    auto settings = m_settings;
    settings["provider"] = target.provider;
    if (target.provider == "codex" || m_settings.value("provider") == "custom") {
        settings["accountIndex"] = 0; settings["allAccounts"] = false;
    }
    const auto args = call(m_usageModel, "command", {m_engine.toScriptValue(settings)}).toVariant().toStringList().mid(3);
    if (args.isEmpty()) return;
    const auto binding = usageBinding(target);
    const int generation = m_generation;
    const auto job = binding + ":" + target.codexAuthFile + ":" + QString::number(generation);
    auto *process = new QProcess(this);
    process->setProperty("provider", target.provider);
    process->setProperty("authFile", target.codexAuthFile);
    process->setProperty("generation", generation);
    m_usageJobs.insert(job, process);
    auto environment = QProcessEnvironment::systemEnvironment();
    if (!target.codexAuthFile.isEmpty()) environment.insert("CODEX_AUTH_FILE", target.codexAuthFile);
    launch(process, this, args, environment, [this, target, binding, generation, job](const QByteArray &json, bool failed) {
        m_usageJobs.remove(job);
        if (generation == m_generation && usageBinding(target) == binding) acceptUsage(target, binding, json, failed);
        dispatchUsageJobs();
        rebuildEntries();
    });
}

void DesktopController::acceptUsage(const UsageTarget &target, const QString &binding, const QByteArray &json, bool failed) {
    const auto parsed = call(m_usageModel, "rows", {QString::fromUtf8(json), m_settings.value("showIdentity").toBool(), true});
    auto rows = parsed.toVariant().toList();
    const bool aggregate = QStringList{"all", "enabled"}.contains(target.provider);
    const bool invalid = failed || parsed.isError() || !parsed.isArray() || rows.isEmpty() ||
        std::any_of(rows.cbegin(), rows.cend(), [&](const QVariant &v) {
            const auto row = v.toMap();
            return row.value("failed").toBool() || (!aggregate && row.value("provider").toString() != target.provider);
        });
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (invalid) {
        m_snapshots->failure(binding, "Check failed. Verify provider sign-in or retry.", now);
        m_retryAfter[binding] = now + 60000;
        return;
    }
    bool persistent = false;
    usageBinding(target, &persistent);
    for (auto &value : rows) {
        auto row = value.toMap();
        const auto identity = row.take("identityHint").toString();
        row["accountKey"] = UsageSnapshotStore::digest((binding + "\n" + (identity.isEmpty() || identity == "/" ?
            QString::number(row.value("accountNumber").toInt()) : identity)).toUtf8());
        if (target.provider == "codex") {
            row["accountKey"] = binding;
            row["authFile"] = target.codexAuthFile;
            row["accountLabel"] = codexAuthLabel(target.codexAuthFile);
        }
        value = row;
    }
    m_snapshots->success(binding, rows, now, persistent);
    m_retryAfter.remove(binding);
    if (target.provider == "codex") m_warmup->observe(target.codexAuthFile, rows);
    updateNotifications(targetRows(target));
}

bool DesktopController::checkCodexAuthFile(const QString &fileName) {
    if (m_configBlocked || warmupBusy() || checkingCodexAuthFile(fileName) || !isDiscoveredCodexAuthFile(fileName)) return false;
    auto next = m_settings;
    next["codexAuthFile"] = fileName;
    if (!writeSettingsFile(next)) { emit settingsChanged(); return false; }
    m_settings = next; m_configError.clear(); m_showAllCodexEntries = false;
    emit settingsChanged();
    startUsageTargets({{"codex", fileName}});
    return true;
}

bool DesktopController::checkProvider(const QString &provider) {
    if (warmupBusy() || checkingProvider(provider)) return false;
    if (provider == "codex") return checkCodexAuthFile(selectedCodexAuthFile());
    if (!std::any_of(m_providers.cbegin(), m_providers.cend(), [&](const QVariant &v) {
        return v.toMap().value("provider").toString() == provider;
    })) return false;
    startUsageTargets({{provider, {}}});
    return true;
}

bool DesktopController::checkingCodexAuthFile(const QString &fileName) const {
    const auto path = QDir(codexHomePath()).absoluteFilePath(fileName);
    for (const auto *process : m_usageJobs)
        if (process->property("generation").toInt() == m_generation && process->property("provider") == "codex" &&
            QDir(codexHomePath()).absoluteFilePath(process->property("authFile").toString()) == path) return true;
    for (const auto &target : m_pendingTargets)
        if (target.provider == "codex" && QDir(codexHomePath()).absoluteFilePath(target.codexAuthFile) == path) return true;
    return false;
}

bool DesktopController::checkingProvider(const QString &provider) const {
    for (const auto *process : m_usageJobs)
        if (process->property("generation").toInt() == m_generation && process->property("provider").toString() == provider) return true;
    for (const auto &target : m_pendingTargets) if (target.provider == provider) return true;
    return false;
}

bool DesktopController::checkAllCodexAuthFiles() {
    if (m_configBlocked || warmupBusy()) return false;
    QList<UsageTarget> targets;
    for (const auto &account : codexAuthFiles()) targets.append({"codex", account.toMap().value("file").toString()});
    if (targets.isEmpty()) return false;
    m_showAllCodexEntries = true;
    startUsageTargets(targets);
    return true;
}

void DesktopController::refreshCosts() {
    if (!m_settings.value("showCosts").toBool()) return;
    QStringList providers;
    for (const auto &target : configuredUsageTargets()) {
        if (QStringList{"codex", "claude", "antigravity"}.contains(target.provider)) providers.append(target.provider);
        if (QStringList{"all", "enabled"}.contains(target.provider)) providers = {"codex", "claude", "antigravity"};
    }
    for (const auto &provider : providers) {
        if (m_costJobs.contains(provider)) continue;
        auto *process = new QProcess(this);
        m_costJobs.insert(provider, process);
        const int generation = m_generation;
        const QStringList args{m_settings.value("executable").toString(), "cost", "--provider", provider,
            "--format", "json", "--days", "30", "--breakdown"};
        launch(process, this, args, QProcessEnvironment::systemEnvironment(),
            [this, provider, generation](const QByteArray &json, bool failed) {
            m_costJobs.remove(provider);
            if (generation != m_generation) { emit changed(); return; }
            const auto parsed = call(m_usageModel, "costs", {QString::fromUtf8(json)});
            auto rows = parsed.toVariant().toList();
            failed |= parsed.isError() || !parsed.isArray() || rows.isEmpty() ||
                std::any_of(rows.cbegin(), rows.cend(), [&](const QVariant &v) {
                    return v.toMap().value("provider") != provider || !v.toMap().value("error").toString().isEmpty();
                });
            if (failed) {
                m_costErrors[provider] = "Local history could not be refreshed. Previous data may be stale.";
                for (auto &entry : m_spending) {
                    auto row = entry.toMap();
                    if (row.value("provider") == provider) { row["error"] = m_costErrors[provider]; entry = row; }
                }
            }
            else {
                for (qsizetype i = m_spending.size(); i > 0; --i)
                    if (m_spending[i - 1].toMap().value("provider") == provider) m_spending.removeAt(i - 1);
                m_spending.append(rows);
                m_costUpdated = QDateTime::currentMSecsSinceEpoch(); m_costErrors.remove(provider);
            }
            m_costError = m_costErrors.isEmpty() ? QString() : "Some local history checks failed; last-known data may be stale.";
            emit changed();
        });
    }
    emit changed();
}

bool DesktopController::metricVisible(const QString &provider, const QString &key) const {
    return !m_settings.value("hiddenMetrics").toStringList().contains(provider + "/" + key);
}

bool DesktopController::setMetricVisible(const QString &provider, const QString &key, bool visible) {
    auto hidden = m_settings.value("hiddenMetrics").toStringList();
    hidden.removeAll(provider + "/" + key);
    if (!visible) hidden.append(provider + "/" + key);
    return saveSettings({{"hiddenMetrics", hidden}});
}

bool DesktopController::moveMetric(const QString &provider, const QString &key, int direction) {
    QStringList keys;
    for (const auto &row : usageEntries()) {
        const auto entry = row.toMap();
        if (entry.value("provider") != provider) continue;
        const auto metrics = entry.value("displayMetrics").toList();
        for (const auto &metric : metrics) {
            const auto id = provider + "/" + metric.toMap().value("key").toString();
            if (!keys.contains(id)) keys.append(id);
        }
    }
    const int index = keys.indexOf(provider + "/" + key);
    const int to = index + (direction < 0 ? -1 : 1);
    if (index < 0 || to < 0 || to >= keys.size()) return false;
    keys.swapItemsAt(index, to);
    auto order = m_settings.value("metricOrder").toStringList();
    for (qsizetype i = order.size(); i > 0; --i) if (order[i - 1].startsWith(provider + "/")) order.removeAt(i - 1);
    order.append(keys);
    return saveSettings({{"metricOrder", order}});
}
