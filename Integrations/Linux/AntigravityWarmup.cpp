#include "AntigravityWarmup.h"
#include "UsageSnapshotStore.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <cmath>

namespace {
constexpr qint64 week = 7 * 86400;
constexpr qint64 grace = 60;
bool integer(const QJsonValue &v) {
    const double n = v.toDouble(-1);
    return v.isDouble() && std::isfinite(n) && n >= 0 && n <= 253402300000.0 && std::floor(n) == n;
}
}

QStringList AntigravityWarmup::families() { return {"gemini", "gemini-argon", "third-party"}; }

QString AntigravityWarmup::familyLabel(const QString &family) {
    if (family == "gemini") return "Gemini";
    if (family == "gemini-argon") return "Gemini 4 Argon";
    if (family == "third-party") return "Claude/GPT";
    return {};
}

bool AntigravityWarmup::supportsMorning(const QString &family) {
    return family == "gemini" || family == "third-party";
}

bool AntigravityWarmup::modelMatchesFamily(const QString &family, const QString &model) {
    if (!QRegularExpression("^[a-z0-9_.-]{1,100}$").match(model).hasMatch()) return false;
    if (family == "gemini-argon")
        return QRegularExpression("^gemini-4-argon(?:-(?:low|medium|high))?$").match(model).hasMatch();
    if (family == "gemini") return model.startsWith("gemini-") && !model.contains("argon");
    return family == "third-party" && (model.startsWith("claude-") || model.startsWith("gpt-"));
}

QString AntigravityWarmup::familyForWindow(const QString &key) {
    if (key == "antigravity-quota-summary-gemini-argon-wtu-weekly") return "gemini-argon";
    if (key == "antigravity-quota-summary-gemini-weekly" || key == "antigravity-quota-summary-gemini-5h") return "gemini";
    if (key == "antigravity-quota-summary-3p-weekly" || key == "antigravity-quota-summary-3p-5h") return "third-party";
    return {};
}

void AntigravityWarmup::configure(const QString &cli, const QString &gemini, const QString &thirdParty, const QString &argon) {
    if (busy()) return;
    auto executable = cli.trimmed();
    QString legacyDefault;
    if (executable == "agy") {
        legacyDefault = QStandardPaths::findExecutable(executable);
        const auto native = m_home + "/.local/bin/agy";
        // A common ~/bin/agy shim execs $HOME/.local/bin/agy. That cannot
        // survive the private HOME. Prefer the native installation for the
        // default selector, but honor an explicitly configured executable.
        executable = QFileInfo(native).isExecutable() ? native : legacyDefault;
        if (executable.isEmpty()) executable = native;
    }
    m_cli = executable;
    m_models = {{"gemini", gemini}, {"gemini-argon", argon}, {"third-party", thirdParty}};
    if (!legacyDefault.isEmpty() && legacyDefault != m_cli) {
        const auto priorBinding = bindingForExecutable(legacyDefault);
        const auto currentBinding = binding();
        bool changed = false;
        for (auto it = m_records.begin(); it != m_records.end(); ++it) {
            auto &r = it.value();
            // Migrate only the default path resolver, proven against the SAME
            // current auth method/refresh credential. Never reauthorize a new
            // account, explicit executable change, model change, or pause.
            if (!currentBinding.isEmpty() && r.binding == priorBinding && r.model == m_models.value(it.key())) {
                r.binding = currentBinding; changed = true;
            }
        }
        if (changed) save();
    }
}

bool AntigravityWarmup::busy() const { return m_phase != Phase::Idle; }
void AntigravityWarmup::refreshCredentials(bool force) const {
    if (!force && m_credentials.source == "keyring" && m_credentialsAge.isValid() && m_credentialsAge.elapsed() < 30000) return;
    m_credentials = m_readCredentials(m_home);
    m_credentialsAge.restart();
}

QJsonObject AntigravityWarmup::credentials() const {
    refreshCredentials();
    return m_credentials.credentials;
}

QString AntigravityWarmup::binding() const { return bindingForExecutable(m_cli); }

QString AntigravityWarmup::bindingForExecutable(const QString &path) const {
    const auto root = credentials();
    if (root.isEmpty()) return {};
    // Detect credential/context changes. This fingerprint is NOT an account ID:
    // renewals are accepted only after matching the stored Google-verified subject.
    const QJsonArray values{"agy-warmup-v1", m_home, QFileInfo(path).absoluteFilePath(),
        root["auth_method"], root["token"].toObject()["refresh_token"]};
    return UsageSnapshotStore::digest(QJsonDocument(values).toJson(QJsonDocument::Compact));
}

