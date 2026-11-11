#include "AntigravityAccountIdentity.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <memory>

void requestAntigravityAccount(QNetworkAccessManager &network, QObject *context,
    const QString &accessToken, AntigravityAccountCallback callback) {
    if (accessToken.isEmpty() || accessToken.size() > 16384 ||
        !QRegularExpression("^[!-~]+$").match(accessToken).hasMatch()) {
        callback({}, "agy access credential unavailable; no ping sent"); return;
    }
    QNetworkRequest request(QUrl("https://openidconnect.googleapis.com/v1/userinfo"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    request.setRawHeader("Authorization", "Bearer " + accessToken.toUtf8());
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(10000);
    auto *reply = network.get(request);
    reply->setReadBufferSize(32769);
    auto data = std::make_shared<QByteArray>();
    auto oversized = std::make_shared<bool>(false);
    const auto drain = [reply, data, oversized] {
        const auto chunk = reply->readAll();
        if (data->size() + chunk.size() > 32768) { *oversized = true; reply->abort(); }
        else data->append(chunk);
    };
    QObject::connect(reply, &QNetworkReply::readyRead, context, drain);
    QTimer::singleShot(10000, reply, [reply] { if (!reply->isFinished()) reply->abort(); });
    QObject::connect(reply, &QNetworkReply::finished, context,
        [reply, drain, data, oversized, callback = std::move(callback)] {
            drain();
            const bool ok = !*oversized && reply->error() == QNetworkReply::NoError &&
                reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200;
            const auto subject = ok ? QJsonDocument::fromJson(*data).object()["sub"].toString() : QString();
            const bool valid = QRegularExpression("^[!-~]{1,255}$").match(subject).hasMatch();
            reply->deleteLater();
            callback(valid ? subject : QString(), valid ? QString() :
                QString("Cannot verify agy account with Google; no ping sent. Read-only retry later"));
        });
}
