QT += core network testlib
CONFIG += c++17 testcase console
CONFIG -= app_bundle
TARGET = tst_antigravity_identity
SOURCES += tst_antigravity_identity.cpp ../AntigravityAccountIdentity.cpp
HEADERS += ../AntigravityAccountIdentity.h