bool AntigravityWarmup::sameBinding() const {
    refreshCredentials(true);
    return !m_binding.isEmpty() && binding() == m_binding;
}

QVariantMap AntigravityWarmup::state(const QString &family) const {
    const auto r = m_records.value(family);
    const auto current = binding();
    const bool credentialMismatch = !r.binding.isEmpty() && current != r.binding;
    const bool modelMismatch = !r.binding.isEmpty() && m_models.value(family) != r.model;
    const bool accountMismatch = !r.accountKey.isEmpty() && current == m_verifiedBinding &&
        r.accountKey != m_verifiedAccount;
    const bool mismatch = credentialMismatch || modelMismatch || accountMismatch;
    const bool verifying = credentialMismatch && canVerifyAccount(family);
    const bool paused = r.paused || mismatch || m_blocked;
    const bool available = !current.isEmpty() && families().contains(family) && !m_blocked && !r.poolMissing;
    const auto at = r.reset > 0 ? QDateTime::fromSecsSinceEpoch(r.reset + grace).toUTC().toString(Qt::ISODate) : QString();
    const auto morning = nextMorning(r);
    const auto followup = followupTarget(r);
    QVariantMap result{{"family", family}, {"label", familyLabel(family)}, {"supportsMorning", supportsMorning(family)},
        {"enabled", r.enabled}, {"paused", paused}, {"available", available}, {"poolMissing", r.poolMissing},
        {"model", m_models.value(family)}, {"busy", busy() && (m_family.isEmpty() || m_family == family)},
        {"resetAt", at}, {"pending", r.pending}, {"checkedAt", double(r.checked * 1000)},
        {"morningEnabled", r.morningEnabled}, {"morningTime", r.morningTime},
        {"morningNextAt", morning.isValid() ? morning.toUTC().toString(Qt::ISODate) : QString()},
        {"morningStatus", r.morningStatus}, {"sessionResetAt", r.sessionReset > 0 ?
            QDateTime::fromSecsSinceEpoch(r.sessionReset).toUTC().toString(Qt::ISODate) : QString()},
        {"followupEnabled", r.followupEnabled}, {"followupStatus", r.followupStatus},
        {"followupNextAt", !paused && followup.isValid() && m_now() < followup.toSecsSinceEpoch() + 600 ?
            followup.toString(Qt::ISODate) : QString()},
        {"status", m_blocked ? "Warm-up state unavailable; no pings will be sent" : current.isEmpty() ?
            m_credentials.error : modelMismatch ? "agy ping model changed; re-enable to confirm" :
            verifying ? (r.status.startsWith("Cannot verify agy account") ? r.status :
                "Sign-in refreshed; verifying the same agy account before resuming") :
            (credentialMismatch || accountMismatch) ? (r.accountKey.isEmpty() ?
                "Sign-in changed; confirm once to upgrade this saved schedule's account guard" :
                "agy account or executable changed; re-enable to confirm") : r.status}};
    addPresentation(result, r);
    if (mismatch) { result["lastPingText"] = QString(); result["lastSuccessAt"] = 0; }
    return result;
}

bool AntigravityWarmup::setEnabled(const QString &family, bool enabled) {
    if (busy() || m_blocked || !families().contains(family)) return false;
    refreshCredentials(true);
    const auto current = binding();
    if (enabled && current.isEmpty()) return false;
    auto &r = m_records[family];
    if (enabled && (r.binding != current || r.model != m_models.value(family))) r = Record{};
    if (enabled) { r.binding = current; r.model = m_models.value(family); r.paused = false; }
    r.enabled = enabled; r.pending = false;
    r.status = enabled ? "Auto-ping on; checking agy weekly quota" : "Auto-ping off";
    const bool ok = save(); emit changed(); return ok;
}

bool AntigravityWarmup::ping(const QString &family) { return start(Operation::Manual, family); }

bool AntigravityWarmup::monitor() {
    bool enabled = false;
    for (const auto &family : families()) {
        const auto s = state(family);
        enabled |= s["enabled"].toBool() && (!s["paused"].toBool() || canVerifyAccount(family));
    }
    return enabled && start(Operation::Monitor, {});
}

