QT += core testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = tst_activity
SOURCES += tst_activity.cpp ../CodexActivityProbe.cpp ../CodexActivity.cpp ../UsageSnapshotStore.cpp
HEADERS += ../CodexActivityProbe.h ../CodexActivity.h ../UsageSnapshotStore.h
