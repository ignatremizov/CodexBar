#include "X11PointerObserver.h"

#include <QCursor>
#include <QGuiApplication>
#include <QSocketNotifier>

#ifdef CODEXBAR_X11_POINTER_OBSERVER
#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>
#endif

struct X11PointerObserver::State {
#ifdef CODEXBAR_X11_POINTER_OBSERVER
    Display *display = nullptr;
    int opcode = 0;
    std::unique_ptr<QSocketNotifier> notifier;
    ~State() {
        notifier.reset();
        if (display) XCloseDisplay(display);
    }
#endif
};

X11PointerObserver::X11PointerObserver(QObject *parent) : QObject(parent) {}
X11PointerObserver::~X11PointerObserver() = default;

bool X11PointerObserver::start() {
    if (m_state) return true;
#ifdef CODEXBAR_X11_POINTER_OBSERVER
    if (QGuiApplication::platformName() != "xcb") return false;
    auto state = std::make_unique<State>();
    state->display = XOpenDisplay(nullptr);
    if (!state->display) return false;
    int event = 0, error = 0;
    if (!XQueryExtension(state->display, "XInputExtension", &state->opcode, &event, &error)) return false;

    // XI 2.0 deliberately suspends delivery while another client grabs the
    // pointer (e.g. a screenshot selection overlay). XI 2.1 would report clicks
    // through that grab and dismiss the panel during capture. Use our own
    // connection so this version/selection cannot affect Qt's input handling.
    int major = 2, minor = 0;
    if (XIQueryVersion(state->display, &major, &minor) != Success || major < 2) return false;
    unsigned char bits[XIMaskLen(XI_RawButtonPress)] = {};
    XISetMask(bits, XI_RawButtonPress);
    XIEventMask mask{XIAllMasterDevices, int(sizeof(bits)), bits};
    for (int screen = 0; screen < ScreenCount(state->display); ++screen)
        XISelectEvents(state->display, RootWindow(state->display, screen), &mask, 1);
    XFlush(state->display);

    state->notifier = std::make_unique<QSocketNotifier>(ConnectionNumber(state->display), QSocketNotifier::Read);
    connect(state->notifier.get(), &QSocketNotifier::activated, this, [this] {
        if (!m_state) return;
        bool pressed = false;
        while (XPending(m_state->display)) {
            XEvent event;
            XNextEvent(m_state->display, &event);
            if (event.type != GenericEvent || event.xcookie.extension != m_state->opcode ||
                event.xcookie.evtype != XI_RawButtonPress || !XGetEventData(m_state->display, &event.xcookie)) continue;
            const auto *raw = static_cast<XIRawEvent *>(event.xcookie.data);
            // Wheel steps are buttons 4-7, not an outside-click dismissal.
            pressed = pressed || (raw->detail >= 1 && raw->detail <= 3);
            XFreeEventData(m_state->display, &event.xcookie);
        }
        if (pressed) emit pointerPressed(QCursor::pos());
    });
    m_state = std::move(state);
    return true;
#else
    return false;
#endif
}

void X11PointerObserver::stop() { m_state.reset(); }