void AntigravityWarmup::checkDue() {
    if (busy() || m_blocked) return;
    // Verify rotated credentials read-only, including daily-only schedules.
    // Do not wait until a send deadline or require re-enabling the same account.
    if (m_now() >= m_nextMonitor) {
        for (const auto &family : families()) {
            const auto &r = m_records.value(family);
            if ((r.enabled || r.morningEnabled) && r.binding != binding() && canVerifyAccount(family)) {
                start(Operation::Monitor, {}); return;
            }
        }
    }
    // Daily schedules win a simultaneous weekly deadline: one model request
    // starts both windows, and its verification updates the weekly baseline.
    for (const auto &family : families()) if (checkMorningDue(family)) return;
    for (const auto &family : families()) if (checkFollowupDue(family)) return;
    for (const auto &family : families()) {
        auto &r = m_records[family];
        if (!r.enabled || r.paused || r.poolMissing || !r.reset || r.claimed == r.reset || m_now() < m_nextMonitor) continue;
        if (state(family)["paused"].toBool() && !canVerifyAccount(family)) continue;
        if (r.pending || m_now() >= r.reset + grace) { start(Operation::Automatic, family); return; }
    }
}

void AntigravityWarmup::observe(const QMap<QString, Quota> &quotas, bool separateArgonReported) {
    for (const auto &family : families()) {
        auto &r = m_records[family];
        if (!r.enabled || r.paused || !acceptsAccount(family)) continue;
        // A removed bucket is not a fresh reset or permission to spend from a
        // different pool. Retain opt-in/history, but stop its independent timer.
        if (family == "gemini-argon") r.poolMissing = !separateArgonReported;
        if (!quotas.contains(family)) {
            r.pending = false;
            r.status = r.poolMissing ? "Separate Argon quota no longer reported; no separate ping. Shared Gemini scheduling is unchanged" :
                supportsMorning(family) ? "Weekly or five-hour quota unavailable; no ping scheduled from this check" :
                "Argon weekly quota unavailable; no ping scheduled from this check";
            continue;
        }
        const auto w = quotas[family].weekly;
        const bool due = r.reset > 0 && r.claimed != r.reset && m_now() >= r.reset;
        const bool fresh = r.reset > 0 && r.remaining >= 0 && r.remaining < 1 && w.remaining == 1 &&
            (w.unstarted || w.reset > r.reset + grace);
        r.checked = m_now();
        if ((due || fresh || r.pending) && w.remaining == 1 && r.claimed != r.reset) {
            r.pending = true;
            r.status = "Fresh weekly quota; auto-ping queued";
        } else {
            // Untouched initial windows can slide with wall time. Do not invent
            // a deadline until a consumed window or a manual ping establishes it.
            if (!w.unstarted && (w.remaining < 1 || r.reset > 0)) r.reset = w.reset;
            r.pending = false;
            r.status = w.remaining == 0 ?
                (quotas[family].session.inactive ? "Weekly quota exhausted; five-hour limit inactive" :
                    "Weekly quota exhausted; waiting for reset") :
                r.reset ? "Waiting for weekly reset · hourly quota checks" :
                    "Weekly quota unused; Ping now can start its timer";
        }
        r.remaining = w.remaining;
    }
}

