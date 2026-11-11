#pragma once
#include <QObject>
#include <QString>
#include <functional>
class QNetworkAccessManager;
using AntigravityAccountCallback = std::function<void(const QString &, const QString &)>;
// One bounded, read-only identity request to Google's fixed HTTPS endpoint.
// Returns only an immutable subject or a fixed, non-sensitive error.
void requestAntigravityAccount(QNetworkAccessManager &network, QObject *context,
    const QString &accessToken, AntigravityAccountCallback callback);
