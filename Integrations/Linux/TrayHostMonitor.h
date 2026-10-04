#pragma once

#include <QDBusConnection>
#include <QDBusServiceWatcher>
#include <QObject>
#include <QTimer>

// Graphical-session services can start before GNOME has enabled extensions.
// Host availability is runtime state, not a one-time launch decision.
class TrayHostMonitor final : public QObject {
    Q_OBJECT
public:
    explicit TrayHostMonitor(QObject *parent = nullptr);
    void start();
    bool supportsPopup() const { return m_supported; }

signals:
    void changed();

private slots:
    void refresh();
    void probe();

private:
    void setSupported(bool supported);
    QDBusConnection m_bus;
    QDBusServiceWatcher m_watcher;
    QTimer m_retry;
    quint64 m_generation = 0;
    int m_retries = 0;
    bool m_started = false, m_supported = false, m_pending = false;
};
