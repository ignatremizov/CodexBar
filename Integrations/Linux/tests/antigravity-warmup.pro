QT += core testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = tst_antigravity_warmup
SOURCES += tst_antigravity_warmup.cpp ../UsageSnapshotStore.cpp
HEADERS += ../UsageSnapshotStore.h
include(../antigravity-warmup.pri)
