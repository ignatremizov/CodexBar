QT += core testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = tst_warmup
SOURCES += tst_warmup.cpp ../CodexWarmup.cpp
HEADERS += ../CodexWarmup.h
RESOURCES += ../desktop.qrc
