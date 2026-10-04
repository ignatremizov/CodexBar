#include "../CodexWarmup.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

class WarmupFixture {
public:
    QTemporaryDir root;
    qint64 now = 2000000000;
    std::unique_ptr<CodexWarmup> warmup;
    WarmupFixture() {
        QDir().mkpath(root.filePath("codex"));
        auth("auth.json", "account-default");
        auth("auth-office.json", "account-office");
        write("server-reset", QByteArray::number(now - 120));
        write("fake-cli", R"PY(#!/usr/bin/python3
import datetime,json,os,pathlib,sys,time,tomllib
root=pathlib.Path(__file__).parent
control=json.loads((root/'control').read_text()) if (root/'control').exists() else {}
args=sys.argv[1:]
kind='help' if '--help' in args else 'ping' if args[0]=='exec' else 'quota'
with (root/'calls').open('a') as f:
 f.write(json.dumps({'kind':kind,'args':args,'cwd':os.getcwd(),'home':os.environ.get('CODEX_HOME'),
                    'auth':os.environ.get('CODEX_AUTH_FILE'),
                    'apiKeyInherited':any(k in os.environ for k in ['OPENAI_API_KEY','CODEX_API_KEY']),
                    'promptPresent':args[-1]=='ping'})+'\n')
if kind=='help':
 print('--ephemeral' if control.get('oldCLI') else '--ephemeral --ignore-user-config')
 sys.exit(0)
if kind=='ping':
 catalogue_arg=next(arg for arg in args if arg.startswith('model_catalog_json='))
 catalogue_path=pathlib.Path(tomllib.loads(catalogue_arg)['model_catalog_json'])
 model=args[args.index('--model')+1]
 catalogue=json.loads(catalogue_path.read_text())
 (root/'ping-capture.json').write_text(json.dumps({'args':args,'model':model,'catalogue':catalogue,
  'cataloguePath':str(catalogue_path),'mode':catalogue_path.stat().st_mode & 0o777,
  'cwd':os.getcwd(),'cwdEntries':os.listdir('.')}))
 assert catalogue_path.is_absolute() and catalogue_path.parent==pathlib.Path.cwd().parent
 assert [entry['slug'] for entry in catalogue['models']]==[model]
 with (root/'pings').open('a') as f: f.write('ping\n')
 if control.get('failedPing'):
  print(json.dumps({'type':'turn.failed','error':{'message':'private-error-marker'}})); sys.exit(1)
 time.sleep(control.get('delay',0))
 if not control.get('unchangedReset'):
  (root/'server-reset').write_text(str(int((root/'clock').read_text())+604800))
 if not control.get('noMessage'):
  print(json.dumps({'type':'item.completed','item':{'type':'agent_message','text':control.get('reply','Pong!')}}))
 if not control.get('noCompletion'):
  print(json.dumps({'type':'turn.completed','usage':{'input_tokens':10,'output_tokens':2}}))
else:
 if control.get('failedQuota'): print('broken'); sys.exit(1)
 reset=int((root/'server-reset').read_text())
 used=control.get('used',0)
 quota={'usedPercent':used,'windowMinutes':300 if control.get('noWeekly') else 10080,
        'resetsAt':datetime.datetime.fromtimestamp(reset,datetime.timezone.utc).isoformat()}
 usage={'primary':quota,'updatedAt':datetime.datetime.now(datetime.timezone.utc).isoformat()}
 print(json.dumps([{'provider':'codex','usage':usage}]))
)PY");
        QFile::setPermissions(root.filePath("fake-cli"), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        recreate();
    }
    void write(const QString &name, const QByteArray &bytes) {
        QFile file(root.filePath(name));
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) qFatal("Fixture write failed");
    }
    QByteArray read(const QString &name) const {
        QFile file(root.filePath(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    void auth(const QString &name, const QString &id) {
        write("codex/" + name, QJsonDocument(QJsonObject{{"auth_mode","chatgpt"},
            {"tokens",QJsonObject{{"account_id",id},{"access_token","private-token-marker"}}}}).toJson());
    }
    void recreate() {
        write("clock", QByteArray::number(now));
        warmup.reset();
        warmup = std::make_unique<CodexWarmup>(root.filePath("codex"), root.filePath("warmup.json"), nullptr, [this] { return now; });
        warmup->configure(root.filePath("fake-cli"), root.filePath("fake-cli"), {});
    }
    QVariantList rows(qint64 reset, int minutes = 10080, double used = 100.0, int resetCredits = -1) const {
        const QVariantMap window{{"windowMinutes",minutes},{"usedPercent",used},
            {"resetsAt",QDateTime::fromSecsSinceEpoch(reset).toUTC().toString(Qt::ISODate)}};
        QVariantMap row{{"provider","codex"},{"windows",QVariantList{window}}};
        if (resetCredits >= 0) row["resetCredits"] = resetCredits;
        return {row};
    }
    void enable(qint64 reset = 0) {
        if (!warmup->setEnabled("auth-office.json", true)) qFatal("Cannot enable fixture");
        warmup->observe("auth-office.json", rows(reset ? reset : now - 120));
    }
    int pings() const { return read("pings").count('\n'); }
};

class WarmupTests : public QObject {
    Q_OBJECT
private slots:
    void defaultsNeverSendAndUnknownResetNeverGuessed() {
        WarmupFixture f;
        f.warmup->observe("auth-office.json", f.rows(f.now - 120));
        for (int i=0;i<10;++i) f.warmup->checkDue();
        QVERIFY(f.read("calls").isEmpty());
        QVERIFY(f.warmup->setEnabled("auth-office.json", true));
        f.warmup->observe("auth-office.json", f.rows(f.now - 120, 300));
        f.warmup->checkDue();
        QVERIFY(!f.warmup->busy());
        QVERIFY(f.read("calls").isEmpty());
    }

    void manualPingIsEphemeralScopedAndVerifiesQuota() {
        WarmupFixture f;
        f.write("codex/config.toml", "model = \"ordinary-coding-model\"\n");
        f.write("codex/models.json", "ordinary catalogue sentinel\n");
        const auto config = f.read("codex/config.toml");
        const auto catalogue = f.read("codex/models.json");
        const auto auth = f.read("codex/auth-office.json");
        const auto defaultAuth = f.read("codex/auth.json");
        const auto originalAPI = qgetenv("OPENAI_API_KEY");
        const auto originalCodexAPI = qgetenv("CODEX_API_KEY");
        qputenv("OPENAI_API_KEY","fake-secret"); qputenv("CODEX_API_KEY","fake-secret");
        QVERIFY(f.warmup->ping("auth-office.json"));
        QVERIFY(!f.warmup->ping("auth-office.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 4000);
        if (originalAPI.isNull()) qunsetenv("OPENAI_API_KEY"); else qputenv("OPENAI_API_KEY",originalAPI);
        if (originalCodexAPI.isNull()) qunsetenv("CODEX_API_KEY"); else qputenv("CODEX_API_KEY",originalCodexAPI);
        QCOMPARE(f.pings(),1);
        QCOMPARE(f.read("codex/auth-office.json"),auth);
        QCOMPARE(f.read("codex/auth.json"),defaultAuth);
        QCOMPARE(f.read("codex/config.toml"), config);
        QCOMPARE(f.read("codex/models.json"), catalogue);
        QCOMPARE(f.read("calls").count('\n'),4);
        for (const auto &line : f.read("calls").split('\n')) {
            if (line.isEmpty()) continue;
            const auto call=QJsonDocument::fromJson(line).object();
            QCOMPARE(call["home"].toString(),f.root.filePath("codex"));
            QCOMPARE(call["auth"].toString(),f.root.filePath("codex/auth-office.json"));
            QVERIFY(!call["apiKeyInherited"].toBool());
            QVERIFY(!call["cwd"].toString().startsWith(f.root.filePath("codex")));
            if (call["kind"]=="ping") {
                const auto args=call["args"].toArray().toVariantList();
                for (const auto &flag : {"--ephemeral","--ignore-user-config","read-only","forced_login_method=\"chatgpt\"",
                    "features.shell_tool=false","project_doc_max_bytes=0","history.persistence=\"none\"","ping",
                    "instructions=\"\"","developer_instructions=\"\"","tools.update_plan.enabled=false",
                    "skills.include_instructions=false","skills.bundled.enabled=false","features.image_generation=false",
                    "tools.experimental_request_user_input.enabled=false",
                    "agents.enabled=false","features.multi_agent_v2=false",
                    "include_permissions_instructions=false","include_apps_instructions=false",
                    "include_collaboration_mode_instructions=false","include_environment_context=false"})
                    QVERIFY2(args.contains(QString(flag)),flag);
                QCOMPARE(args.last().toString(), QString("ping"));
                for (const auto &arg : args) QVERIFY(!arg.toString().contains("pong", Qt::CaseInsensitive));
            }
        }
        const auto capture = QJsonDocument::fromJson(f.read("ping-capture.json")).object();
        QCOMPARE(capture.value("model").toString(), QString("gpt-5.6-luna"));
        const auto pingArgs = capture.value("args").toArray();
        QVERIFY(pingArgs.contains(QString("model_reasoning_effort=\"low\"")));
        const auto models = capture.value("catalogue").toObject().value("models").toArray();
        QCOMPARE(models.size(), 1);
        const auto model = models.first().toObject();
        QCOMPARE(model.value("slug").toString(), capture.value("model").toString());
        QCOMPARE(model.value("tool_mode").toString(), QString("direct"));
        QCOMPARE(model.value("multi_agent_version").toString(), QString("disabled"));
        QVERIFY(model.value("apply_patch_tool_type").isNull());
        QVERIFY(model.value("experimental_supported_tools").toArray().isEmpty());
        QCOMPARE(model.value("use_responses_lite"), QJsonValue(false));
        QCOMPARE(capture.value("mode").toInt(), 0600);
        QVERIFY(capture.value("cwdEntries").toArray().isEmpty());
        QVERIFY(!QFile::exists(capture.value("cataloguePath").toString()));
        QVERIFY(!QDir(capture.value("cwd").toString()).exists());
        QVERIFY(f.warmup->state("auth-office.json")["status"].toString().startsWith("Ping completed"));
        QVERIFY(!f.warmup->state("auth-office.json")["enabled"].toBool());
        QVERIFY(!f.read("warmup.json").contains("private-token-marker"));
        QVERIFY(!(QFile::permissions(f.root.filePath("warmup.json")) & (QFileDevice::ReadGroup|QFileDevice::ReadOther)));
        QVERIFY(!QFile::exists(f.root.filePath("codex/sessions")));
    }

    void explicitLunaAndBlankUseTheSameCatalogue() {
        for (const auto &selected : {QString("gpt-5.6-luna"), QString("   ")}) {
            WarmupFixture f;
            f.warmup->configure(f.root.filePath("fake-cli"), f.root.filePath("fake-cli"), selected);
            QVERIFY(f.warmup->ping("auth-office.json"));
            QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 4000);
            QCOMPARE(f.pings(), 1);
            const auto capture = QJsonDocument::fromJson(f.read("ping-capture.json")).object();
            QCOMPARE(capture.value("model").toString(), QString("gpt-5.6-luna"));
        }
    }

    void missingModelCannotFallBackToAnotherModel() {
        WarmupFixture f;
        f.warmup->configure(f.root.filePath("fake-cli"), f.root.filePath("fake-cli"), "unbundled-model");
        QVERIFY(!f.warmup->ping("auth-office.json"));
        QVERIFY(!f.warmup->busy());
        QVERIFY(f.read("calls").isEmpty());
        QVERIFY(f.warmup->state("auth-office.json")["status"].toString().contains("No minimal catalogue for unbundled-model"));
        QVERIFY(f.warmup->state("auth-office.json")["paused"].toBool());
    }

    void cataloguePathIsOneQuotedArgument() {
        const QString path = "/tmp/a path with \"quotes\" and \\backslash/ping.models.json";
        const auto args = CodexWarmup::pingArguments({}, path);
        const auto it = std::find_if(args.begin(), args.end(), [](const QString &arg) {
            return arg.startsWith("model_catalog_json=");
        });
        QVERIFY(it != args.end());
        QCOMPARE(*(it - 1), QString("-c"));
        const auto json = "[" + it->mid(QString("model_catalog_json=").size()).toUtf8() + "]";
        QCOMPARE(QJsonDocument::fromJson(json).array().first().toString(), path);
        QCOMPARE(args.last(), QString("ping"));
    }

    void completionDoesNotRequirePong() {
        for (const auto &control : {QByteArray(R"({"reply":"Ready."})"), QByteArray(R"({"noMessage":true})")}) {
            WarmupFixture f;
            f.write("control", control);
            QVERIFY(f.warmup->ping("auth-office.json"));
            QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 4000);
            QCOMPARE(f.pings(), 1);
            QCOMPARE(f.warmup->state("auth-office.json")["status"].toString(),
                QString("Ping completed; weekly reset recorded"));
            QVERIFY(!f.warmup->state("auth-office.json")["paused"].toBool());
        }
    }

    void pongWithoutCompletionRemainsUncertain() {
        WarmupFixture f;
        f.enable();
        f.write("control", R"({"noCompletion":true})");
        f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 4000);
        QCOMPARE(f.pings(), 1);
        QVERIFY(f.warmup->state("auth-office.json")["paused"].toBool());
        f.warmup->checkDue();
        QCOMPARE(f.pings(), 1);
    }

    void weeklyAutomaticRunIsOnceAndSurvivesRestart() {
        WarmupFixture f;
        const auto reset=f.now+5;
        f.write("server-reset",QByteArray::number(reset));
        f.enable(reset);
        f.warmup->checkDue(); QVERIFY(!f.warmup->busy());
        f.now=reset+59; f.warmup->checkDue(); QVERIFY(!f.warmup->busy());
        f.now=reset+61; f.write("clock",QByteArray::number(f.now));
        f.warmup->checkDue(); QVERIFY(f.warmup->busy());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(),4000);
        QCOMPARE(f.pings(),1);
        for(int i=0;i<5;++i) f.warmup->checkDue();
        f.recreate(); f.warmup->checkDue();
        QCOMPARE(f.pings(),1); QVERIFY(!f.warmup->busy());
        f.now+=604861; f.write("clock",QByteArray::number(f.now));
        f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(),4000);
        QCOMPARE(f.pings(),2);
    }

