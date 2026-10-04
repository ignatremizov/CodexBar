#pragma once

#include <QHash>
#include <QMenu>
#include <QTimer>

class DesktopController;

// Compatibility menu for stock hosts. Text/state changes never replace actions.
class TrayMenu final : public QMenu {
    Q_OBJECT
public:
    explicit TrayMenu(DesktopController &controller);
public slots:
    void syncNow();
signals:
    void popupRequested();
private:
    void scheduleSync();
    DesktopController &m_controller;
    QHash<QString, QAction *> m_items;
    QTimer m_sync;
};
