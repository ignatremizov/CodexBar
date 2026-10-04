#pragma once

#include <QDBusConnection>
#include <QJsonObject>
#include <QString>

struct AntigravityCredentialResult {
    QJsonObject credentials;
    QString source;
    QString error;
};

// Only reads the unlocked native agy item. Never unlocks, prompts, writes,
// searches other applications' credentials, or starts a keyring service.
AntigravityCredentialResult readAntigravityKeyring(const QDBusConnection &bus);
AntigravityCredentialResult readAntigravityCredentials(const QString &home);
