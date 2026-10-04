#include "AntigravityCredentials.h"
#include "UsageSnapshotStore.h"

#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonDocument>

namespace {
constexpr auto service = "org.freedesktop.secrets";
constexpr auto root = "/org/freedesktop/secrets";
constexpr auto serviceInterface = "org.freedesktop.Secret.Service";

QJsonObject parseCredentials(const QByteArray &bytes) {
    if (bytes.size() > 1024 * 1024) return {};
    const auto object = QJsonDocument::fromJson(bytes).object();
    const auto token = object["token"].toObject();
    if (object["auth_method"].toString().isEmpty() || token["access_token"].toString().isEmpty() ||
        token["refresh_token"].toString().isEmpty()) return {};
    return object;
}
}

AntigravityCredentialResult readAntigravityKeyring(const QDBusConnection &bus) {
    if (!bus.isConnected()) return {};
    qDBusRegisterMetaType<QMap<QString, QString>>();
    // Bound the whole lookup, not each of its calls. UI projections cache it;
    // execution boundaries explicitly reread before using the credential.
    QElapsedTimer elapsed;
    elapsed.start();
    const auto call = [&](const QDBusMessage &message) {
        const int remaining = 1000 - int(elapsed.elapsed());
        return remaining > 0 ? bus.call(message, QDBus::Block, remaining) :
            QDBusMessage::createError("org.freedesktop.DBus.Error.Timeout", "Credential lookup timed out");
    };
    const auto unavailable = [](const QString &reason) {
        return AntigravityCredentialResult{{}, "keyring", reason};
    };
    auto message = QDBusMessage::createMethodCall("org.freedesktop.DBus", "/org/freedesktop/DBus",
        "org.freedesktop.DBus", "NameHasOwner");
    message << QString(service);
    auto reply = call(message);
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().size() != 1)
        return unavailable("Cannot read the agy keyring service; no ping sent");
    if (!reply.arguments().first().toBool()) return {}; // Do not activate a service just to look up agy.

    message = QDBusMessage::createMethodCall(service, root, serviceInterface, "SearchItems");
    message << QVariant::fromValue(QMap<QString, QString>{{"service", "gemini"}, {"username", "antigravity"}});
    reply = call(message);
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().size() != 2)
        return unavailable("Cannot read the agy keyring item; no ping sent");
    for (const auto &argument : reply.arguments()) {
        const bool objectPaths = argument.metaType() == QMetaType::fromType<QList<QDBusObjectPath>>() ||
            (argument.metaType() == QMetaType::fromType<QDBusArgument>() &&
                qvariant_cast<QDBusArgument>(argument).currentSignature() == "ao");
        if (!objectPaths) return unavailable("Invalid agy keyring search response; no ping sent");
    }
    const auto unlocked = qdbus_cast<QList<QDBusObjectPath>>(reply.arguments()[0]);
    const auto locked = qdbus_cast<QList<QDBusObjectPath>>(reply.arguments()[1]);
    if (!locked.isEmpty()) return unavailable("agy keyring is locked; unlock it manually before checking");
    if (unlocked.isEmpty()) return {};
    if (unlocked.size() != 1) return unavailable("Multiple agy keyring credentials found; select one before checking");

    message = QDBusMessage::createMethodCall(service, root, serviceInterface, "OpenSession");
    message << QString("plain") << QVariant::fromValue(QDBusVariant(QString()));
    reply = call(message);
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().size() != 2)
        return unavailable("Cannot open the agy credential session; no ping sent");
    const auto session = qdbus_cast<QDBusObjectPath>(reply.arguments()[1]);
    if (session.path().isEmpty() || session.path() == "/")
        return unavailable("Invalid agy credential session; no ping sent");
    message = QDBusMessage::createMethodCall(service, unlocked.first().path(), "org.freedesktop.Secret.Item", "GetSecret");
    message << QVariant::fromValue(session);
    reply = call(message);
    // Close even if GetSecret failed; never call Unlock, Prompt, or SetSecret.
    bus.send(QDBusMessage::createMethodCall(service, session.path(), "org.freedesktop.Secret.Session", "Close"));
    if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().size() != 1 ||
        reply.arguments().first().metaType() != QMetaType::fromType<QDBusArgument>())
        return unavailable("Cannot read the unlocked agy credential; no ping sent");
    const auto secret = qvariant_cast<QDBusArgument>(reply.arguments().first());
    if (secret.currentSignature() != "(oayays)")
        return unavailable("Invalid agy keyring response; no ping sent");
    QDBusObjectPath returnedSession;
    QByteArray parameters, bytes;
    QString contentType;
    secret.beginStructure();
    secret >> returnedSession >> parameters >> bytes >> contentType;
    secret.endStructure();
    if (returnedSession.path() != session.path() || !parameters.isEmpty())
        return unavailable("Invalid agy keyring response; no ping sent");
    const auto credentials = parseCredentials(bytes);
    if (credentials.isEmpty()) return unavailable("Invalid agy keyring credentials; sign in to agy again");
    return {credentials, "keyring", {}};
}

AntigravityCredentialResult readAntigravityCredentials(const QString &home) {
    // Synthetic/custom homes must never discover the real desktop's credentials.
    if (QDir(home).absolutePath() == QDir::homePath()) {
        const auto keyring = readAntigravityKeyring(QDBusConnection::sessionBus());
        // An existing locked, ambiguous, or invalid entry is NOT authorization
        // to use a possibly unrelated fallback file.
        if (!keyring.source.isEmpty()) return keyring;
    }
    const auto credentials = parseCredentials(UsageSnapshotStore::readRegularFile(
        home + "/.gemini/antigravity-cli/antigravity-oauth-token"));
    return {credentials, "file", credentials.isEmpty() ?
        QString("Sign in to agy first; native OAuth credentials are required") : QString()};
}
