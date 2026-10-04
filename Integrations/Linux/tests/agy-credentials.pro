QT += core dbus testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = tst_agy_credentials
SOURCES += tst_agy_credentials.cpp ../AntigravityCredentials.cpp ../UsageSnapshotStore.cpp
HEADERS += ../AntigravityCredentials.h ../UsageSnapshotStore.h
