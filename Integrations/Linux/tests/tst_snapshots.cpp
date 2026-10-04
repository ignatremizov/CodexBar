#include "../DesktopController.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

class SnapshotFixture {
public:
    QTemporaryDir root;
    QMap<QByteArray, QByteArray> original;
    std::unique_ptr<DesktopController> controller;
    SnapshotFixture() {
        for (const auto &pair : QList<QPair<QByteArray, QString>>{
                {"HOME", root.path()}, {"CODEX_HOME", root.filePath("codex")},
                {"XDG_CONFIG_HOME", root.filePath("config")}, {"XDG_CACHE_HOME", root.filePath("cache")},
                {"XDG_DATA_HOME", root.filePath("data")}, {"USAGE_FIXTURE_HOME", root.path()},
                {"DBUS_SESSION_BUS_ADDRESS", "unix:path=" + root.filePath("no-session-bus")}}) {
            original[pair.first] = qgetenv(pair.first.constData());
            qputenv(pair.first.constData(), pair.second.toUtf8());
        }
        original["CODEX_AUTH_FILE"] = qgetenv("CODEX_AUTH_FILE");
        qunsetenv("CODEX_AUTH_FILE");
        QDir().mkpath(root.filePath("codex"));
        auth("auth.json", "account-default"); auth("auth-office.json", "account-office"); auth("auth-third.json", "account-third");
        write("fake-cli", R"PY(#!/usr/bin/python3
import datetime,json,os,pathlib,sys,time
root=pathlib.Path(os.environ['USAGE_FIXTURE_HOME']); args=sys.argv[1:]
if args[0]=='config':
 print(json.dumps([{'provider':p,'displayName':p.title()} for p in ['codex','antigravity','deepinfra','fireworks']])); sys.exit(0)
provider=args[args.index('--provider')+1] if '--provider' in args else 'enabled'
auth=pathlib.Path(os.environ.get('CODEX_AUTH_FILE','auth.json')).name
control=json.loads((root/'control').read_text()) if (root/'control').exists() else {}
with (root/'calls').open('a') as f: f.write(provider+':'+auth+'\n')
time.sleep(control.get('delays',{}).get(provider,control.get('delay',0)))
if control.get('fail')==provider: print('invalid'); sys.exit(1)
reset=(datetime.datetime.now(datetime.timezone.utc)+datetime.timedelta(days=3)).isoformat()
used=control.get('used',25)
print(json.dumps([{'provider':provider,'credits':{'remaining':control.get('credits',0)},
 'usage':{'identity':{'accountEmail':'private@example.invalid'},
 'providerCost':{'used':control.get('spend',0),'limit':0,'currencyCode':'Credits','period':'Extra usage'},
 'primary':{'usedPercent':used,'windowMinutes':300,'resetsAt':reset},
 'secondary':{'usedPercent':used,'windowMinutes':10080,'resetsAt':reset}}}]))
)PY");
        QFile::setPermissions(root.filePath("fake-cli"), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        recreate();
    }
    ~SnapshotFixture() {
        controller.reset();
        for (auto it = original.begin(); it != original.end(); ++it)
            if (it.value().isNull()) qunsetenv(it.key().constData()); else qputenv(it.key().constData(), it.value());
    }
    void write(const QString &path, const QByteArray &bytes) {
        QDir().mkpath(QFileInfo(root.filePath(path)).absolutePath());
        QFile file(root.filePath(path));
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) qFatal("Fixture write failed");
    }
    QByteArray read(const QString &path) const {
        QFile file(root.filePath(path));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    void auth(const QString &name, const QString &account, const QString &token = "private-token-sentinel") {
        const auto payload = QJsonDocument(QJsonObject{{"sub", "synthetic-subject"}}).toJson(QJsonDocument::Compact)
            .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        write("codex/" + name, QJsonDocument(QJsonObject{{"tokens", QJsonObject{
            {"account_id", account}, {"access_token", token}, {"id_token", QString("e30.") + QString::fromLatin1(payload) + ".fixture"}}}}).toJson());
    }
    void recreate() {
        controller.reset();
        controller = std::make_unique<DesktopController>(root.filePath("fake-cli"));
    }
    QVariantMap account(const QString &file) const {
        for (const auto &value : controller->usageEntries())
            if (value.toMap().value("authFile") == file) return value.toMap();
        return {};
    }
    bool ready() const { return !controller->busy() && account("auth.json").value("lastSuccessAt").toLongLong() > 0; }
};

class SnapshotTests : public QObject {
    Q_OBJECT
private slots:
    void restartRestoresAllButFetchesOnlySelected() {
        SnapshotFixture f;
        QTRY_VERIFY(f.ready());
        QVERIFY(f.controller->checkAllCodexAuthFiles());
        QTRY_VERIFY(!f.controller->busy());
        const auto before = f.account("auth-office.json").value("lastSuccessAt");
        const int calls = f.read("calls").count('\n');
        f.recreate();
        QCOMPARE(f.controller->usageEntries().size(), 3);
        QVERIFY(f.account("auth-office.json").value("restored").toBool());
        QCOMPARE(f.account("auth-office.json").value("lastSuccessAt"), before);
        QTRY_VERIFY(!f.account("auth.json").value("restored").toBool());
        QTRY_VERIFY(!f.controller->busy());
        QCOMPARE(f.read("calls").count('\n'), calls + 1);
        QVERIFY(f.account("auth-office.json").value("restored").toBool());
        const auto bytes = f.read("cache/codexbar/linux-snapshots.json");
        QVERIFY(!bytes.isEmpty());
        QVERIFY(!bytes.contains("private-token")); QVERIFY(!bytes.contains("private@example"));
        QVERIFY(!bytes.contains("account-office")); QVERIFY(!bytes.contains("auth-office.json"));
        QVERIFY(!(QFile::permissions(f.root.filePath("cache/codexbar/linux-snapshots.json")) &
            (QFileDevice::ReadGroup | QFileDevice::ReadOther | QFileDevice::WriteGroup | QFileDevice::WriteOther)));
    }
    void credentialRotationSurvivesButReplacementInvalidates() {
        SnapshotFixture f; QTRY_VERIFY(f.ready());
        QVERIFY(f.controller->checkCodexAuthFile("auth-office.json")); QTRY_VERIFY(!f.controller->busy());
        const auto key = f.account("auth-office.json").value("accountKey");
        f.auth("auth-office.json", "account-office", "rotated-token");
        QCOMPARE(f.account("auth-office.json").value("accountKey"), key);
        f.auth("auth-office.json", "different-account");
        QCOMPARE(f.account("auth-office.json").value("lastSuccessAt").toLongLong(), 0);
        QVERIFY(f.controller->checkCodexAuthFile("auth-office.json")); QTRY_VERIFY(!f.controller->busy());
        QVERIFY(f.account("auth-office.json").value("accountKey") != key);
    }
    void inFlightOldIdentityCannotPoisonReplacement() {
        SnapshotFixture f; QTRY_VERIFY(f.ready());
        f.write("control", R"({"delay":0.3})");
        QVERIFY(f.controller->checkCodexAuthFile("auth-office.json"));
        f.auth("auth-office.json", "replacement");
        QTRY_VERIFY(!f.controller->busy());
        QCOMPARE(f.account("auth-office.json").value("lastSuccessAt").toLongLong(), 0);
        QVERIFY(!f.account("auth.json").value("windows").toList().isEmpty());
    }
    void failedCheckPreservesReadingAndAge() {
        SnapshotFixture f; QTRY_VERIFY(f.ready());
        const auto before = f.account("auth.json");
        f.write("control", R"({"fail":"codex"})"); f.controller->refresh();
        QTRY_VERIFY(!f.controller->busy());
        const auto after = f.account("auth.json");
        QCOMPARE(after.value("lastSuccessAt"), before.value("lastSuccessAt"));
        QCOMPARE(after.value("windows").toList().first().toMap().value("remaining"), QVariant(75.0));
        QVERIFY(after.value("stale").toBool()); QVERIFY(!after.value("lastError").toString().isEmpty());
        QVERIFY(!after.value("failed").toBool());
    }
    void providersFinishIndependentlyAndScopedChecksRemainAvailable() {
        SnapshotFixture f; QTRY_VERIFY(f.ready());
        QVERIFY(f.controller->saveSettings({{"provider", "custom"}, {"providerOrder", QStringList{"codex", "antigravity"}}}));
        QTRY_VERIFY(!f.controller->busy());
        f.write("control", R"({"delays":{"codex":0.8,"antigravity":0.05}})");
        f.controller->refresh();
        QTRY_VERIFY_WITH_TIMEOUT(!f.controller->checkingProvider("antigravity"), 500);
        QVERIFY(f.controller->checkingProvider("codex"));
        QVERIFY(f.controller->checkProvider("antigravity"));
        QTRY_VERIFY(!f.controller->busy());
        QCOMPARE(f.controller->entries().size(), 2);
    }
    void metricPreferencesDoNotFetchOrHideAccountCards() {
        SnapshotFixture f; QTRY_VERIFY(f.ready());
        const auto calls = f.read("calls");
        QVERIFY(f.controller->setMetricVisible("codex", "primary", false));
        QVERIFY(f.controller->moveMetric("codex", "secondary", -1));
        const auto windows = f.account("auth.json").value("windows").toList();
        QCOMPARE(windows.first().toMap().value("key").toString(), QString("secondary"));
        QVERIFY(!windows.last().toMap().value("visible").toBool());
        QCOMPARE(f.controller->usageEntries().size(), 3);
        QCOMPARE(f.read("calls"), calls);
    }
    void aggregateModesKeepTheSelectedNamedAuthFile() {
        SnapshotFixture f; QTRY_VERIFY(f.ready());
        QVERIFY(f.controller->saveSettings({{"provider", "enabled"}, {"codexAuthFile", "auth-office.json"}}));
        QTRY_VERIFY(!f.controller->busy());
        QVERIFY(f.read("calls").endsWith("enabled:auth-office.json\n"));
    }
    void zeroCodexExtrasStayHiddenAcrossCacheAndValueChanges() {
        SnapshotFixture f; QTRY_VERIFY(f.ready());
        const auto visibleExtras = [&f](const QString &file) {
            QStringList keys;
            for (const auto &value : f.account(file).value("metrics").toList()) {
                const auto metric = value.toMap();
                if (metric.value("visible").toBool()) keys.append(metric.value("key").toString());
            }
            return keys;
        };
        QCOMPARE(f.account("auth.json").value("metrics").toList().size(), 2);
        QVERIFY(visibleExtras("auth.json").isEmpty());
        QVERIFY(f.controller->checkAllCodexAuthFiles()); QTRY_VERIFY(!f.controller->busy());
        f.recreate();
        QVERIFY(f.account("auth-office.json").value("restored").toBool());
        QCOMPARE(f.account("auth-office.json").value("metrics").toList().size(), 2);
        QVERIFY(visibleExtras("auth-office.json").isEmpty());
        QTRY_VERIFY(f.ready());
        f.write("control", R"({"used":100,"credits":5,"spend":0.001})");
        f.controller->refresh(); QTRY_VERIFY(!f.controller->busy());
        QCOMPARE(visibleExtras("auth.json"), (QStringList{"spend", "credits"}));
        const auto windows = f.account("auth.json").value("windows").toList();
        for (const auto &window : windows) {
            QCOMPARE(window.toMap().value("remaining").toDouble(), 0.0);
            QVERIFY(window.toMap().value("visible").toBool());
        }
        QVERIFY(f.controller->setMetricVisible("codex", "credits", false));
        QCOMPARE(visibleExtras("auth.json"), QStringList{"spend"});
        f.write("control", R"({"used":100,"credits":0,"spend":0})");
        f.controller->refresh(); QTRY_VERIFY(!f.controller->busy());
        QVERIFY(visibleExtras("auth.json").isEmpty());
        QCOMPARE(f.controller->settings().value("hiddenMetrics").toStringList(), QStringList{"codex/credits"});
        f.write("control", R"({"used":100,"credits":5,"spend":2})");
        f.controller->refresh(); QTRY_VERIFY(!f.controller->busy());
        QCOMPARE(visibleExtras("auth.json"), QStringList{"spend"});
        QVERIFY(f.controller->setMetricVisible("codex", "credits", true));
        QCOMPARE(visibleExtras("auth.json"), (QStringList{"spend", "credits"}));
    }
    void malformedAndSymlinkedCachesAreNotTrusted() {
        QTemporaryDir root;
        const auto path = root.filePath("cache.json");
        QFile target(path); QVERIFY(target.open(QIODevice::WriteOnly)); target.write("{broken"); target.close();
        UsageSnapshotStore broken(path);
        QVERIFY(broken.rows("not-a-key", QDateTime::currentMSecsSinceEpoch(), 1000).isEmpty());
        const auto link = root.filePath("link.json"); QVERIFY(QFile::link(path, link));
        UsageSnapshotStore linked(link);
        linked.success(UsageSnapshotStore::digest("test"), {QVariantMap{{"provider", "codex"}}}, QDateTime::currentMSecsSinceEpoch(), true);
        QVERIFY(!linked.writeError().isEmpty());
        QVERIFY(target.open(QIODevice::ReadOnly)); QCOMPARE(target.readAll(), QByteArray("{broken"));
    }
};

QTEST_GUILESS_MAIN(SnapshotTests)
#include "tst_snapshots.moc"
