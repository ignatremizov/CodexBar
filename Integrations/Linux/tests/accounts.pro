QT += core gui qml network dbus testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = tst_accounts
SOURCES += tst_accounts.cpp ../DesktopController.cpp ../CodexWarmup.cpp
SOURCES += ../DesktopUsage.cpp ../UsageSnapshotStore.cpp
SOURCES += ../DesktopAntigravityWarmup.cpp
include(../antigravity-warmup.pri)
HEADERS += ../UsageSnapshotStore.h
HEADERS += ../DesktopController.h ../CodexWarmup.h
RESOURCES += ../desktop.qrc
include(../activity.pri)
include(../user-service.pri)
