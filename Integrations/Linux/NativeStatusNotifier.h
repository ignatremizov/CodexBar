#pragma once

#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QDBusServiceWatcher>
#include <QObject>

struct TrayPixmap {
    int width = 0;
    int height = 0;
    QByteArray pixels;
};
using TrayPixmaps = QList<TrayPixmap>;
Q_DECLARE_METATYPE(TrayPixmap)
Q_DECLARE_METATYPE(TrayPixmaps)
QDBusArgument &operator<<(QDBusArgument &argument, const TrayPixmap &pixmap);
const QDBusArgument &operator>>(const QDBusArgument &argument, TrayPixmap &pixmap);

// Activation-only SNI, using the same optional host contract as clevo-indicator.
// The standard Qt tray remains the fallback on hosts without that contract.
class NativeStatusNotifier final : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierItem")
    Q_PROPERTY(QString Category READ category CONSTANT)
    Q_PROPERTY(QString Id READ id CONSTANT)
    Q_PROPERTY(QString Title READ title CONSTANT)
    Q_PROPERTY(QString Status READ status)
    Q_PROPERTY(uint WindowId READ windowId CONSTANT)
    Q_PROPERTY(QString IconName READ iconName CONSTANT)
    Q_PROPERTY(QString IconThemePath READ iconThemePath CONSTANT)
    Q_PROPERTY(TrayPixmaps IconPixmap READ emptyPixmaps CONSTANT)
    Q_PROPERTY(QString OverlayIconName READ emptyString CONSTANT)
    Q_PROPERTY(TrayPixmaps OverlayIconPixmap READ emptyPixmaps CONSTANT)
    Q_PROPERTY(QString AttentionIconName READ emptyString CONSTANT)
    Q_PROPERTY(TrayPixmaps AttentionIconPixmap READ emptyPixmaps CONSTANT)
    Q_PROPERTY(QDBusObjectPath Menu READ menuPath CONSTANT)
    Q_PROPERTY(bool ItemIsMenu READ itemIsMenu CONSTANT)
    Q_PROPERTY(bool XClevoShowIcon READ showIcon CONSTANT)
    Q_PROPERTY(bool XClevoPreferActivate READ preferActivate CONSTANT)

public:
    explicit NativeStatusNotifier(QObject *parent = nullptr);
    ~NativeStatusNotifier() override;
    bool start();
    void stop();
    void setEnabled(bool enabled);

    QString category() const { return "ApplicationStatus"; }
    QString id() const { return "codexbar-linux"; }
    QString title() const { return "CodexBar"; }
    QString status() const { return m_enabled ? "Active" : "Passive"; }
    uint windowId() const { return 0; }
    QString iconName() const { return "codexbar"; }
    QString iconThemePath() const;
    QString emptyString() const { return {}; }
    TrayPixmaps emptyPixmaps() const { return {}; }
    QDBusObjectPath menuPath() const { return QDBusObjectPath("/NO_DBUSMENU"); }
    bool itemIsMenu() const { return false; }
    bool showIcon() const { return true; }
    bool preferActivate() const { return true; }
    QString serviceName() const { return m_service; }

public slots:
    Q_SCRIPTABLE void Activate(int x, int y);
    Q_SCRIPTABLE void ContextMenu(int x, int y);
    Q_SCRIPTABLE void SecondaryActivate(int x, int y);

signals:
    void activationRequested(int x, int y);
    Q_SCRIPTABLE void NewStatus(const QString &status);

private:
    void registerWithHost();
    QDBusConnection m_bus;
    QDBusServiceWatcher m_watcher;
    QString m_service;
    bool m_started = false;
    bool m_enabled = false;
};
