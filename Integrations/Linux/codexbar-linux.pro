QT += core gui widgets quick qml quickcontrols2 network dbus
CONFIG += c++17 console
CONFIG -= app_bundle
TARGET = codexbar-linux
SOURCES += main.cpp DesktopController.cpp CodexWarmup.cpp NativeStatusNotifier.cpp TrayHostMonitor.cpp TrayMenu.cpp TrayPopup.cpp X11PointerObserver.cpp
SOURCES += DesktopUsage.cpp UsageSnapshotStore.cpp
SOURCES += DesktopAntigravityWarmup.cpp
include(antigravity-warmup.pri)
HEADERS += UsageSnapshotStore.h
HEADERS += DesktopController.h CodexWarmup.h NativeStatusNotifier.h TrayHostMonitor.h TrayMenu.h TrayPopup.h X11PointerObserver.h
include(x11-pointer.pri)
include(activity.pri)
include(user-service.pri)
RESOURCES += desktop.qrc
QMAKE_CXXFLAGS += -Wall -Wextra
target.path = $$PREFIX/bin
isEmpty(PREFIX): target.path = /usr/local/bin
INSTALLS += target

DESKTOP_VERSION = $$(CODEXBAR_DESKTOP_VERSION)
isEmpty(DESKTOP_VERSION): DESKTOP_VERSION = 0.1.0
DEFINES += CODEXBAR_DESKTOP_VERSION=\\\"$$DESKTOP_VERSION\\\"
