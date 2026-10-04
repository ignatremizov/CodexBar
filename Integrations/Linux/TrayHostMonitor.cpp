#include "TrayHostMonitor.h"

#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QFile>
#include <QGuiApplication>

namespace {
using Extensions = QMap<QString, QVariantMap>;
constexpr auto service = "org.gnome.Shell.Extensions";
constexpr auto path = "/org/gnome/Shell/Extensions";

bool hasPopupHost(const Extensions &extensions) {
    for (const auto &info : extensions) {
        if (info.value("state").toInt() != 1) continue;
        const auto root = info.value("path").toString();
        QFile interface(root + "/interfaces-xml/StatusNotifierItem.xml");
        QFile host(root + "/indicatorStatusIcon.js");
        if (interface.open(QIODevice::ReadOnly) && host.open(QIODevice::ReadOnly) &&
            interface.read(65536).contains("XClevoPreferActivate") &&
            host.read(262144).contains("clevoPreferActivate")) return true;
    }
    return false;
}
}

TrayHostMonitor::TrayHostMonitor(QObject *parent)
    : QObject(parent), m_bus(QDBusConnection::sessionBus()), m_watcher(this) {
    qDBusRegisterMetaType<Extensions>();
    m_retry.setSingleShot(true);
    connect(&m_retry, &QTimer::timeout, this, &TrayHostMonitor::probe);
}

void TrayHostMonitor::start() {
    if (m_started) return;
    m_started = true;
    const auto mode = qEnvironmentVariable("CODEXBAR_TRAY_MODE", "auto");
    if (mode == "menu" || QGuiApplication::platformName() != "xcb") return;
#ifndef CODEXBAR_X11_POINTER_OBSERVER
    return;
#endif
    if (mode == "popup") { setSupported(true); return; }
    if (mode != "auto" || !m_bus.isConnected() ||
        !qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains("GNOME", Qt::CaseInsensitive)) return;

    m_watcher.setConnection(m_bus);
    m_watcher.setWatchMode(QDBusServiceWatcher::WatchForOwnerChange);
    for (const auto &name : {service, "org.gnome.Shell", "org.kde.StatusNotifierWatcher",
                           "org.freedesktop.StatusNotifierWatcher"}) m_watcher.addWatchedService(name);
    connect(&m_watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
        [this](const QString &name, const QString &, const QString &owner) {
            if (name == "org.gnome.Shell" && owner.isEmpty()) setSupported(false);
            refresh();
        });
    m_bus.connect(service, path, service, "ExtensionStateChanged", this, SLOT(refresh()));
    m_bus.connect(service, path, service, "ExtensionStatusChanged", this, SLOT(refresh()));
    refresh();
}

void TrayHostMonitor::refresh() {
    ++m_generation;
    m_retries = 0;
    m_retry.start(100); // Coalesce watcher and extension signals from one change.
}

void TrayHostMonitor::probe() {
    // A host change during a pending read is serviced when that read completes.
    if (m_pending) return;
    m_pending = true;
    const auto generation = m_generation;
    const auto request = QDBusMessage::createMethodCall(service, path, service, "ListExtensions");
    auto *call = new QDBusPendingCallWatcher(m_bus.asyncCall(request, 1000), this);
    connect(call, &QDBusPendingCallWatcher::finished, this, [this, generation](QDBusPendingCallWatcher *finished) {
        const QDBusPendingReply<Extensions> reply = *finished;
        finished->deleteLater();
        m_pending = false;
        if (generation != m_generation) { m_retry.start(0); return; }
        // A failed/transient read is not evidence that a working host lost its
        // capability. Only a valid snapshot (or Shell loss) changes the mode.
        if (!reply.isError()) setSupported(hasPopupHost(reply.value()));
        if ((!m_supported || reply.isError()) && m_retries < 5)
            m_retry.start(1000 * (1 << m_retries++));
        // No steady-state polling. Later owner/extension changes rearm probes.
    });
}

void TrayHostMonitor::setSupported(bool supported) {
    if (m_supported == supported) return;
    m_supported = supported;
    emit changed();
}