    void activeWindowSkipsAndExhaustedQuotaBlocks() {
        WarmupFixture f;
        f.enable();
        f.write("server-reset",QByteArray::number(f.now+604700));
        f.write("control",R"({"used":0.001})");
        f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(),4000);
        QCOMPARE(f.pings(),0);
        QVERIFY(f.warmup->state("auth-office.json")["status"].toString().contains("already active"));
        f.write("control",R"({"used":100})");
        QVERIFY(f.warmup->ping("auth-office.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(),4000);
        QCOMPARE(f.pings(),0);
        QVERIFY(f.warmup->state("auth-office.json")["status"].toString().contains("exhausted"));
    }

    void uncertainFailureIsNotRetried() {
        WarmupFixture f;
        f.enable(); f.write("control",R"({"failedPing":true})");
        f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(),4000);
        QCOMPARE(f.pings(),1);
        QVERIFY(f.warmup->state("auth-office.json")["paused"].toBool());
        const auto capture = QJsonDocument::fromJson(f.read("ping-capture.json")).object();
        QVERIFY(!QFile::exists(capture.value("cataloguePath").toString()));
        f.now+=86400; f.recreate();
        for(int i=0;i<10;++i) f.warmup->checkDue();
        QCOMPARE(f.pings(),1); QVERIFY(!f.warmup->busy());
        QVERIFY(!f.read("warmup.json").contains("private-error-marker"));
    }

