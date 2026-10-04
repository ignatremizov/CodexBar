#include "DesktopController.h"
#include "NativeStatusNotifier.h"
#include "TrayHostMonitor.h"
#include "TrayMenu.h"
#include "TrayPopup.h"
#include "UserService.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QLockFile>
#include <QRegularExpression>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <cstdio>
#include <csignal>
#include <memory>
#include <unistd.h>

// Signal handlers cannot call Qt. The event-loop timer requests ordinary Qt
// shutdown so controllers reap their own children and release the IPC lock.
static volatile std::sig_atomic_t stopRequested = 0;
static void handleStopSignal(int) { stopRequested = 1; }

static QByteArray request(const QString &socketPath, const QJsonObject &message) {
    QLocalSocket socket;
    socket.connectToServer(socketPath);
    if (!socket.waitForConnected(500)) return {};
    socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
    if (!socket.waitForBytesWritten(1000)) return {};
    QElapsedTimer deadline; deadline.start();
    QByteArray reply;
    while (deadline.elapsed() < 3000 && reply.size() < 4 * 1024 * 1024) {
        reply += socket.readAll();
        if (reply.contains('\n')) return reply;
        if (!socket.waitForReadyRead(qMax(1, 3000 - int(deadline.elapsed())))) {
            reply += socket.readAll();
            return reply.contains('\n') ? reply : QByteArray();
        }
    }
    return {};
}

static bool ensureUserTrayIconInstalled() {
    const auto dataRoot = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (dataRoot.isEmpty()) return false;
    const auto iconPath = dataRoot + "/icons/hicolor/scalable/apps/codexbar.svg";
    if (!QDir().mkpath(QFileInfo(iconPath).absolutePath())) return false;

    QFile source(":/icon.svg");
    if (!source.open(QIODevice::ReadOnly)) return false;
    const auto contents = source.readAll();
    if (QFile existing(iconPath); existing.open(QIODevice::ReadOnly) && existing.readAll() == contents) return true;

    QSaveFile target(iconPath);
    if (!target.open(QIODevice::WriteOnly)) return false;
    if (target.write(contents) != contents.size() || !target.commit()) return false;
    QFile::setPermissions(iconPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
        QFileDevice::ReadGroup | QFileDevice::ReadOther);
    return true;
}

