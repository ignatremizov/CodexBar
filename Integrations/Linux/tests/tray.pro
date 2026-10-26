QT += core gui widgets qml quick network dbus testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = tst_tray
SOURCES += tst_tray.cpp ../DesktopController.cpp ../CodexWarmup.cpp ../TrayPopup.cpp ../TrayMenu.cpp ../NativeStatusNotifier.cpp ../X11PointerObserver.cpp
SOURCES += ../DesktopUsage.cpp ../UsageSnapshotStore.cpp
SOURCES += ../TrayHostMonitor.cpp
HEADERS += ../TrayHostMonitor.h
SOURCES += ../DesktopAntigravityWarmup.cpp
include(../antigravity-warmup.pri)
HEADERS += ../UsageSnapshotStore.h
HEADERS += ../DesktopController.h ../CodexWarmup.h ../TrayPopup.h ../TrayMenu.h ../NativeStatusNotifier.h ../X11PointerObserver.h
include(../x11-pointer.pri)
RESOURCES += ../desktop.qrc
include(../activity.pri)
include(../user-service.pri)