bool AntigravityWarmup::decodeQuota(const QJsonObject &report, QMap<QString, Quota> &quotas, bool &separateArgonReported) const {
    separateArgonReported = false;
    if (report["status"] != "SUCCESS" || report["num_turns"].toDouble(-1) != 0 ||
        report["command"].toObject()["name"] != "usage" || report.contains("error")) return false;
    const auto groups = report["command"].toObject()["data"].toObject()["groups"];
    if (!groups.isArray() || groups.toArray().size() > 16) return false;
    QSet<QString> seen;
    for (const auto &g : groups.toArray()) {
        const auto buckets = g.toObject()["buckets"];
        if (!buckets.isArray() || buckets.toArray().size() > 32) return false;
        for (const auto &b : buckets.toArray()) {
            const auto bucket = b.toObject();
            const auto id = bucket["id"].toString();
            const auto family = familyForWindow("antigravity-quota-summary-" + id);
            if (family.isEmpty()) continue;
            if (family == "gemini-argon") separateArgonReported = true;
            if (seen.contains(id)) return false;
            seen.insert(id);
            if (bucket.contains("disabled")) {
                if (!bucket["disabled"].isBool()) continue;
                if (bucket["disabled"].toBool()) {
                    // Current agy suppresses the five-hour deadline when its
                    // weekly quota is exhausted. This is inactive, NOT unlimited.
                    if (id.endsWith("-5h")) quotas[family].session.inactive = true;
                    continue;
                }
            }
            const auto value = bucket["remaining_fraction"];
            const double fraction = value.toDouble(-1);
            const auto date = QDateTime::fromString(bucket["reset_time"].toString(), Qt::ISODate);
            const qint64 reset = date.toSecsSinceEpoch();
            // agy 1.5.18 uses a real epoch-zero date for an unused window.
            // Missing/malformed dates and non-full epoch windows are NOT this signal.
            const bool unstarted = date.isValid() && reset == 0 && fraction == 1;
            const auto duration = id.endsWith("weekly") ? week : 5 * 3600;
            if (!value.isDouble() || !std::isfinite(fraction) || fraction < 0 || fraction > 1 ||
                !date.isValid() || (!unstarted && reset <= 0) || reset > m_now() + duration + 3600) continue;
            auto &q = quotas[family];
            if (id.endsWith("weekly")) q.weekly = {fraction, reset, unstarted};
            else q.session = {fraction, reset, unstarted};
        }
    }
    for (const auto &key : quotas.keys()) {
        const auto &quota = quotas[key];
        const bool weeklyBlocked = quota.weekly.remaining == 0 && quota.session.inactive;
        if (quota.weekly.remaining < 0 ||
            (supportsMorning(key) && quota.session.remaining < 0 && !weeklyBlocked)) quotas.remove(key);
    }
    return !quotas.isEmpty();
}

void AntigravityWarmup::load() {
    if (!QFileInfo::exists(m_path)) return;
    const auto root = QJsonDocument::fromJson(UsageSnapshotStore::readRegularFile(m_path)).object();
    const auto records = root["families"].toObject();
    if (root["version"].toInt() != 1 || records.size() > families().size() || !root["families"].isObject()) { m_blocked = true; return; }
    for (auto it = records.begin(); it != records.end(); ++it) {
        const auto v = it.value().toObject();
        bool valid = families().contains(it.key()) && v["enabled"].isBool() && v["paused"].isBool() &&
            v["pending"].isBool() && v["inFlight"].isBool() && v["model"].isString() && v["status"].isString() &&
            v["status"].toString().size() <= 512 && v["binding"].isString();
        for (const auto &key : {"reset", "claimed", "attempted", "checked"}) valid &= integer(v[key]);
        const auto n = v["remaining"].toDouble(-2);
        valid &= v["remaining"].isDouble() && std::isfinite(n) && n >= -1 && n <= 1;
        if (v["enabled"].toBool()) valid &= QRegularExpression("^[0-9a-f]{64}$").match(v["binding"].toString()).hasMatch();
        if (!valid) { m_blocked = true; m_records.clear(); return; }
        Record r{v["binding"].toString(), v["model"].toString(), v["status"].toString(),
            v["enabled"].toBool(), v["paused"].toBool(), v["pending"].toBool(),
            qint64(v["reset"].toDouble()), qint64(v["claimed"].toDouble()), qint64(v["attempted"].toDouble()),
            qint64(v["checked"].toDouble()), n};
        if (v.contains("poolMissing") && (!v["poolMissing"].isBool() ||
                (v["poolMissing"].toBool() && it.key() != "gemini-argon"))) {
            m_blocked = true; m_records.clear(); return;
        }
        r.poolMissing = v["poolMissing"].toBool();
        if (v.contains("accountKey")) {
            if (!v["accountKey"].isString() ||
                !QRegularExpression("^[0-9a-f]{64}$").match(v["accountKey"].toString()).hasMatch()) {
                m_blocked = true; m_records.clear(); return;
            }
            r.accountKey = v["accountKey"].toString();
        }
        if (v.contains("lastSuccess")) {
            const auto success = v["lastSuccess"].toObject();
            const auto kind = success["kind"].toString();
            if (!v["lastSuccess"].isObject() || !integer(success["at"]) || success["at"].toDouble() <= 0 ||
                success["at"].toDouble() > r.attempted ||
                !QStringList{"manual", "weekly", "morning", "followup", "verified"}.contains(kind)) {
                m_blocked = true; m_records.clear(); return;
            }
            r.lastSuccess = qint64(success["at"].toDouble()); r.lastSuccessKind = kind;
        } else if (r.status == "Ping completed; next reported weekly reset recorded" &&
                   r.attempted > 0 && r.checked >= r.attempted) {
            // This exact legacy terminal state is written only after quota
            // verification. Its trigger type was not stored; do not guess it.
            r.lastSuccess = r.attempted; r.lastSuccessKind = "verified";
        }
        if (v.contains("morning")) {
            const auto morning = v["morning"].toObject();
            const auto date = morning["handledDate"].toString();
            const auto parsedDate = QDate::fromString(date, Qt::ISODate);
            const auto time = morning["time"].toString();
            if (!v["morning"].isObject() || !morning["enabled"].isBool() ||
                !QRegularExpression("^(?:[01][0-9]|2[0-3]):[0-5][0-9]$").match(time).hasMatch() ||
                !morning["handledDate"].isString() || (!date.isEmpty() &&
                    (!parsedDate.isValid() || parsedDate.toString(Qt::ISODate) != date)) ||
                !morning["status"].isString() || morning["status"].toString().size() > 512 ||
                !integer(morning["sessionReset"]) || (morning["enabled"].toBool() &&
                    !QRegularExpression("^[0-9a-f]{64}$").match(r.binding).hasMatch())) {
                m_blocked = true; m_records.clear(); return;
            }
            r.morningEnabled = morning["enabled"].toBool(); r.morningTime = time;
            r.morningHandledDate = date; r.morningStatus = morning["status"].toString();
            r.sessionReset = qint64(morning["sessionReset"].toDouble());
        }
        if (v.contains("followup")) {
            const auto followup = v["followup"].toObject();
            if (!v["followup"].isObject() || !followup["enabled"].isBool() ||
                !integer(followup["morningReset"]) || !integer(followup["claimedReset"]) ||
                !followup["status"].isString() || followup["status"].toString().size() > 512 ||
                (followup["enabled"].toBool() && !r.morningEnabled) ||
                (followup["morningReset"].toDouble() > 0 && r.morningHandledDate.isEmpty())) {
                m_blocked = true; m_records.clear(); return;
            }
            r.followupEnabled = followup["enabled"].toBool();
            r.morningReset = qint64(followup["morningReset"].toDouble());
            r.followupClaimed = qint64(followup["claimedReset"].toDouble());
            r.followupStatus = followup["status"].toString();
        }
        if (!supportsMorning(it.key()) && (r.morningEnabled || r.followupEnabled)) {
            m_blocked = true; m_records.clear(); return;
        }
        if (v["inFlight"].toBool()) { r.paused = true; r.status = "Interrupted ping; check manually before re-enabling"; }
        m_records[it.key()] = r;
    }
}

