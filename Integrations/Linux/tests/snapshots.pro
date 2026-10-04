QT += core gui qml network dbus testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = tst_snapshots
SOURCES += tst_snapshots.cpp ../DesktopController.cpp ../DesktopUsage.cpp ../UsageSnapshotStore.cpp ../CodexWarmup.cpp
HEADERS += ../DesktopController.h ../UsageSnapshotStore.h ../CodexWarmup.h
SOURCES += ../DesktopAntigravityWarmup.cpp
include(../antigravity-warmup.pri)
RESOURCES += ../desktop.qrc
include(../activity.pri)
include(../user-service.pri)