int main(int argc, char **argv) {
    // IPC clients do not load a GUI platform plugin or instantiate a second backend.
    auto application = std::make_unique<QCoreApplication>(argc, argv);
    QCoreApplication::setApplicationName("codexbar-linux");
    QCoreApplication::setApplicationVersion(QStringLiteral(CODEXBAR_DESKTOP_VERSION));
    QCommandLineParser parser;
    parser.setApplicationDescription("CodexBar desktop for Linux · Qt windows and optional tray");
    parser.addHelpOption(); parser.addVersionOption();
    for (const auto &name : {"snapshot", "refresh", "settings", "spending", "activity", "usage", "popup", "quit", "background", "no-tray"})
        parser.addOption(QCommandLineOption(name, QString("%1 the running desktop app").arg(name)));
    parser.addOption(QCommandLineOption("autostart", "Set login startup: enable, disable, status", "action"));
    parser.addOption(QCommandLineOption("configure", "Update desktop settings through local IPC", "json"));
    parser.addOption(QCommandLineOption("cli", "CodexBar CLI executable for a new instance", "path"));
    parser.addOption(QCommandLineOption("service", "Run the service-owned background instance"));
    parser.process(*application);
    QString command = "usage";
    for (const auto &name : {"background", "usage", "popup", "settings", "spending", "activity", "refresh", "snapshot", "quit", "configure", "autostart"})
        if (parser.isSet(name)) command = name;
    const bool clientOnly = QStringList{"snapshot", "refresh", "quit", "configure", "autostart"}.contains(command);
    const bool noTray = parser.isSet("no-tray");
    const bool service = parser.isSet("service");
    if (service && command != "background") {
        std::fputs("--service requires --background\n", stderr); return 2;
    }
    const auto cli = parser.value("cli");
    QJsonObject message{{"command", command}};
    if (command == "autostart") message["action"] = parser.value("autostart");
    if (command == "configure") {
        QJsonParseError error;
        const auto document = QJsonDocument::fromJson(parser.value("configure").toUtf8(), &error);
        if (error.error != QJsonParseError::NoError || !document.isObject()) {
            std::fputs("--configure requires a JSON object\n", stderr); return 2;
        }
        message["settings"] = document.object();
    }
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty()) runtime = QDir::tempPath() + "/codexbar-" + QString::number(getuid());
    runtime += "/codexbar-linux";
    if (!QDir().mkpath(runtime) || QFileInfo(runtime).ownerId() != getuid() || QFileInfo(runtime).isSymLink()) {
        std::fputs("Cannot create a private runtime directory\n", stderr); return 1;
    }
    QFile::setPermissions(runtime, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
    const auto socketPath = runtime + "/desktop.sock";
    auto reply = request(socketPath, message);
    if (!reply.isEmpty()) {
        if (service) {
            std::fputs("An unmanaged CodexBar instance is already running; stop it before starting the service\n", stderr);
            return 1;
        }
        std::fwrite(reply.constData(), 1, reply.size(), stdout);
        return QJsonDocument::fromJson(reply).object().value("ok").toBool(true) ? 0 : 1;
    }
    if (clientOnly) { std::fputs("CodexBar desktop is not running\n", stderr); return 1; }
    if (!service && UserService::installed()) {
        // Application-launcher actions start the service when necessary, then
        // forward their original UI request. Never leave an unmanaged instance.
        if (!UserService::start()) {
            std::fputs("Cannot start codexbar.service; check systemctl --user status codexbar.service\n", stderr);
            return 1;
        }
        for (int attempt = 0; attempt < 30 && reply.isEmpty(); ++attempt) {
            reply = request(socketPath, message);
            if (reply.isEmpty()) usleep(100000);
        }
        if (reply.isEmpty()) { std::fputs("codexbar.service did not become ready\n", stderr); return 1; }
        std::fwrite(reply.constData(), 1, reply.size(), stdout);
        return QJsonDocument::fromJson(reply).object().value("ok").toBool(true) ? 0 : 1;
    }
    QLockFile lock(runtime + "/desktop.lock");
    if (!lock.tryLock(0)) {
        // Another launch may still be loading QML. Never remove its live socket.
        for (int attempt = 0; attempt < 10 && reply.isEmpty(); ++attempt) {
            usleep(100000); reply = request(socketPath, message);
        }
        if (reply.isEmpty()) { std::fputs("CodexBar is already starting; retry shortly\n", stderr); return 1; }
        if (service) { std::fputs("Another CodexBar process acquired the application lock\n", stderr); return 1; }
        return 0;
    }
    application.reset();
    QApplication app(argc, argv);
    app.setApplicationName("codexbar-linux");
    app.setApplicationDisplayName("CodexBar");
    app.setDesktopFileName("com.steipete.CodexBar");
    app.setQuitOnLastWindowClosed(false);
    std::signal(SIGTERM, handleStopSignal);
    std::signal(SIGINT, handleStopSignal);
    QTimer stopTimer;
    QObject::connect(&stopTimer, &QTimer::timeout, &app, [&] { if (stopRequested) app.quit(); });
    stopTimer.start(100);
    app.setWindowIcon(QIcon(":/icon.svg"));
    QQuickStyle::setStyle("Fusion");
    const bool namedTrayIconAvailable = ensureUserTrayIconInstalled();
    DesktopController controller(cli);
    if (!controller.listen(socketPath)) { std::fputs("Cannot start local IPC\n", stderr); return 1; }
    QPalette systemPalette = app.palette();
    bool themeApplied = false;
    auto updateTheme = [&] {
        if (!themeApplied) systemPalette = app.palette();
        QPalette palette = systemPalette;
        themeApplied = false;
        if (controller.settings().value("followOmarchyTheme").toBool()) {
            const auto state = qEnvironmentVariable("XDG_STATE_HOME", QDir::homePath() + "/.local/state");
            QFile file(state + "/omarchy/current/theme/colors.toml");
            if (file.open(QIODevice::ReadOnly) && file.size() <= 65536) {
                const auto text = QString::fromUtf8(file.readAll());
                QMap<QString, QColor> colors;
                const QRegularExpression pattern("^([a-z_]+)\\s*=\\s*[\"'](#[0-9a-fA-F]{6})[\"']", QRegularExpression::MultilineOption);
                auto matches = pattern.globalMatch(text);
                while (matches.hasNext()) { const auto match = matches.next(); colors[match.captured(1)] = QColor(match.captured(2)); }
                if (colors.contains("background") && colors.contains("foreground") && colors.contains("accent")) {
                    themeApplied = true;
                    const auto background = colors["background"], foreground = colors["foreground"];
                    for (const auto role : {QPalette::Window, QPalette::Base, QPalette::Button, QPalette::ToolTipBase}) palette.setColor(role, background);
                    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText}) palette.setColor(role, foreground);
                    palette.setColor(QPalette::AlternateBase, colors.value("lighter_background", background.lighter(120)));
                    palette.setColor(QPalette::Highlight, colors["accent"]);
                    palette.setColor(QPalette::HighlightedText, background);
                    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
                        palette.setColor(QPalette::Disabled, role, colors.value("dark_foreground", foreground.darker(150)));
                }
            }
        }
        if (app.palette() != palette) app.setPalette(palette);
    };
    QTimer themeTimer;
    QObject::connect(&themeTimer, &QTimer::timeout, &app, updateTheme);
    QObject::connect(&controller, &DesktopController::settingsChanged, &app, updateTheme);
    themeTimer.start(10000); updateTheme();
    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::quit, &app, &QCoreApplication::quit);
    engine.rootContext()->setContextProperty("desktop", &controller);
    engine.load(QUrl("qrc:/qml/Main.qml"));
    if (engine.rootObjects().isEmpty()) return 1;
    const auto trayIcon = namedTrayIconAvailable ? QIcon::fromTheme("codexbar", QIcon(":/icon.svg")) : QIcon(":/icon.svg");
    TrayPopup popup(controller);
    NativeStatusNotifier nativeTray;
    TrayHostMonitor trayHost;
    bool popupTray = false;
    TrayMenu menu(controller);
    QSystemTrayIcon tray(trayIcon);
    tray.setContextMenu(&menu);
    QObject::connect(&nativeTray, &NativeStatusNotifier::activationRequested, &popup,
        [&popup](int, int) {
            // The pointer from Qt is in device-independent screen coordinates;
            // shell-provided SNI coordinates can be physical on scaled X11.
            popup.toggleAt(QCursor::pos());
        }, Qt::QueuedConnection);
    QObject::connect(&menu, &TrayMenu::popupRequested, &popup,
        [&popup] { popup.toggleAt(QCursor::pos()); }, Qt::QueuedConnection);
    QObject::connect(&controller, &DesktopController::windowRequested, &popup, [&popup](const QString &page) {
        if (page == "popup") popup.toggleAt(QCursor::pos());
    });
    QObject::connect(&tray, &QSystemTrayIcon::activated, &controller, [&controller](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick) controller.showWindow("usage");
    });
    bool trayWasEnabled = false;
    auto updateTray = [&] {
        const bool show = !noTray && controller.settings().value("showTray").toBool();
        const bool wantPopup = show && trayHost.supportsPopup();
        if (wantPopup && !popupTray) {
            // Remove the fallback registration before publishing the native
            // item, so a late host never creates two CodexBar indicators.
            tray.hide();
            menu.close();
            popupTray = nativeTray.start();
        } else if (!wantPopup && popupTray) {
            nativeTray.stop();
            popupTray = false;
            popup.hide();
        }
        nativeTray.setEnabled(show && popupTray);
        if (tray.isVisible() != (show && !popupTray)) tray.setVisible(show && !popupTray);
        if (!show && trayWasEnabled) popup.hide();
        trayWasEnabled = show;
        if (!popupTray) {
            const auto tooltip = "CodexBar · " + (controller.summary().isEmpty() ? "Usage unavailable" : controller.summary()) +
                " · " + controller.settings().value("quotaDisplay").toString() + (controller.stale() ? " · out of date" : "");
            if (tray.toolTip() != tooltip) tray.setToolTip(tooltip);
        }
        // The named icon and the SNI registration never change on quota updates.
    };
    QObject::connect(&controller, &DesktopController::changed, &tray, updateTray);
    QObject::connect(&controller, &DesktopController::settingsChanged, &tray, updateTray);
    QObject::connect(&trayHost, &TrayHostMonitor::changed, &tray, updateTray);
    if (!noTray) trayHost.start();
    updateTray();
    if (command != "background") QTimer::singleShot(0, &controller, [&] { controller.showWindow(command); });
    return app.exec();
}