bool AntigravityWarmup::save() {
    if (m_blocked) return false;
    QJsonObject records;
    for (auto it = m_records.cbegin(); it != m_records.cend(); ++it) {
        const auto &r = it.value();
        records[it.key()] = QJsonObject{{"binding", r.binding}, {"model", r.model}, {"status", r.status},
            {"enabled", r.enabled}, {"paused", r.paused}, {"pending", r.pending}, {"poolMissing", r.poolMissing}, {"remaining", r.remaining},
            {"reset", double(r.reset)}, {"claimed", double(r.claimed)}, {"attempted", double(r.attempted)},
            {"checked", double(r.checked)}, {"inFlight", m_phase == Phase::Ping && m_family == it.key()},
            {"morning", QJsonObject{{"enabled", r.morningEnabled}, {"time", r.morningTime},
                {"handledDate", r.morningHandledDate}, {"status", r.morningStatus}, {"sessionReset", double(r.sessionReset)}}},
            {"followup", QJsonObject{{"enabled", r.followupEnabled}, {"morningReset", double(r.morningReset)},
                {"claimedReset", double(r.followupClaimed)}, {"status", r.followupStatus}}}};
        if (!r.accountKey.isEmpty()) {
            auto record = records[it.key()].toObject(); record["accountKey"] = r.accountKey; records[it.key()] = record;
        }
        if (r.lastSuccess > 0) {
            auto record = records[it.key()].toObject();
            record["lastSuccess"] = QJsonObject{{"at", double(r.lastSuccess)}, {"kind", r.lastSuccessKind}};
            records[it.key()] = record;
        }
    }
    QSaveFile file(m_path);
    const auto bytes = QJsonDocument(QJsonObject{{"version", 1}, {"families", records}}).toJson();
    if (QFileInfo(m_path).isSymLink() || !QDir().mkpath(QFileInfo(m_path).absolutePath()) ||
        !file.open(QIODevice::WriteOnly) || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
        file.write(bytes) != bytes.size() || !file.commit()) { m_blocked = true; return false; }
    return true;
}
