#include "UserService.h"

#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace {
bool control(const QStringList &arguments) {
    QProcess process;
    process.start("systemctl", QStringList{"--user"} + arguments);
    if (!process.waitForStarted(1000)) return false;
    if (!process.waitForFinished(10000)) {
        process.kill(); process.waitForFinished(1000); return false;
    }
    return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}
}

bool UserService::installed() {
    return QFileInfo::exists(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) +
        "/systemd/user/codexbar.service");
}

bool UserService::enabled() { return control({"is-enabled", "--quiet", "codexbar.service"}); }
bool UserService::setEnabled(bool enabled) {
    // Changing login startup must not stop the current app or create an XDG
    // autostart process alongside the service.
    return control({enabled ? "enable" : "disable", "codexbar.service"});
}
bool UserService::start() { return control({"start", "codexbar.service"}); }
