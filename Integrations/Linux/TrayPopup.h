#pragma once

#include <QFrame>
#include <QHash>
#include <QTimer>
#include <QElapsedTimer>
#include "X11PointerObserver.h"

class DesktopController;
class QLabel;
class QBoxLayout;
class QScrollArea;
class QPushButton;
class QuotaTile;
class QuotaPanel;

// An app-owned popup, not a DBusMenu. Data updates mutate keyed rows rather than
// replacing the popup, its scroll area, or its controls.
class TrayPopup final : public QFrame {
    Q_OBJECT
public:
    explicit TrayPopup(DesktopController &controller);
    ~TrayPopup() override;
    void toggleAt(const QPoint &anchor);
    static QRect placedGeometry(const QRect &available, const QPoint &anchor, const QSize &desired);

public slots:
    void syncNow();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void scheduleSync();
    void sizeForScreen(const QRect &available);
    DesktopController &m_controller;
    QTimer m_sync;
    QLabel *m_status;
    QScrollArea *m_scroll;
    QWidget *m_content;
    QBoxLayout *m_columns;
    QPushButton *m_refresh;
    QHash<QString, QuotaPanel *> m_panels;
    QHash<QString, QuotaTile *> m_tiles;
    X11PointerObserver m_pointer;
    QElapsedTimer m_outsideDismissed;
    QPoint m_outsidePosition;
};
