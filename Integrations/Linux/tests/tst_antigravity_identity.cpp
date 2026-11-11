#include "../AntigravityAccountIdentity.h"
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QtTest>
#include <cstring>

class IdentityReply : public QNetworkReply {
public:
    IdentityReply(const QNetworkRequest &request, int code, QByteArray body, QObject *parent)
        : QNetworkReply(parent), m_body(std::move(body)) {
        setRequest(request); setUrl(request.url());
        setAttribute(QNetworkRequest::HttpStatusCodeAttribute, code);
        if (code == 302) setAttribute(QNetworkRequest::RedirectionTargetAttribute, QUrl("https://different.invalid/"));
        open(QIODevice::ReadOnly);
        QTimer::singleShot(0, this, [this] {
            emit readyRead();
            if (isFinished()) return;
            setFinished(true); emit finished();
        });
    }
    void abort() override {
        if (isFinished()) return;
        setError(OperationCanceledError, "synthetic cancellation"); setFinished(true); emit finished();
    }
    qint64 bytesAvailable() const override { return m_body.size() - m_offset + QIODevice::bytesAvailable(); }
protected:
    qint64 readData(char *data, qint64 max) override {
        const auto size = qMin(max, qint64(m_body.size() - m_offset));
        if (!size) return -1;
        std::memcpy(data, m_body.constData() + m_offset, size); m_offset += size; return size;
    }
private:
    QByteArray m_body;
    qint64 m_offset = 0;
};

class IdentityNetwork : public QNetworkAccessManager {
public:
    int status = 200, requests = 0;
    QByteArray body = R"({"sub":"fixture-immutable-subject","email":"private@example.invalid"})";
    QNetworkRequest captured;
protected:
    QNetworkReply *createRequest(Operation operation, const QNetworkRequest &request, QIODevice *) override {
        if (operation != GetOperation) qFatal("Identity lookup must be read-only GET");
        ++requests; captured = request;
        return new IdentityReply(request, status, body, this);
    }
};

class AntigravityIdentityTests : public QObject {
    Q_OBJECT
private slots:
    void readsOnlyFixedGoogleIdentityAndDoesNotUseEmail() {
        IdentityNetwork network;
        QString subject, error; bool finished = false;
        requestAntigravityAccount(network, this, "fixture-access-token", [&](const QString &s, const QString &e) {
            subject = s; error = e; finished = true;
        });
        QTRY_VERIFY(finished); QCOMPARE(subject, QString("fixture-immutable-subject")); QVERIFY(error.isEmpty());
        QCOMPARE(network.requests, 1);
        QCOMPARE(network.captured.url(), QUrl("https://openidconnect.googleapis.com/v1/userinfo"));
        QCOMPARE(network.captured.rawHeader("Authorization"), QByteArray("Bearer fixture-access-token"));
        QCOMPARE(network.captured.attribute(QNetworkRequest::RedirectPolicyAttribute).toInt(), int(QNetworkRequest::ManualRedirectPolicy));
        QCOMPARE(network.captured.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt(), int(QNetworkRequest::Manual));
        QCOMPARE(network.captured.attribute(QNetworkRequest::CookieSaveControlAttribute).toInt(), int(QNetworkRequest::Manual));
        QVERIFY(!network.captured.attribute(QNetworkRequest::CacheSaveControlAttribute).toBool());
        QVERIFY(network.captured.transferTimeout() > 0 && network.captured.transferTimeout() <= 10000);
    }
    void invalidOrUntrustedResponseNeverSuppliesIdentity_data() {
        QTest::addColumn<int>("status"); QTest::addColumn<QByteArray>("body");
        QTest::newRow("unauthorized") << 401 << QByteArray(R"({"sub":"injected"})");
        QTest::newRow("redirect") << 302 << QByteArray(R"({"sub":"injected"})");
        QTest::newRow("service-error") << 503 << QByteArray("PRIVATE-DIAGNOSTIC");
        QTest::newRow("bad-json") << 200 << QByteArray("{bad");
        QTest::newRow("email-only") << 200 << QByteArray(R"({"email":"private@example.invalid"})");
        QTest::newRow("number-subject") << 200 << QByteArray(R"({"sub":123})");
        QTest::newRow("control-in-subject") << 200 << QByteArray(R"({"sub":"line\nfeed"})");
        QTest::newRow("oversize") << 200 << QByteArray(32769, 'x');
    }
    void invalidOrUntrustedResponseNeverSuppliesIdentity() {
        QFETCH(int, status); QFETCH(QByteArray, body); IdentityNetwork network;
        network.status = status; network.body = body;
        QString subject, error; bool done = false;
        requestAntigravityAccount(network, this, "fixture-access", [&](const QString &s, const QString &e) {
            subject = s; error = e; done = true;
        });
        QTRY_VERIFY(done); QVERIFY(subject.isEmpty()); QVERIFY(error.startsWith("Cannot verify agy account"));
        QVERIFY(!error.contains("PRIVATE")); QVERIFY(!error.contains("example.invalid")); QCOMPARE(network.requests, 1);
    }
    void invalidHeaderCredentialDoesNotRequest() {
        IdentityNetwork network; bool done = false;
        requestAntigravityAccount(network, this, "token\r\nInjected: value", [&](const QString &s, const QString &e) {
            QVERIFY(s.isEmpty()); QVERIFY(!e.isEmpty()); done = true;
        });
        QVERIFY(done); QCOMPARE(network.requests, 0);
    }
    void deletedOwnerCannotReceiveReply() {
        IdentityNetwork network; auto *owner = new QObject; bool called = false;
        requestAntigravityAccount(network, owner, "fixture-access", [&](const QString &, const QString &) { called = true; });
        delete owner; QTest::qWait(20); QVERIFY(!called);
    }
};
QTEST_GUILESS_MAIN(AntigravityIdentityTests)
#include "tst_antigravity_identity.moc"