    void unchangedTimerDoesNotClaimTimerStarted() {
        WarmupFixture f;
        f.enable(); f.write("control",R"({"unchangedReset":true})");
        f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(),4000);
        QCOMPARE(f.pings(),1);
        QVERIFY(f.warmup->state("auth-office.json")["paused"].toBool());
        QVERIFY(f.warmup->state("auth-office.json")["status"].toString().contains("not confirmed"));
    }

    void identityReplacementAndSymlinksAreRejected() {
        WarmupFixture f;
        f.enable(); f.auth("auth-office.json","different-account");
        f.warmup->checkDue();
        QVERIFY(!f.warmup->busy()); QVERIFY(f.read("calls").isEmpty());
        QVERIFY(f.warmup->state("auth-office.json")["paused"].toBool());
        QVERIFY(QFile::link(f.root.filePath("codex/auth.json"), f.root.filePath("codex/auth-link.json")));
        QVERIFY(!f.warmup->ping("auth-link.json"));
        QVERIFY(!f.warmup->ping("../auth.json"));
        f.write("codex/auth-api.json",R"({"OPENAI_API_KEY":"private-key"})");
        QVERIFY(!f.warmup->ping("auth-api.json"));
    }

    void unsupportedCLIAndUnknownWeeklyQuotaNeverPing() {
        WarmupFixture f;
        f.enable(); f.write("control",R"({"oldCLI":true})");
        f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(),4000);
        QCOMPARE(f.pings(),0);
        QVERIFY(f.warmup->state("auth-office.json")["status"].toString().contains("--ephemeral"));
        WarmupFixture g;
        g.enable(); g.write("control",R"({"noWeekly":true})"); g.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!g.warmup->busy(),4000);
        QCOMPARE(g.pings(),0);
    }

    void invalidStateFailsClosed() {
        WarmupFixture f;
        f.write("warmup.json","{invalid"); f.recreate();
        QVERIFY(!f.warmup->setEnabled("auth-office.json",true));
        QVERIFY(!f.warmup->ping("auth-office.json"));
        f.warmup->checkDue(); QVERIFY(f.read("calls").isEmpty());
        QCOMPARE(f.read("warmup.json"),QByteArray("{invalid"));
    }

    void readOnlyRefreshCannotPostponeExpiredUnusedWindow() {
        WarmupFixture f;
        f.enable();
        auto projected=f.rows(f.now+604800);
        auto row=projected.first().toMap();
        auto window=row["windows"].toList().first().toMap();
        window["usedPercent"]=0.0;
        row["windows"]=QVariantList{window}; projected=QVariantList{row};
        f.warmup->observe("auth-office.json",projected);
        f.write("server-reset",QByteArray::number(f.now+604800));
        f.warmup->checkDue();
        QVERIFY(f.warmup->busy());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(),4000);
        QCOMPARE(f.pings(),1);
    }

    void earlyFullResetQueuesPingButBankedRedemptionDoesNot() {
        WarmupFixture full;
        const auto oldReset = full.now + 3 * 86400;
        const auto freshReset = full.now + 7 * 86400;
        full.write("server-reset", QByteArray::number(freshReset));
        full.enable(oldReset);
        full.warmup->observe("auth-office.json", full.rows(oldReset, 10080, 100, 2));
        full.warmup->observe("auth-office.json", full.rows(freshReset, 10080, 0, 2));
        QVERIFY(full.warmup->state("auth-office.json")["status"].toString().contains("queued"));
        full.write("control", R"({"used":0})");
        full.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!full.warmup->busy(), 4000);
        QCOMPARE(full.pings(), 1);

        WarmupFixture banked;
        banked.enable(oldReset);
        banked.warmup->observe("auth-office.json", banked.rows(oldReset, 10080, 100, 2));
        banked.warmup->observe("auth-office.json", banked.rows(freshReset, 10080, 0, 1));
        QVERIFY(banked.warmup->state("auth-office.json")["status"].toString().contains("Banked reset"));
        banked.warmup->checkDue();
        QVERIFY(!banked.warmup->busy());
        QCOMPARE(banked.pings(), 0);
    }

    void monitoredFilesContainOnlyEnabledUnpausedIdentities() {
        WarmupFixture f;
        QVERIFY(f.warmup->setEnabled("auth-office.json", true));
        f.auth("auth-alias.json", "account-office");
        QVERIFY(f.warmup->setEnabled("auth-alias.json", true));
        QCOMPARE(f.warmup->monitoredFiles().size(), 1);
        QVERIFY(f.warmup->setEnabled("auth.json", true));
        QCOMPARE(f.warmup->monitoredFiles().size(), 2);
        QVERIFY(f.warmup->setEnabled("auth.json", false));
        QCOMPARE(f.warmup->monitoredFiles().size(), 1);
    }

    void aliasesAndInterruptedRunsDoNotRepeatPaidAttempts() {
        WarmupFixture f;
        f.auth("auth-alias.json","account-office");
        f.enable();
        QVERIFY(f.warmup->setEnabled("auth-alias.json",true));
        f.warmup->observe("auth-alias.json",f.rows(f.now-121));
        f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(),4000);
        QCOMPARE(f.pings(),1);
        f.now+=100;
        f.warmup->checkDue();
        QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(),1);

        WarmupFixture interrupted;
        interrupted.enable(); interrupted.write("control",R"({"delay":10})");
        interrupted.warmup->checkDue();
        QTRY_COMPARE_WITH_TIMEOUT(interrupted.pings(),1,4000);
        interrupted.recreate();
        QVERIFY(interrupted.warmup->state("auth-office.json")["paused"].toBool());
        interrupted.now+=86400; interrupted.warmup->checkDue();
        QVERIFY(!interrupted.warmup->busy()); QCOMPARE(interrupted.pings(),1);
    }

    void stateWriteFailureAndMalformedQuotaBlockSending() {
        WarmupFixture f;
        f.enable();
        QVERIFY(QFile::remove(f.root.filePath("warmup.json")));
        QVERIFY(QDir().mkpath(f.root.filePath("warmup.json")));
        f.warmup->checkDue();
        QVERIFY(!f.warmup->busy()); QVERIFY(f.read("calls").isEmpty());
        WarmupFixture g;
        g.write("control",R"({"used":-1})");
        QVERIFY(g.warmup->ping("auth-office.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!g.warmup->busy(),4000);
        QCOMPARE(g.pings(),0);
        QVERIFY(g.warmup->state("auth-office.json")["status"].toString().contains("invalid"));
    }
};

QTEST_GUILESS_MAIN(WarmupTests)
#include "tst_warmup.moc"
