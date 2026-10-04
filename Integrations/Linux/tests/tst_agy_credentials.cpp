#include "../AntigravityCredentials.h"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

namespace {
void write(const QString &path, const QByteArray &data) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) qFatal("Fixture write failed");
}
QByteArray read(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
}

// Runs in a child on its own private dbus-daemon, never the desktop keyring.
class FakeKeyring final : public QDBusVirtualObject {
public:
    explicit FakeKeyring(QString root) : m_root(std::move(root)) {}
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &request, const QDBusConnection &bus) override {
        QFile events(m_root + "/events");
        if (events.open(QIODevice::Append)) events.write(request.member().toUtf8() + '\n');
        const auto mode = QString::fromUtf8(read(m_root + "/mode"));
        const QDBusObjectPath item("/org/freedesktop/secrets/item/fixture");
        const QDBusObjectPath session("/org/freedesktop/secrets/session/fixture");
        QVariantList result;
        if (request.member() == "SearchItems") {
            const auto attributes = qdbus_cast<QMap<QString, QString>>(request.arguments().value(0));
            const QMap<QString, QString> expected{{"service", "gemini"}, {"username", "antigravity"}};
            if (attributes != expected) return bus.send(request.createErrorReply("fixture.WrongScope", "Wrong keyring lookup"));
            if (mode == "timeout") return true; // No response; exercise the bounded lookup.
            if (mode == "bad-search-type") return bus.send(request.createReply(QVariantList{QString(), QString()}));
            QList<QDBusObjectPath> unlocked, locked;
            if (mode == "locked") locked.append(item);
            else if (mode != "absent") unlocked.append(item);
            if (mode == "ambiguous") unlocked.append(QDBusObjectPath("/org/freedesktop/secrets/item/other"));
            result << QVariant::fromValue(unlocked) << QVariant::fromValue(locked);
        } else if (request.member() == "OpenSession") {
            if (request.arguments().value(0).toString() != "plain") return false;
            result << QVariant::fromValue(QDBusVariant(QString())) << QVariant::fromValue(session);
        } else if (request.member() == "GetSecret") {
            if (mode == "denied") return bus.send(request.createErrorReply("fixture.Denied", "PRIVATE-SECRET-MARKER"));
            QDBusArgument secret;
            const auto credential = mode == "malformed" ? QByteArray("{bad") :
                QByteArray(R"({"auth_method":"fixture","token":{"access_token":"fixture-access","refresh_token":"fixture-refresh","token_type":"Bearer","expiry":"2030-01-01T00:00:00Z"}})");
            secret.beginStructure();
            secret << (mode == "wrong-session" ? QDBusObjectPath("/wrong") : session) << QByteArray() << credential << QString("text/plain");
            secret.endStructure();
            result << QVariant::fromValue(secret);
        } else if (request.member() != "Close") {
            return bus.send(request.createErrorReply("fixture.Forbidden", "No unlocking or mutation allowed"));
        }
        return bus.send(request.createReply(result));
    }
private:
    QString m_root;
};

class KeyringFixture {
public:
    QTemporaryDir root;
    QProcess daemon, server;
    QString address, name;
    KeyringFixture() {
        daemon.start("dbus-daemon", {"--session", "--nofork", "--print-address=1"});
        if (!daemon.waitForStarted() || !daemon.waitForReadyRead(3000)) qFatal("Private bus failed to start");
        address = QString::fromUtf8(daemon.readLine()).trimmed();
        name = root.path();
        write(root.filePath("mode"), "valid");
        server.start(QCoreApplication::applicationFilePath(), {"--fake-keyring", address, root.path()});
        if (!server.waitForStarted()) qFatal("Private keyring fixture failed to start");
        QElapsedTimer wait;
        wait.start();
        while (!QFile::exists(root.filePath("ready")) && wait.elapsed() < 3000) QTest::qWait(10);
        if (!QFile::exists(root.filePath("ready"))) qFatal("Private keyring fixture not ready");
    }
    ~KeyringFixture() {
        server.terminate(); if (!server.waitForFinished(1000)) { server.kill(); server.waitForFinished(); }
        QDBusConnection::disconnectFromBus(name);
        daemon.terminate(); if (!daemon.waitForFinished(1000)) { daemon.kill(); daemon.waitForFinished(); }
    }
    QDBusConnection bus() { return QDBusConnection::connectToBus(address, name); }
};

class AgyCredentialsTests : public QObject {
    Q_OBJECT
private slots:
    void readsOnlyExactUnlockedNativeItemAndClosesSession() {
        KeyringFixture f;
        const auto result = readAntigravityKeyring(f.bus());
        QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
        QCOMPARE(result.source, QString("keyring"));
        QCOMPARE(result.credentials["token"].toObject()["access_token"].toString(), QString("fixture-access"));
        QTRY_VERIFY(read(f.root.filePath("events")).contains("Close\n"));
        QCOMPARE(read(f.root.filePath("events")), QByteArray("SearchItems\nOpenSession\nGetSecret\nClose\n"));
    }
    void absentItemAllowsFallback() {
        KeyringFixture f; write(f.root.filePath("mode"), "absent");
        const auto result = readAntigravityKeyring(f.bus());
        QVERIFY(result.source.isEmpty()); QVERIFY(result.error.isEmpty()); QVERIFY(result.credentials.isEmpty());
        QCOMPARE(read(f.root.filePath("events")), QByteArray("SearchItems\n"));
    }
    void unavailableItemNeverAuthorizesFallbackOrPrompts_data() {
        QTest::addColumn<QByteArray>("mode");
        for (const auto mode : {"locked", "ambiguous", "denied", "malformed", "wrong-session", "timeout", "bad-search-type"})
            QTest::newRow(mode) << QByteArray(mode);
    }
    void unavailableItemNeverAuthorizesFallbackOrPrompts() {
        QFETCH(QByteArray, mode); KeyringFixture f; write(f.root.filePath("mode"), mode);
        QElapsedTimer timer; timer.start();
        const auto result = readAntigravityKeyring(f.bus());
        QVERIFY(timer.elapsed() < 2000);
        QCOMPARE(result.source, QString("keyring"));
        QVERIFY(result.credentials.isEmpty()); QVERIFY(!result.error.isEmpty());
        QVERIFY(!result.error.contains("PRIVATE-SECRET-MARKER"));
        const auto events = read(f.root.filePath("events"));
        QVERIFY(!events.contains("Unlock")); QVERIFY(!events.contains("Prompt")); QVERIFY(!events.contains("SetSecret"));
        if (mode == "locked" || mode == "ambiguous") QCOMPARE(events, QByteArray("SearchItems\n"));
    }
};

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    qDBusRegisterMetaType<QMap<QString, QString>>();
    qDBusRegisterMetaType<QList<QDBusObjectPath>>();
    if (app.arguments().value(1) == "--fake-keyring") {
        auto bus = QDBusConnection::connectToBus(app.arguments().value(2), "fixture-server");
        FakeKeyring fixture(app.arguments().value(3));
        if (!bus.registerService("org.freedesktop.secrets") || !bus.registerVirtualObject(
            "/org/freedesktop/secrets", &fixture, QDBusConnection::SubPath)) return 2;
        write(app.arguments().value(3) + "/ready", "1");
        return app.exec();
    }
    AgyCredentialsTests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tst_agy_credentials.moc"
