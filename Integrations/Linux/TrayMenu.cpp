#include "TrayMenu.h"
#include "DesktopController.h"

#include <QApplication>
#include <QSet>

namespace {
struct MenuRow {
    QString key, text, kind, target;
    bool enabled = true;
    bool checked = false;
};
}

TrayMenu::TrayMenu(DesktopController &controller) : m_controller(controller) {
    m_sync.setSingleShot(true);
    connect(&m_sync, &QTimer::timeout, this, &TrayMenu::syncNow);
    connect(&controller, &DesktopController::changed, this, &TrayMenu::scheduleSync);
    connect(&controller, &DesktopController::settingsChanged, this, &TrayMenu::scheduleSync);
    connect(&controller, &DesktopController::codexAuthFilesChanged, this, &TrayMenu::scheduleSync);
    connect(this, &QMenu::aboutToShow, this, &TrayMenu::syncNow);
    connect(this, &QMenu::aboutToHide, this, &TrayMenu::scheduleSync);
    syncNow();
}

void TrayMenu::scheduleSync() { if (!m_sync.isActive()) m_sync.start(0); }

void TrayMenu::syncNow() {
    m_sync.stop();
    QList<MenuRow> rows{{"popup", "Open quota popup…", "popup", {}},
        {"dashboard", "Open dashboard…", "dashboard", {}}, {"settings", "Settings…", "settings", {}}};
    const auto settings = m_controller.settings();
    const auto entries = m_controller.usageEntries();
    const auto mode = settings.value("provider").toString();
    const auto configured = settings.value("providerOrder").toStringList();
    bool includesCodex = mode == "codex" || (mode == "custom" && configured.contains("codex"));
    for (const auto &entry : entries) includesCodex = includesCodex || entry.toMap().value("provider") == "codex";
    if (includesCodex) {
        rows.append({"codex-separator", {}, "separator", {}});
        rows.append({"codex-title", "Codex accounts", "header", {}, false});
        for (const auto &value : m_controller.codexAuthFiles()) {
            const auto account = value.toMap();
            const auto file = account.value("file").toString();
            auto summary = account.value("usageSummary").toString();
            if (m_controller.checkingCodexAuthFile(file)) summary = "Checking…" + (summary.isEmpty() ? "" : " · " + summary);
            else if (summary.isEmpty()) summary = "Not checked";
            rows.append({"account:" + file, account.value("label").toString() + " — " + summary,
                "account", file, !m_controller.busy(), account.value("selected").toBool()});
        }
        rows.append({"codex-all", "Check all Codex accounts", "all", {}, !m_controller.busy()});
    }
    QStringList providers = mode == "custom" ? configured : QStringList{};
    for (const auto &value : entries) {
        const auto provider = value.toMap().value("provider").toString();
        if (!providers.contains(provider)) providers.append(provider);
    }
    for (const auto &provider : providers) {
        if (provider == "codex") continue;
        rows.append({provider + ":separator", {}, "separator", {}});
        rows.append({provider + ":title", provider.left(1).toUpper() + provider.mid(1), "header", {}, false});
        int index = 0;
        for (const auto &value : entries) {
            const auto entry = value.toMap();
            if (entry.value("provider").toString() != provider) continue;
            for (const auto &metric : entry.value("windows").toList()) {
                const auto window = metric.toMap();
                if (!window.value("visible", true).toBool()) continue;
                const int left = window.value("remaining").toInt();
                const bool used = settings.value("quotaDisplay") == "used";
                rows.append({provider + ":quota:" + QString::number(index++),
                    QString("%1 — %2% %3").arg(window.value("label").toString()).arg(used ? 100 - left : left)
                        .arg(used ? "used" : "left"), "provider", provider});
            }
            for (const auto &metric : entry.value("metrics").toList()) {
                const auto scalar = metric.toMap();
                if (!scalar.value("visible", true).toBool()) continue;
                rows.append({provider + ":metric:" + entry.value("accountKey").toString() + ":" + scalar.value("key").toString(),
                    scalar.value("label").toString() + " — " + scalar.value("displayValue").toString(), "provider", provider});
                ++index;
            }
        }
        if (index == 0) rows.append({provider + ":state", m_controller.checkingProvider(provider) ? "Checking…" : "Quota unavailable",
            "provider", provider});
    }
    rows.append({"footer", {}, "separator", {}});
    rows.append({"refresh", "Refresh providers", "refresh", {}, !m_controller.busy()});
    rows.append({"quit", "Quit CodexBar", "quit", {}});

    QSet<QString> keys;
    int position = 0;
    for (const auto &row : rows) {
        keys.insert(row.key);
        auto *item = m_items.value(row.key);
        // Avoid changing menu structure under a pointer; apply those rare
        // account/provider additions on the next opening instead.
        if (!item && isVisible()) continue;
        if (!item) {
            item = new QAction(this);
            item->setObjectName(row.key);
            item->setSeparator(row.kind == "separator");
            item->setCheckable(row.kind == "account");
            item->setData(QVariantMap{{"kind", row.kind}, {"target", row.target}});
            connect(item, &QAction::triggered, this, [this, item] {
                const auto data = item->data().toMap();
                const auto kind = data.value("kind").toString();
                if (kind == "popup") emit popupRequested();
                else if (kind == "dashboard") m_controller.showWindow("usage");
                else if (kind == "settings") m_controller.showWindow("settings");
                else if (kind == "account") m_controller.checkCodexAuthFile(data.value("target").toString());
                else if (kind == "all") m_controller.checkAllCodexAuthFiles();
                else if (kind == "provider") m_controller.checkProvider(data.value("target").toString());
                else if (kind == "refresh") m_controller.refresh();
                else if (kind == "quit") QCoreApplication::quit();
            });
            m_items.insert(row.key, item);
        }
        if (!isVisible() && actions().indexOf(item) != position) {
            removeAction(item);
            const auto current = actions();
            insertAction(position < current.size() ? current[position] : nullptr, item);
        }
        if (item->text() != row.text) item->setText(row.text);
        if (item->isEnabled() != row.enabled) item->setEnabled(row.enabled);
        if (item->isChecked() != row.checked) item->setChecked(row.checked);
        ++position;
    }
    if (!isVisible()) {
        for (const auto &key : m_items.keys()) if (!keys.contains(key)) delete m_items.take(key);
    }
}
