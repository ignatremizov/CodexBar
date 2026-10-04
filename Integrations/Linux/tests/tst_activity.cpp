#include "../CodexActivity.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <cerrno>
#include <csignal>

class ActivityFixture {
public:
    QTemporaryDir root;
    QString cli() const { return root.filePath("fake-codex"); }
    QString authPath(const QString &file = "auth.json") const { return root.filePath(file); }
    QString cachePath() const { return root.filePath("cache/activity.json"); }
    void write(const QString &file, const QByteArray &bytes) {
        QFile output(root.filePath(file));
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size()) qFatal("fixture write failed");
    }
    void control(const QJsonObject &settings) { write("control.json", QJsonDocument(settings).toJson()); }
    void auth(const QString &file = "auth.json", const QString &account = "workspace-one", const QString &token = "secret-sentinel") {
        const auto claims = QJsonDocument(QJsonObject{{"sub", "subject-one"}}).toJson(QJsonDocument::Compact)
            .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
        write(file, QJsonDocument(QJsonObject{{"tokens", QJsonObject{{"account_id", account},
            {"access_token", token}, {"id_token", "e30." + QString::fromLatin1(claims) + ".fixture"}}}}).toJson());
    }
    QList<QJsonObject> log() const {
        QFile file(root.filePath("events.jsonl"));
        if (!file.open(QIODevice::ReadOnly)) return {};
        QList<QJsonObject> events;
        for (const auto &line : file.readAll().split('\n')) if (!line.isEmpty()) events.append(QJsonDocument::fromJson(line).object());
        return events;
    }
    ActivityFixture() {
        auth(); auth("auth-office.json", "workspace-office");
        write("fake-codex", R"PY(#!/usr/bin/python3
import hashlib,json,os,pathlib,signal,subprocess,sys,time
root=pathlib.Path(__file__).parent
control=json.loads((root/'control.json').read_text()) if (root/'control.json').exists() else {}
def log(value):
 with (root/'events.jsonl').open('a') as f: f.write(json.dumps(value)+'\n')
def send(value):
 print(json.dumps(value),flush=True)
def profile(path):
 h=hashlib.sha256()
 for p in [b'codex-auth-profile-v1',b'linux',b'selected',b'file',os.fsencode(path)]:
  h.update(len(p).to_bytes(8,'little')); h.update(p)
 return h.hexdigest()
log({'event':'start','pid':os.getpid(),'auth':os.environ.get('CODEX_AUTH_FILE'),'home':os.environ.get('CODEX_HOME'),
     'cwd':os.getcwd(),'args':sys.argv[1:],'env':dict(os.environ)})
if control.get('descendant'):
 child=subprocess.Popen(['/usr/bin/python3','-c','import time; time.sleep(60)'])
 log({'event':'child','pid':child.pid})
for line in sys.stdin:
 request=json.loads(line); method=request.get('method'); log({'event':'request','request':request})
 if method=='initialized': continue
 if control.get('hang')==method: time.sleep(60)
 if control.get('error')==method:
  send({'id':request['id'],'error':{'code':-32601,'message':'secret-error-sentinel'}}); continue
 if control.get('malformed')==method: print('{broken',flush=True); continue
 if control.get('flood')==method: print('x'*50000,flush=True); continue
 if control.get('interactive')==method:
  send({'id':98,'method':'item/commandExecution/requestApproval','params':{}}); continue
 if control.get('exit')==method: sys.exit(1)
 if method=='initialize':
  send({'method':'configWarning','params':{'message':'ignored fixture notification'}})
  send({'id':867,'result':{}})
  send({'id':request['id'],'result':{'codexHome':'/wrong' if control.get('wrongHome') else os.environ['CODEX_HOME']}})
 elif method=='server/read':
  send({'id':request['id'],'result':{'authProfile':{'profileOpaqueId': 'wrong' if control.get('wrongProfile') else profile(os.environ['CODEX_AUTH_FILE'])}}})
 elif method=='account/usage/read':
  if control.get('delay'): time.sleep(control['delay'])
  result=control.get('result',{'summary':{'lifetimeTokens':568876462,'peakDailyTokens':167036846,'currentStreakDays':4},
         'dailyUsageBuckets':[{'startDate':'2030-01-03','tokens':1234},{'startDate':'2030-01-01','tokens':5678}]})
  data=json.dumps({'id':request['id'],'result':result})+'\n'
  if control.get('partial'):
   for offset in range(0,len(data),7):
    sys.stdout.write(data[offset:offset+7]); sys.stdout.flush(); time.sleep(.001)
  else: sys.stdout.write(data); sys.stdout.flush()
 else: sys.exit(2)
log({'event':'eof','pid':os.getpid()})
if control.get('stubborn'):
 signal.signal(signal.SIGTERM,signal.SIG_IGN)
 time.sleep(60)
)PY");
        QFile::setPermissions(cli(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }
};

class ActivityTests : public QObject {
    Q_OBJECT
private:
    static CodexActivityProbe::Limits fastLimits() { return {400, 60, 60, 32768}; }
    static QStringList methods(const ActivityFixture &fixture) {
        QStringList result;
        for (const auto &event : fixture.log()) if (event["event"] == "request") result.append(event["request"].toObject()["method"].toString());
        return result;
    }

private slots:
    void successfulReadOwnsStdioAndClosesBeforeCompletion() {
        ActivityFixture f;
        f.control({{"partial", true}});
        CodexActivityProbe probe;
        QSignalSpy done(&probe, &CodexActivityProbe::completed);
        probe.start(f.cli(), f.authPath());
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
        QVERIFY(done.first()[1].toString().isEmpty());
        const auto activity = done.first()[0].toJsonObject();
        QCOMPARE(activity["summary"].toObject()["lifetimeTokens"].toDouble(), 568876462.0);
        QCOMPARE(activity["dailyUsageBuckets"].toArray().first().toObject()["startDate"].toString(), QString("2030-01-01"));
        QCOMPARE(methods(f), QStringList({"initialize", "initialized", "server/read", "account/usage/read"}));
        const auto events = f.log();
        QCOMPARE(events.last()["event"].toString(), QString("eof"));
        const auto start = events.first();
        QVERIFY(!QFileInfo::exists(start["cwd"].toString()));
        QCOMPARE(::kill(start["pid"].toInt(), 0), -1);
        const auto args = start["args"].toArray();
        QCOMPARE(args[args.size()-2].toString(), QString("app-server"));
        QCOMPARE(args.last().toString(), QString("--stdio"));
        QVERIFY(!args.contains("proxy")); QVERIFY(!args.contains("daemon"));
        const auto env = start["env"].toObject();
        QCOMPARE(env["CODEX_AUTH_FILE"].toString(), f.authPath());
        QVERIFY(env["CODEX_HOME"].toString() != f.root.path());
        QCOMPARE(env["CODEX_INTERNAL_APP_SERVER_REMOTE_CONTROL_DISABLED"].toString(), QString("1"));
        QVERIFY(!env.contains("OPENAI_API_KEY")); QVERIFY(!env.contains("DBUS_SESSION_BUS_ADDRESS"));
    }

    void unsupportedWrongAndMalformedResponses_data() {
        QTest::addColumn<QJsonObject>("control");
        QTest::newRow("unsupported") << QJsonObject{{"error", "account/usage/read"}};
        QTest::newRow("wrong-home") << QJsonObject{{"wrongHome", true}};
        QTest::newRow("wrong-profile") << QJsonObject{{"wrongProfile", true}};
        QTest::newRow("malformed") << QJsonObject{{"malformed", "account/usage/read"}};
        QTest::newRow("overflow-output") << QJsonObject{{"flood", "account/usage/read"}};
        QTest::newRow("interactive") << QJsonObject{{"interactive", "account/usage/read"}};
        QTest::newRow("early-exit") << QJsonObject{{"exit", "account/usage/read"}};
        QTest::newRow("fractional-tokens") << QJsonObject{{"result", QJsonObject{{"summary", QJsonObject{{"lifetimeTokens", 1.5}}}}}};
    }
    void unsupportedWrongAndMalformedResponses() {
        QFETCH(QJsonObject, control);
        ActivityFixture f; f.control(control);
        CodexActivityProbe probe(fastLimits(), nullptr);
        QSignalSpy done(&probe, &CodexActivityProbe::completed);
        probe.start(f.cli(), f.authPath());
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
        QVERIFY(done.first()[0].toJsonObject().isEmpty());
        QVERIFY(!done.first()[1].toString().isEmpty());
        QVERIFY(!done.first()[1].toString().contains("secret-error-sentinel"));
        if (control.contains("wrongHome") || control.contains("wrongProfile")) QVERIFY(!methods(f).contains("account/usage/read"));
        QVERIFY(!QFileInfo::exists(f.log().first()["cwd"].toString()));
    }

    void timeoutAndForcedCleanupLeaveUnrelatedProcessRunning() {
        ActivityFixture f;
        QProcess sentinel;
        sentinel.start("/usr/bin/sleep", {"60"}); QVERIFY(sentinel.waitForStarted());
        f.control({{"hang", "account/usage/read"}, {"descendant", true}});
        CodexActivityProbe probe(fastLimits(), nullptr);
        QSignalSpy done(&probe, &CodexActivityProbe::completed);
        probe.start(f.cli(), f.authPath());
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
        QVERIFY(done.first()[1].toString().contains("timed out"));
        QCOMPARE(sentinel.state(), QProcess::Running);
        sentinel.terminate(); QVERIFY(sentinel.waitForFinished());
        QCOMPARE(::kill(f.log().first()["pid"].toInt(), 0), -1);
        for (const auto &event : f.log()) if (event["event"] == "child") {
            const auto stopped = [&] {
                QFile status(QString("/proc/%1/stat").arg(event["pid"].toInt()));
                return !status.exists() || (status.open(QIODevice::ReadOnly) && status.readAll().contains(") Z "));
            };
            QTRY_VERIFY(stopped());
        }
        QVERIFY(!QFileInfo::exists(f.log().first()["cwd"].toString()));
    }

    void successfulButStubbornChildIsReaped() {
        ActivityFixture f; f.control({{"stubborn", true}});
        CodexActivityProbe probe(fastLimits(), nullptr);
        QSignalSpy done(&probe, &CodexActivityProbe::completed);
        probe.start(f.cli(), f.authPath());
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 3000);
        QVERIFY(done.first()[1].toString().isEmpty());
        QCOMPARE(f.log().last()["event"].toString(), QString("eof"));
        QCOMPARE(::kill(f.log().first()["pid"].toInt(), 0), -1);
    }

    void cancellationAndDestructionStopOnlyOwnedChildren() {
        ActivityFixture f; f.control({{"hang", "account/usage/read"}});
        auto probe = std::make_unique<CodexActivityProbe>(fastLimits(), nullptr);
        QSignalSpy done(probe.get(), &CodexActivityProbe::completed);
        probe->start(f.cli(), f.authPath());
        QTRY_VERIFY(methods(f).contains("account/usage/read"));
        probe->cancel();
        QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 2000);
        QVERIFY(done.first()[1].toString().contains("cancelled"));
        const int previousRequests = methods(f).size();
        probe = std::make_unique<CodexActivityProbe>();
        probe->start(f.cli(), f.authPath());
        QTRY_VERIFY(methods(f).size() > previousRequests && methods(f).last() == "account/usage/read");
        probe.reset();
        for (const auto &event : f.log()) if (event["event"] == "start") {
            QCOMPARE(::kill(event["pid"].toInt(), 0), -1);
            QVERIFY(!QFileInfo::exists(event["cwd"].toString()));
        }
    }

    void unknownValuesAreNotZeroAndInvalidBucketsAreRejected() {
        QJsonObject output;
        QVERIFY(CodexActivityProbe::normalize({{"summary", QJsonObject{}}, {"dailyUsageBuckets", QJsonValue::Null}}, &output));
        QVERIFY(output["summary"].toObject()["lifetimeTokens"].isNull());
        QVERIFY(output["dailyUsageBuckets"].isNull());
        const QJsonObject good{{"startDate", "2030-01-01"}, {"tokens", 0}};
        QVERIFY(CodexActivityProbe::normalize({{"summary", QJsonObject{}}, {"dailyUsageBuckets", QJsonArray{good}}}, &output));
        for (const auto &bad : {QJsonObject{{"startDate", "2030-02-30"}, {"tokens", 5}},
                QJsonObject{{"startDate", "2030-01-01"}, {"tokens", -1}},
                QJsonObject{{"startDate", "2030-01-01"}, {"tokens", 0.5}},
                QJsonObject{{"startDate", "2030-01-01"}, {"tokens", "100"}}})
            QVERIFY(!CodexActivityProbe::normalize({{"summary", QJsonObject{}}, {"dailyUsageBuckets", QJsonArray{bad}}}, &output));
        QVERIFY(!CodexActivityProbe::normalize({{"summary", QJsonObject{}}, {"dailyUsageBuckets", QJsonArray{good, good}}}, &output));
    }

    void unsupportedCredentialsAndMissingExecutablesDoNotLeaveAProcess() {
        ActivityFixture f;
        f.write("auth-api.json", R"({"auth_mode":"apikey","OPENAI_API_KEY":"fixture-key"})");
        CodexActivityProbe invalid;
        QSignalSpy invalidDone(&invalid, &CodexActivityProbe::completed);
        invalid.start(f.cli(), f.authPath("auth-api.json"));
        QCOMPARE(invalidDone.size(), 1);
        QVERIFY(!invalidDone.first()[1].toString().isEmpty());
        QVERIFY(f.log().isEmpty());
        CodexActivityProbe missing;
        QSignalSpy missingDone(&missing, &CodexActivityProbe::completed);
        missing.start(f.root.filePath("does-not-exist"), f.authPath());
        QTRY_COMPARE_WITH_TIMEOUT(missingDone.size(), 1, 2000);
        QVERIFY(missingDone.first()[1].toString().contains("Could not start"));
        QVERIFY(f.log().isEmpty());
    }

    void changingExecutableCancelsTheOldReadAndRejectsItsResult() {
        ActivityFixture f; f.control({{"delay", 0.2}});
        CodexActivity activity(f.root.path(), f.cachePath()); activity.configure(f.cli());
        QVERIFY(activity.request("auth.json"));
        QTRY_VERIFY(methods(f).contains("account/usage/read"));
        activity.configure(f.root.filePath("other-cli"));
        QTRY_VERIFY_WITH_TIMEOUT(!activity.busy(), 3000);
        QVERIFY(!activity.state("auth.json").contains("activity"));
        QCOMPARE(::kill(f.log().first()["pid"].toInt(), 0), -1);
    }

    void cacheRestoresWithoutProbesAndFailuresKeepOriginalAge() {
        ActivityFixture f;
        qint64 at;
        {
            CodexActivity activity(f.root.path(), f.cachePath());
            activity.configure(f.cli());
            QVERIFY(f.log().isEmpty());
            QVERIFY(activity.request("auth.json")); QVERIFY(!activity.request("auth.json"));
            QTRY_VERIFY_WITH_TIMEOUT(!activity.busy(), 3000);
            const auto state = activity.state("auth.json");
            at = state["lastSuccessAt"].toLongLong(); QVERIFY(at > 0);
            QVERIFY(state["activity"].toMap().contains("summary"));
            f.control({{"error", "account/usage/read"}});
            QVERIFY(activity.request("auth.json")); QTRY_VERIFY_WITH_TIMEOUT(!activity.busy(), 3000);
            QCOMPARE(activity.state("auth.json")["lastSuccessAt"].toLongLong(), at);
            QVERIFY(!activity.state("auth.json")["error"].toString().isEmpty());
        }
        const int count = f.log().size();
        CodexActivity restored(f.root.path(), f.cachePath()); restored.configure(f.cli());
        QCOMPARE(restored.state("auth.json")["lastSuccessAt"].toLongLong(), at);
        QVERIFY(restored.state("auth.json")["restored"].toBool());
        QCOMPARE(f.log().size(), count);
        QFile file(f.cachePath()); QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll();
        QVERIFY(!bytes.contains("secret-sentinel")); QVERIFY(!bytes.contains("workspace-one"));
        QVERIFY(!bytes.contains("auth.json")); QVERIFY(!bytes.contains(f.root.path().toUtf8()));
        QVERIFY(!(file.permissions() & (QFile::ReadOther | QFile::ReadGroup)));
    }

    void tokenRotationKeepsIdentityButReplacementDiscardsPendingData() {
        ActivityFixture f;
        CodexActivity activity(f.root.path(), f.cachePath()); activity.configure(f.cli());
        QVERIFY(activity.request("auth.json")); QTRY_VERIFY_WITH_TIMEOUT(!activity.busy(), 3000);
        const auto at = activity.state("auth.json")["lastSuccessAt"];
        f.auth("auth.json", "workspace-one", "rotated-token");
        QCOMPARE(activity.state("auth.json")["lastSuccessAt"], at);
        f.control({{"delay", 0.15}});
        const int calls = methods(f).size();
        QVERIFY(activity.request("auth.json"));
        QTRY_VERIFY(methods(f).size() > calls && methods(f).last() == "account/usage/read");
        f.auth("auth.json", "replacement");
        QTRY_VERIFY_WITH_TIMEOUT(!activity.busy(), 3000);
        QVERIFY(!activity.state("auth.json").contains("activity"));
        QVERIFY(!activity.request("../auth.json"));
        QVERIFY(QFile::link(f.authPath(), f.authPath("auth-link.json")));
        QVERIFY(!activity.request("auth-link.json"));
    }

    void parallelQueueIsBoundedAndAliasReadsAreDeduplicated() {
        ActivityFixture f; f.control({{"delay", 0.1}});
        CodexActivity activity(f.root.path(), f.cachePath()); activity.configure(f.cli());
        for (int i = 0; i < 7; ++i) {
            const auto name = QString("auth-%1.json").arg(i);
            f.auth(name, QString("workspace-%1").arg(i));
            QVERIFY(activity.request(name));
        }
        f.auth("auth-alias.json", "workspace-0");
        QVERIFY(!activity.request("auth-alias.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!activity.busy(), 4000);
        int running = 0, peak = 0, starts = 0;
        for (const auto &event : f.log()) {
            if (event["event"] == "start") { ++starts; peak = qMax(peak, ++running); }
            if (event["event"] == "eof") --running;
        }
        QCOMPARE(starts, 7); QVERIFY(peak > 1); QVERIFY(peak <= 4); QCOMPARE(running, 0);
        for (int i = 0; i < 7; ++i) QVERIFY(activity.state(QString("auth-%1.json").arg(i)).contains("activity"));
    }
};

QTEST_GUILESS_MAIN(ActivityTests)
#include "tst_activity.moc"
