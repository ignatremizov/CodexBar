#include "NativeStatusNotifier.h"

#include <QCoreApplication>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCall>
#include <QStandardPaths>

QDBusArgument &operator<<(QDBusArgument &argument, const TrayPixmap &pixmap) {
    argument.beginStructure();
    argument << pixmap.width << pixmap.height << pixmap.pixels;
    argument.endStructure();
    return argument;
}

const QDBusArgument &operator>>(const QDBusArgument &argument, TrayPixmap &pixmap) {
    argument.beginStructure();
    argument >> pixmap.width >> pixmap.height >> pixmap.pixels;
    argument.endStructure();
    return argument;
}

NativeStatusNotifier::NativeStatusNotifier(QObject *parent)
    : QObject(parent), m_bus(QDBusConnection::sessionBus()),
      m_watcher(this), m_service(QString("org.kde.StatusNotifierItem-%1-1").arg(QCoreApplication::applicationPid())) {
    qDBusRegisterMetaType<TrayPixmap>();
    qDBusRegisterMetaType<TrayPixmaps>();
    m_watcher.setConnection(m_bus);
    m_watcher.setWatchMode(QDBusServiceWatcher::WatchForOwnerChange);
    m_watcher.addWatchedService("org.kde.StatusNotifierWatcher");
    m_watcher.addWatchedService("org.freedesktop.StatusNotifierWatcher");
    connect(&m_watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
        [this](const QString &, const QString &, const QString &owner) {
            if (m_started && !owner.isEmpty()) registerWithHost();
        });
}

NativeStatusNotifier::~NativeStatusNotifier() {
    stop();
}

void NativeStatusNotifier::stop() {
    if (!m_started) return;
    setEnabled(false);
    m_bus.unregisterObject("/StatusNotifierItem");
    m_bus.unregisterService(m_service);
    m_started = false;
}

bool NativeStatusNotifier::start() {
    if (m_started) return true;
    if (!m_bus.isConnected() || !m_bus.registerService(m_service)) return false;
    if (!m_bus.registerObject("/StatusNotifierItem", this,
            QDBusConnection::ExportAllProperties | QDBusConnection::ExportScriptableSlots | QDBusConnection::ExportScriptableSignals)) {
        m_bus.unregisterService(m_service);
        return false;
    }
    m_started = true;
    registerWithHost();
    return true;
}

QString NativeStatusNotifier::iconThemePath() const {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/icons/hicolor/scalable/apps";
}

void NativeStatusNotifier::registerWithHost() {
    // Prefer KDE's name; many hosts own both names and must not receive two items.
    for (const auto &service : {"org.kde.StatusNotifierWatcher", "org.freedesktop.StatusNotifierWatcher"}) {
        if (!m_bus.interface()->isServiceRegistered(service)) continue;
        auto message = QDBusMessage::createMethodCall(service, "/StatusNotifierWatcher", service, "RegisterStatusNotifierItem");
        message << m_service;
        m_bus.asyncCall(message);
        return;
    }
}

void NativeStatusNotifier::setEnabled(bool enabled) {
    if (m_enabled == enabled) return;
    m_enabled = enabled;
    if (!m_started) return;
    auto message = QDBusMessage::createSignal("/StatusNotifierItem", "org.freedesktop.DBus.Properties", "PropertiesChanged");
    message << QString("org.kde.StatusNotifierItem") << QVariantMap{{"Status", status()}} << QStringList{};
    m_bus.send(message);
    emit NewStatus(status());
}

void NativeStatusNotifier::Activate(int x, int y) { emit activationRequested(x, y); }
void NativeStatusNotifier::ContextMenu(int x, int y) { emit activationRequested(x, y); }
void NativeStatusNotifier::SecondaryActivate(int x, int y) { emit activationRequested(x, y); }
