#pragma once

#include <QObject>
#include <QPoint>
#include <memory>

// Observe outside clicks without owning either input device. The connection is
// scoped to the visible panel and never selects keyboard or motion events.
class X11PointerObserver final : public QObject {
    Q_OBJECT
public:
    explicit X11PointerObserver(QObject *parent = nullptr);
    ~X11PointerObserver() override;
    bool start();
    void stop();

signals:
    void pointerPressed(const QPoint &position);

private:
    struct State;
    std::unique_ptr<State> m_state;
};
