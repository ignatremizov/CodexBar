#include "DesktopController.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>

QVariantList DesktopController::accountActivity() const {
    QVariantList result;
    for (const auto &value : codexAuthFiles()) {
        const auto account = value.toMap();
        const auto file = account.value("file").toString();
        auto row = m_activity->state(file);
        row["authFile"] = file;
        row["accountLabel"] = account.value("label");
        row["selected"] = account.value("selected");
        row["freshness"] = call(m_usageModel, "freshness", {m_engine.toScriptValue(row),
            double(QDateTime::currentMSecsSinceEpoch())}).toString();
        row["cacheError"] = m_activity->cacheError();
        result.append(row);
    }
    return result;
}

bool DesktopController::checkAccountActivity(const QString &file) {
    return !m_configBlocked && !warmupBusy() && isDiscoveredCodexAuthFile(file) && m_activity->request(file);
}

void DesktopController::checkAllAccountActivity() {
    if (m_configBlocked || warmupBusy()) return;
    for (const auto &account : codexAuthFiles()) checkAccountActivity(account.toMap().value("file").toString());
}

void DesktopController::refreshAccountActivity() {
    const auto file = selectedCodexAuthFile();
    // Do not reinterpret an external absolute selector as a same-named local file.
    if (QFileInfo(file).isAbsolute() && QFileInfo(file).absolutePath() != QDir(codexHomePath()).absolutePath()) return;
    checkAccountActivity(QFileInfo(file).fileName());
}
