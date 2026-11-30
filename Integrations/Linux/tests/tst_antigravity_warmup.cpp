#include "../AntigravityWarmup.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QtTest>
#include <csignal>

class AgyFixture {
public:
    QTemporaryDir root;
    qint64 now = 2000000000;
    QTimeZone zone{"Asia/Nicosia"};
    AntigravityWarmup::CredentialReader credentialReader;
    AntigravityWarmup::AccountLookup accountLookup;
    std::unique_ptr<AntigravityWarmup> warmup;
    AgyFixture() {
        QDir().mkpath(root.filePath("native/.gemini/antigravity-cli"));
        auth();
        write("reset", QByteArray::number(now + 100));
        write("native/.gemini/antigravity-cli/settings.json", R"({"useG1Credits":true,"model":"do-not-inherit","toolPermission":"always-proceed"})");
        write("fake-agy", R"PY(#!/usr/bin/python3
import datetime,json,os,pathlib,sys,time
root=pathlib.Path(__file__).resolve().parent
c=json.loads((root/'control').read_text()) if (root/'control').exists() else {}
args=sys.argv[1:]
if '--version' in args:
 print(c.get('version','1.2.10'));sys.exit(0)
if '--help' in args:
 print('--output-format --print-timeout --mode --model --sandbox'+('' if c.get('old') else ' --disable-slash-commands'))
 sys.exit(0)
assert '-p' in args
prompt=args[args.index('-p')+1]
assert prompt in ['ping','/usage']
if prompt=='/usage': assert '--disable-slash-commands' not in args, 'quota reads must stay native commands'
native=os.environ['HOME']==str(root/'native')
kind='ping' if prompt=='ping' else 'bootstrap' if native else 'quota'
capture={'kind':kind,'args':args,'pid':os.getpid(),'home':os.environ['HOME'],'cwd':os.getcwd(),
 'private':not native,'apiKeys':any(k in os.environ for k in ['OPENAI_API_KEY','GEMINI_API_KEY','GOOGLE_API_KEY']),
 'bus':os.environ.get('DBUS_SESSION_BUS_ADDRESS')}
if not native:
 home=pathlib.Path(os.environ['HOME'])
 p=home/'.gemini/antigravity-cli/antigravity-oauth-token'
 cred=json.loads(p.read_text()); capture['credentialFields']=sorted(cred['token'])
 capture['mode']=p.stat().st_mode & 0o777
 capture['settings']=json.loads((home/'.gemini/antigravity-cli/settings.json').read_text())
 assert 'refresh_token' not in cred['token']
 assert capture['settings']['useG1Credits'] is False
 assert capture['settings']['permissions']['deny']
 with (root/'private-profile').open('w') as f:f.write(str(home))
with (root/'calls').open('a') as f:f.write(json.dumps(capture)+'\n')
model=args[args.index('--model')+1] if '--model' in args else ''
if '--effort' in args and model in ['claude-sonnet-4-6','gemini-3.8-flash-medium']:
 error='--effort is not supported' if model.startswith('claude-') else '--model conflicts with --effort=low'
 print(json.dumps({'status':'ERROR','num_turns':0,'error':'invalid model selection ('+model+'): '+error}));sys.exit(1)
if kind=='quota' and model and c.get('modelError'):
 print(json.dumps({'status':'ERROR','num_turns':0,'error':c['modelError']}));sys.exit(c.get('errorExit',1))
if kind=='bootstrap' and c.get('renew'):
 p=pathlib.Path(os.environ['HOME'])/'.gemini/antigravity-cli/antigravity-oauth-token'
 cred=json.loads(p.read_text());cred['token']['expiry']=datetime.datetime.fromtimestamp(int((root/'clock').read_text())+3600,datetime.timezone.utc).isoformat()
 cred['token']['access_token']='renewed-fixture-access'
 if c.get('rotateDuringRenew'):cred['token']['refresh_token']=c['rotateDuringRenew']
 p.write_text(json.dumps(cred))
if c.get('overflow') and kind=='quota': print('x'*1100000); sys.exit(0)
if c.get('delayKind')==kind: time.sleep(c.get('delay',.25))
if c.get('failKind')==kind:
 print(json.dumps({'status':'ERROR','error':c.get('error','PRIVATE-BACKEND-MARKER')}));sys.exit(c.get('errorExit',1))
if kind=='quota' and c.get('failVerify') and any(root.glob('pinged-*')):
 print(json.dumps({'status':'ERROR','error':'PRIVATE-VERIFY-MARKER'}));sys.exit(c.get('errorExit',1))
now=int((root/'clock').read_text())
if kind=='ping':
 model=args[args.index('--model')+1];family='gemini-argon' if model.startswith('gemini-4-argon') else 'gemini' if model.startswith('gemini-') else 'third-party'
 (root/('pinged-'+family)).write_text(str(now))
 with (root/'pings').open('a') as f:f.write(model+'\n')
 if c.get('hangPing'): time.sleep(10)
 print(json.dumps({'status':c.get('pingStatus','SUCCESS'),'response':'Ready.', 'num_turns':c.get('turns',1),'usage':{'total_tokens':2}}))
 sys.exit(0)
groups=[]
for family,prefix in [('gemini','gemini'),('gemini-argon','gemini-argon-wtu'),('third-party','3p')]:
 if c.get('missingFamily')==family or (c.get('onlyFamily') and c['onlyFamily']!=family): continue
 if c.get('missingOnVerify')==family and (root/('pinged-'+family)).exists(): continue
 pool=dict(c);pool.update(c.get('pools',{}).get(family,{}))
 ping_file=root/('pinged-'+family)
 ping_at=int(ping_file.read_text()) if ping_file.exists() else 0
 pinged=ping_at>0 and now-ping_at<604800
 session_pinged=ping_at>0 and now-ping_at<18000
 reset=ping_at+604800 if pinged and not pool.get('unchangedReset') else pool.get('reset',int((root/'reset').read_text()))
 left=pool.get('weeklyOverride',.999 if pinged else pool.get('weekly',.4))
 session_reset=ping_at+18000 if session_pinged and not pool.get('unchangedSessionReset') else pool.get('sessionReset',now+pool.get('sessionSeconds',3600))
 session_left=.999 if session_pinged else pool.get('session',.8)
 buckets=[{'id':prefix+'-weekly','remaining_fraction':left,'reset_time':datetime.datetime.fromtimestamp(reset,datetime.timezone.utc).isoformat()}]
 if family!='gemini-argon' and not pool.get('missingSession'):
  buckets.append({'id':prefix+'-5h','remaining_fraction':session_left,'reset_time':datetime.datetime.fromtimestamp(session_reset,datetime.timezone.utc).isoformat()})
  if 'disabledSession' in pool:
   buckets[-1]['disabled']=pool['disabledSession']
   buckets[-1].pop('reset_time',None)
 if pool.get('disabled'): buckets[0]['disabled']=True
 if pool.get('badDate'): buckets[0]['reset_time']='not-a-date'
 if pool.get('duplicate'): buckets.append(dict(buckets[0]))
 groups.append({'name':family,'buckets':buckets})
report={'status':'SUCCESS','num_turns':0,'command':{'name':'usage','data':{'groups':groups}}}
if c.get('malformed') and kind=='quota': print('{bad');sys.exit(0)
print(json.dumps(report))
)PY");
        QFile::setPermissions(root.filePath("fake-agy"), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        recreate();
    }
    void write(const QString &p, const QByteArray &data) {
        QFile f(root.filePath(p));
        if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size()) qFatal("Fixture write failed");
    }
    QByteArray read(const QString &p) const {
        QFile f(root.filePath(p)); return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray{};
    }
    void auth(const QString &refresh = "fixture-refresh", const QString &access = "fixture-access", qint64 ttl = 3600) {
        write("native/.gemini/antigravity-cli/antigravity-oauth-token", QJsonDocument(QJsonObject{
            {"auth_method", "fixture-oauth"}, {"token", QJsonObject{{"access_token", access}, {"refresh_token", refresh},
                {"token_type", "Bearer"}, {"expiry", QDateTime::fromSecsSinceEpoch(now + ttl).toUTC().toString(Qt::ISODate)}}}}).toJson());
    }
    void recreate() {
        write("clock", QByteArray::number(now)); warmup.reset();
        warmup = std::make_unique<AntigravityWarmup>(root.filePath("native"), root.filePath("state.json"), nullptr,
            [this] { return now; }, [this] { return zone; }, credentialReader,
            accountLookup ? accountLookup : AntigravityWarmup::AccountLookup([this](const QString &, AntigravityAccountCallback callback) {
                const auto c = QJsonDocument::fromJson(read("control")).object();
                callback(c["accountSubject"].toString("fixture-google-subject"), c["identityError"].toString());
            }));
        warmup->configure(root.filePath("fake-agy"), "gemini-fixture", "claude-fixture");
    }
    void advance(qint64 seconds) { now += seconds; write("clock", QByteArray::number(now)); auth(); }
    void localTime(const QDate &date, const QTime &time) {
        now = QDateTime(date, time, zone).toSecsSinceEpoch(); write("clock", QByteArray::number(now)); auth();
        write("reset", QByteArray::number(now + 3 * 86400));
    }
    void control(const QJsonObject &v) { write("control", QJsonDocument(v).toJson()); }
    void prepareFollowup(const QString &family = "gemini", QTime time = QTime(6, 30)) {
        localTime(QDate(2026, 9, 25), time);
        control({{"session", 1.0}, {"sessionSeconds", 18000}, {"unchangedReset", true}});
        if (!warmup->setMorningEnabled(family, true) || !warmup->setFollowupEnabled(family, true))
            qFatal("Cannot enable synthetic morning/follow-up");
    }
    int pings() const { return read("pings").count('\n'); }
    QList<QJsonObject> calls() const {
        QList<QJsonObject> out;
        for (const auto &line : read("calls").split('\n')) if (!line.isEmpty()) out.append(QJsonDocument::fromJson(line).object());
        return out;
    }
};

class AntigravityWarmupTests : public QObject {
    Q_OBJECT
private slots:

    void inactiveFiveHourLimitRetainsExhaustedWeeklyReading_data() {
        QTest::addColumn<QString>("family");
        QTest::newRow("gemini") << QString("gemini");
        QTest::newRow("claude-gpt") << QString("third-party");
    }
    void inactiveFiveHourLimitRetainsExhaustedWeeklyReading() {
        QFETCH(QString, family); AgyFixture f;
        f.control({{"onlyFamily", family}, {"weekly", 0.0}, {"disabledSession", true}});
        QVERIFY(f.warmup->setEnabled(family, true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        auto state = f.warmup->state(family);
        QCOMPARE(state["checkedAt"].toLongLong(), f.now * 1000);
        QCOMPARE(QDateTime::fromString(state["resetAt"].toString(), Qt::ISODate).toSecsSinceEpoch(), f.now + 160);
        QVERIFY(state["status"].toString().contains("Weekly quota exhausted"));
        QVERIFY(state["status"].toString().contains("five-hour limit inactive"));
        QVERIFY(!state["status"].toString().contains("unavailable"));
        QVERIFY(!state["pending"].toBool()); QVERIFY(!state["paused"].toBool());
        QVERIFY(f.warmup->ping(family)); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0);
        QCOMPARE(QJsonDocument::fromJson(f.read("state.json"))["families"][family]["attempted"].toDouble(), 0.0);
        f.advance(161); f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0);
        QCOMPARE(QJsonDocument::fromJson(f.read("state.json"))["families"][family]["claimed"].toDouble(), 0.0);
    }

    void weeklyResetReactivatesFiveHourGateAndPingsOnlyOnce() {
        AgyFixture f;
        f.control({{"onlyFamily", "third-party"}, {"weekly", 0.0}, {"disabledSession", true}});
        QVERIFY(f.warmup->setEnabled("third-party", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(161); f.recreate();
        f.control({{"onlyFamily", "third-party"}, {"weekly", 1.0}, {"reset", 0},
            {"session", 1.0}, {"sessionReset", 0}});
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("third-party")["pending"].toBool());
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1); QCOMPARE(f.read("pings"), QByteArray("claude-fixture\n"));
        QVERIFY(!f.warmup->state("third-party")["paused"].toBool());
        QVERIFY(f.warmup->state("third-party")["lastSuccessAt"].toLongLong() > 0);
        f.recreate(); f.warmup->checkDue(); QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), 1);
    }

    void inactiveSessionDoesNotAuthorizeUnknownOrAvailableWeeklyQuota_data() {
        QTest::addColumn<QJsonObject>("control");
        QTest::newRow("available-weekly") << QJsonObject{{"weekly", 1.0}, {"disabledSession", true}};
        QTest::newRow("partial-weekly") << QJsonObject{{"weekly", 0.5}, {"disabledSession", true}};
        QTest::newRow("unknown-weekly") << QJsonObject{{"weekly", QJsonValue::Null}, {"disabledSession", true}};
        QTest::newRow("missing-reset") << QJsonObject{{"weekly", 0.0}, {"disabledSession", false}};
        QTest::newRow("invalid-flag") << QJsonObject{{"weekly", 0.0}, {"disabledSession", "true"}};
        QTest::newRow("missing-session") << QJsonObject{{"weekly", 1.0}, {"missingSession", true}};
        QTest::newRow("disabled-weekly") << QJsonObject{{"weekly", 0.0}, {"disabled", true}, {"disabledSession", true}};
    }
    void inactiveSessionDoesNotAuthorizeUnknownOrAvailableWeeklyQuota() {
        QFETCH(QJsonObject, control); AgyFixture f; control["onlyFamily"] = "third-party"; f.control(control);
        QVERIFY(f.warmup->setEnabled("third-party", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.warmup->state("third-party")["checkedAt"].toLongLong(), 0LL);
        QVERIFY(f.warmup->ping("third-party")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0);
        QCOMPARE(QJsonDocument::fromJson(f.read("state.json"))["families"]["third-party"]["attempted"].toDouble(), 0.0);
    }

    void epochUnstartedSessionDoesNotHideThirdPartyQuota() {
        AgyFixture f;
        f.control({{"missingFamily", "gemini-argon"}, {"pools", QJsonObject{
            {"third-party", QJsonObject{{"session", 1.0}, {"sessionReset", 0}}}}}});
        QVERIFY(f.warmup->setEnabled("third-party", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("third-party")["status"].toString().startsWith("Waiting for weekly reset"));
        QVERIFY(f.warmup->state("third-party")["checkedAt"].toDouble() > 0);
        QVERIFY(f.warmup->ping("third-party")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1); QVERIFY(!f.warmup->state("third-party")["paused"].toBool());
    }

    void epochUnstartedSessionCanWarmMorningAndFollowup() {
        AgyFixture f; f.prepareFollowup();
        f.control({{"session", 1.0}, {"sessionReset", 0}, {"unchangedReset", true}});
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1);
        f.advance(18060); f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 2); QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        f.recreate(); f.warmup->checkDue(); QCOMPARE(f.pings(), 2);
    }

    void epochUnstartedWeeklyNeedsKnownDueWindowAndVerifiesNewTimer() {
        AgyFixture f;
        f.control({{"weekly", 1.0}, {"reset", 0}, {"session", 1.0}, {"sessionReset", 0}});
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["resetAt"].toString().isEmpty());
        QVERIFY(f.warmup->state("gemini")["status"].toString().contains("unused"));
        f.warmup->checkDue(); QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), 0);
        f.control({}); QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(161);
        f.control({{"weekly", 1.0}, {"reset", 0}, {"session", 1.0}, {"sessionReset", 0}});
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["pending"].toBool());
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1); QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        f.recreate(); f.warmup->checkDue(); QCOMPARE(f.pings(), 1);
    }

    void epochUnstartedDoesNotAuthorizePartialExhaustedOrUnverifiedWindows_data() {
        QTest::addColumn<QJsonObject>("control"); QTest::addColumn<int>("expectedPings");
        QTest::newRow("partially-used") << QJsonObject{{"session", 0.9}, {"sessionReset", 0}} << 0;
        QTest::newRow("exhausted") << QJsonObject{{"session", 0.0}, {"sessionReset", 0}} << 0;
        QTest::newRow("invalid-weekly-time") << QJsonObject{{"weekly", 1.0}, {"badDate", true}} << 0;
        QTest::newRow("missing-window") << QJsonObject{{"missingSession", true}} << 0;
        QTest::newRow("unconfirmed-after-send") << QJsonObject{{"session", 1.0}, {"sessionReset", 0},
            {"unchangedSessionReset", true}} << 1;
    }
    void epochUnstartedDoesNotAuthorizePartialExhaustedOrUnverifiedWindows() {
        QFETCH(QJsonObject, control); QFETCH(int, expectedPings); AgyFixture f; f.prepareFollowup();
        f.control(control); f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), expectedPings);
        if (expectedPings) {
            QVERIFY(f.warmup->state("gemini")["paused"].toBool());
            QVERIFY(f.warmup->state("gemini")["lastPingText"].toString().isEmpty());
            f.advance(86400); f.recreate(); f.warmup->checkDue(); QCOMPARE(f.pings(), expectedPings);
        }
    }

    void removedArgonPoolStopsSeparateScheduleWithoutTouchingConsent() {
        AgyFixture f;
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->setEnabled("gemini-argon", true));
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(161); f.control({{"missingFamily", "gemini-argon"}, {"weekly", 1.0}});
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini-argon")["poolMissing"].toBool());
        QVERIFY(f.warmup->state("gemini-argon")["enabled"].toBool());
        QVERIFY(f.warmup->state("gemini-argon")["weeklySummary"].toString().contains("inactive"));
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        const auto calls = f.calls().size(); f.recreate(); f.warmup->checkDue();
        QVERIFY(!f.warmup->busy()); QCOMPARE(f.calls().size(), calls);
        QCOMPARE(f.read("pings"), QByteArray("gemini-fixture\n"));
        f.control({}); QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(!f.warmup->state("gemini-argon")["poolMissing"].toBool());
        QVERIFY(f.warmup->state("gemini-argon")["enabled"].toBool());
    }

    void verifiedSameAccountRotationRetainsAllScheduleClaimsAndHistory() {
        AgyFixture f; f.prepareFollowup();
        for (const auto &family : AntigravityWarmup::families()) QVERIFY(f.warmup->setEnabled(family, true));
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1);
        const auto before = QJsonDocument::fromJson(f.read("state.json"))["families"].toObject();
        QVERIFY(!before["gemini"].toObject()["accountKey"].toString().isEmpty());
        f.auth("rotated-same-google-account");
        QVERIFY(f.warmup->state("gemini")["status"].toString().contains("verifying the same"));
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto after = QJsonDocument::fromJson(f.read("state.json"))["families"].toObject();
        for (const auto &family : AntigravityWarmup::families()) {
            const auto a = before[family].toObject(), b = after[family].toObject();
            QVERIFY(a["binding"] != b["binding"]);
            for (const auto &key : {"accountKey", "enabled", "paused", "model", "attempted", "claimed", "morning", "followup", "lastSuccess"})
                QCOMPARE(a[key], b[key]);
            QVERIFY(!f.warmup->state(family)["paused"].toBool());
        }
        QCOMPARE(f.pings(), 1);
        QVERIFY(!f.read("state.json").contains("fixture-google-subject"));
        QVERIFY(!f.read("state.json").contains("rotated-same-google-account"));
        f.recreate(); QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        QCOMPARE(f.warmup->state("gemini")["lastSuccessAt"].toLongLong(), f.now * 1000);
    }

    void verifiedDifferentAccountCannotInheritSchedules() {
        AgyFixture f;
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto before = QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini"];
        f.auth("another-refresh"); f.control({{"accountSubject", "different-google-subject"}});
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(f.warmup->state("gemini")["status"].toString().contains("account or executable changed"));
        QCOMPARE(QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini"], before);
        QVERIFY(!f.warmup->monitor()); f.warmup->checkDue(); QVERIFY(!f.warmup->busy());
        QCOMPARE(f.pings(), 0);
    }

    void identityOutageRetriesReadOnlyAndDoesNotLoseConsent() {
        AgyFixture f;
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto prior = f.warmup->state("gemini")["lastSuccessAt"];
        f.auth("renewed-refresh"); f.control({{"identityError", "PRIVATE-IDENTITY-DIAGNOSTIC"}});
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["status"].toString().contains("Cannot verify"));
        QVERIFY(!f.read("state.json").contains("PRIVATE-IDENTITY-DIAGNOSTIC"));
        QVERIFY(!QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini"]["paused"].toBool());
        f.advance(301); f.auth("renewed-refresh"); f.control({});
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        QCOMPARE(f.warmup->state("gemini")["lastSuccessAt"], prior);
        QCOMPARE(f.pings(), 1); QVERIFY(f.warmup->state("gemini")["morningEnabled"].toBool());
    }

    void identityRefreshCannotUnpauseAnUncertainPing() {
        AgyFixture f;
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->setEnabled("third-party", true));
        f.control({{"failKind", "ping"}});
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto before = f.warmup->state("gemini")["status"];
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        f.auth("renewed-refresh"); f.control({});
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        QCOMPARE(f.warmup->state("gemini")["status"], before);
        QVERIFY(!f.warmup->state("third-party")["paused"].toBool());
        QCOMPARE(f.pings(), 0);
    }

    void legacyTokenOnlyGuardNeverGuessesAnAccountAfterRotation() {
        AgyFixture f;
        QVERIFY(f.warmup->setEnabled("gemini", true));
        QVERIFY(!QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini"].toObject().contains("accountKey"));
        f.auth("replacement-refresh");
        QVERIFY(!f.warmup->monitor());
        QVERIFY(f.warmup->state("gemini")["status"].toString().contains("confirm once"));
        QVERIFY(f.warmup->setEnabled("gemini", true));
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(!QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini"]["accountKey"].toString().isEmpty());
        QCOMPARE(f.pings(), 0);
    }

    void nativeReadOnlyRenewalMayRotateTheCredentialButNotTheAccount_data() {
        QTest::addColumn<bool>("sameAccount");
        QTest::newRow("same-account") << true;
        QTest::newRow("different-account") << false;
    }
    void nativeReadOnlyRenewalMayRotateTheCredentialButNotTheAccount() {
        QFETCH(bool, sameAccount); AgyFixture f;
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto before = QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini"].toObject();
        f.auth("fixture-refresh", "expiring-access", 20);
        f.control({{"renew", true}, {"rotateDuringRenew", "native-rotated-refresh"},
            {"accountSubject", sameAccount ? "fixture-google-subject" : "different-google-subject"}});
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto after = QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini"].toObject();
        QCOMPARE(after["accountKey"], before["accountKey"]);
        QCOMPARE(after["binding"] == before["binding"], !sameAccount);
        QCOMPARE(f.warmup->state("gemini")["paused"].toBool(), !sameAccount);
        QCOMPARE(f.pings(), 0);
        const auto calls = f.calls();
        QVERIFY(std::any_of(calls.cbegin(), calls.cend(), [](const QJsonObject &v) { return v["kind"] == "bootstrap"; }));
    }

    void staleIdentityResponseCannotAuthorizeALaterOperation() {
        AgyFixture f; QList<AntigravityAccountCallback> callbacks;
        f.accountLookup = [&](const QString &, AntigravityAccountCallback callback) { callbacks.append(std::move(callback)); };
        f.recreate(); QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_COMPARE_WITH_TIMEOUT(callbacks.size(), 1, 3000);
        f.auth("replaced-during-identity"); callbacks[0]("first-subject", {});
        QVERIFY(!f.warmup->busy());
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_COMPARE_WITH_TIMEOUT(callbacks.size(), 2, 3000);
        callbacks[0]("stale-subject", {}); QVERIFY(f.warmup->busy());
        callbacks[1]("current-subject", {});
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto before = f.read("state.json");
        f.warmup.reset(); callbacks[1]("late-subject", {});
        QCOMPARE(f.read("state.json"), before); QCOMPARE(f.pings(), 0);
    }

    void malformedAccountKeyFailsClosed() {
        AgyFixture f; QVERIFY(f.warmup->setEnabled("gemini", true));
        auto root = QJsonDocument::fromJson(f.read("state.json")).object();
        auto families = root["families"].toObject(), record = families["gemini"].toObject();
        record["accountKey"] = "not-a-subject-hash"; families["gemini"] = record; root["families"] = families;
        f.write("state.json", QJsonDocument(root).toJson()); f.recreate();
        QVERIFY(!f.warmup->monitor()); QVERIFY(!f.warmup->ping("gemini"));
        QCOMPARE(f.pings(), 0);
    }

    void schedulePresentationSeparatesOptInsEstimatesAndVerifiedPings() {
        AgyFixture f; f.localTime(QDate(2026, 11, 9), QTime(6, 29));
        auto state = f.warmup->state("gemini");
        QCOMPARE(state["weeklySummary"].toString(), QString("Weekly auto: off"));
        QCOMPARE(state["morningSummary"].toString(), QString("Morning ping: off"));
        QCOMPARE(state["followupSummary"].toString(), QString("After-reset ping: off"));
        QVERIFY(state["lastPingText"].toString().isEmpty());
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        QVERIFY(f.warmup->setFollowupEnabled("gemini", true));
        state = f.warmup->state("gemini");
        QVERIFY(state["morningSummary"].toString().contains("Mon 9 Nov 06:30 local"));
        QVERIFY(state["followupSummary"].toString().contains("~Mon 9 Nov 11:31 local"));
        QVERIFY(state["followupSummary"].toString().contains("after morning succeeds"));
        QVERIFY(f.calls().isEmpty());
        f.advance(60); f.control({{"session", 1.0}, {"sessionSeconds", 18000}, {"unchangedReset", true}});
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1);
        state = f.warmup->state("gemini");
        QCOMPARE(state["lastSuccessAt"].toLongLong(), f.now * 1000);
        QCOMPARE(state["lastPingText"].toString(), QString("Last confirmed ping: Mon 9 Nov 06:30 · morning"));
        QVERIFY(state["followupSummary"].toString().contains("Mon 9 Nov 11:31 local"));
        QVERIFY(!state["followupSummary"].toString().contains("~"));
        QVERIFY(state["morningSummary"].toString().contains("Tue 10 Nov 06:30"));
        f.recreate(); QCOMPARE(f.warmup->state("gemini")["lastSuccessAt"], state["lastSuccessAt"]);
        f.advance(5 * 3600 + 60); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 2);
        state = f.warmup->state("gemini");
        QCOMPARE(state["lastPingText"].toString(), QString("Last confirmed ping: Mon 9 Nov 11:31 · after-reset"));
        QVERIFY(state["followupSummary"].toString().contains("~Tue 10 Nov 11:31"));
        f.recreate(); QCOMPARE(f.warmup->state("gemini")["lastSuccessAt"], state["lastSuccessAt"]);
        f.advance(61); f.control({{"failKind", "quota"}});
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.warmup->state("gemini")["lastSuccessAt"], state["lastSuccessAt"]);
        QVERIFY(QFile::remove(f.root.filePath("pinged-gemini"))); // Fail only verification of the NEXT fake ping.
        f.control({{"failVerify", true}});
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 3);
        QCOMPARE(f.warmup->state("gemini")["lastSuccessAt"], state["lastSuccessAt"]);
        QCOMPARE(f.warmup->state("gemini")["followupSummary"].toString(), QString("After-reset ping: paused"));
    }

    void unverifiedReadsAndMalformedSuccessCannotBecomePingHistory() {
        AgyFixture f; f.control({{"failKind", "quota"}});
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["lastPingText"].toString().isEmpty());
        f.control({}); QVERIFY(f.warmup->setEnabled("gemini", true));
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.warmup->state("gemini")["lastSuccessAt"].toLongLong(), 0LL);
        auto root = QJsonDocument::fromJson(f.read("state.json")).object();
        auto families = root["families"].toObject(); auto record = families["gemini"].toObject();
        record["lastSuccess"] = QJsonObject{{"at", double(f.now)}, {"kind", "morning"}};
        families["gemini"] = record; root["families"] = families;
        f.write("state.json", QJsonDocument(root).toJson()); f.recreate();
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(!f.warmup->ping("gemini")); QCOMPARE(f.pings(), 0);
    }

    void lateFollowupOptInShowsNextMorningNotExpiredDeadline() {
        AgyFixture f; f.localTime(QDate(2026, 11, 9), QTime(6, 30));
        f.control({{"session", 1.0}, {"sessionSeconds", 18000}, {"unchangedReset", true}});
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(6 * 3600);
        QVERIFY(f.warmup->setFollowupEnabled("gemini", true));
        auto state = f.warmup->state("gemini");
        QVERIFY(state["followupNextAt"].toString().isEmpty());
        QVERIFY(state["followupSummary"].toString().contains("~Tue 10 Nov 11:31"));
        const auto calls = f.calls().size();
        f.warmup->checkDue(); QVERIFY(!f.warmup->busy());
        QCOMPARE(f.calls().size(), calls); QCOMPARE(f.pings(), 1);
        QVERIFY(f.warmup->state("gemini")["followupSummary"].toString().contains("after morning succeeds"));
        QVERIFY(f.warmup->state("gemini")["followupDetail"].toString().contains("Mon 9 Nov 11:31 passed"));
    }

    void legacyMorningResultIsDatedButDoesNotInventSuccessTimestamp() {
        AgyFixture f; f.prepareFollowup(); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        auto root = QJsonDocument::fromJson(f.read("state.json")).object();
        auto families = root["families"].toObject(); auto record = families["gemini"].toObject();
        record.remove("lastSuccess"); families["gemini"] = record; root["families"] = families;
        f.write("state.json", QJsonDocument(root).toJson()); f.recreate();
        QCOMPARE(f.warmup->state("gemini")["lastSuccessAt"].toLongLong(), 0LL);
        QVERIFY(f.warmup->state("gemini")["lastPingText"].toString().contains("Last confirmed morning: Fri 25 Sep"));
        f.auth("different-profile");
        QVERIFY(f.warmup->state("gemini")["lastPingText"].toString().isEmpty());
    }

    void legacyVerifiedPingSurvivesMonitoringWithoutGuessingTrigger() {
        AgyFixture f;
        QVERIFY(f.warmup->ping("gemini-argon")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        auto root = QJsonDocument::fromJson(f.read("state.json")).object();
        auto families = root["families"].toObject(); auto record = families["gemini-argon"].toObject();
        record.remove("lastSuccess"); families["gemini-argon"] = record; root["families"] = families;
        f.write("state.json", QJsonDocument(root).toJson()); f.recreate();
        QCOMPARE(f.warmup->state("gemini-argon")["lastSuccessAt"].toLongLong(), f.now * 1000);
        QVERIFY(f.warmup->state("gemini-argon")["lastPingText"].toString().endsWith("verified"));
        QVERIFY(f.warmup->setEnabled("gemini-argon", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); f.recreate();
        QCOMPARE(f.warmup->state("gemini-argon")["lastSuccessAt"].toLongLong(), f.now * 1000);
        QCOMPARE(f.pings(), 1);
    }

    void weeklySummaryDistinguishesUnusedDueAndDisabled() {
        AgyFixture f; f.control({{"weekly", 1.0}});
        QVERIFY(f.warmup->setEnabled("gemini-argon", true));
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini-argon")["weeklySummary"].toString().contains("waiting for first use"));
        QVERIFY(f.warmup->state("gemini-argon")["lastPingText"].toString().isEmpty());
        f.control({}); QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini-argon")["weeklySummary"].toString().contains("next reset check"));
        f.advance(161);
        QVERIFY(f.warmup->state("gemini-argon")["weeklySummary"].toString().contains("due; waiting"));
        QVERIFY(f.warmup->setEnabled("gemini-argon", false));
        QCOMPARE(f.warmup->state("gemini-argon")["weeklySummary"].toString(), QString("Weekly auto: off"));
        QCOMPARE(f.pings(), 0);
    }

    void argonUsesOnlyItsWeeklyPoolAndNeverEnablesDailyPings() {
        AgyFixture f;
        f.control({{"onlyFamily", "gemini-argon"}, {"session", 0.0}});
        QCOMPARE(AntigravityWarmup::familyForWindow("antigravity-quota-summary-gemini-argon-wtu-weekly"), QString("gemini-argon"));
        QVERIFY(!f.warmup->setMorningEnabled("gemini-argon", true));
        QVERIFY(!f.warmup->setFollowupEnabled("gemini-argon", true));
        QVERIFY(!f.warmup->state("gemini-argon")["supportsMorning"].toBool());
        QVERIFY(f.warmup->ping("gemini-argon"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1); QCOMPARE(f.read("pings"), QByteArray("gemini-4-argon-low\n"));
        QVERIFY(!f.warmup->state("gemini-argon")["paused"].toBool());
        QVERIFY(!f.warmup->state("gemini")["enabled"].toBool());
        for (const auto &call : f.calls()) {
            const auto args = call["args"].toVariant().toStringList();
            QCOMPARE(args.value(args.indexOf("--model") + 1), QString("gemini-4-argon-low"));
            QVERIFY(call["private"].toBool());
            QVERIFY(!call["settings"].toObject()["useG1Credits"].toBool());
            QVERIFY(!call["credentialFields"].toArray().contains("refresh_token"));
            QVERIFY(!QFileInfo::exists(call["home"].toString()));
        }
    }

    void argonUnknownOrExhaustedQuotaNeverFallsBackToGemini_data() {
        QTest::addColumn<QJsonObject>("control");
        QTest::newRow("missing-pool") << QJsonObject{{"missingFamily", "gemini-argon"}};
        for (const auto &entry : QList<QPair<QString, QJsonObject>>{
                {"exhausted", {{"weekly", 0.0}}}, {"unknown", {{"weekly", QJsonValue::Null}}},
                {"disabled", {{"disabled", true}}}, {"duplicate", {{"duplicate", true}}},
                {"invalid-reset", {{"badDate", true}}}, {"invalid-fraction", {{"weekly", 1.5}}}})
            QTest::newRow(qPrintable(entry.first)) << QJsonObject{{"pools", QJsonObject{{"gemini-argon", entry.second}}}};
    }
    void argonUnknownOrExhaustedQuotaNeverFallsBackToGemini() {
        QFETCH(QJsonObject, control); AgyFixture f; f.control(control);
        QVERIFY(f.warmup->ping("gemini-argon")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0);
        QCOMPARE(QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini-argon"]["attempted"].toDouble(), 0.0);
    }

    void argonScheduleSurvivesRestartAndIgnoresSharedResets() {
        AgyFixture f;
        const auto argonReset = f.now + 1000;
        f.control({{"pools", QJsonObject{{"gemini-argon", QJsonObject{{"reset", double(argonReset)}}}}}});
        QVERIFY(f.warmup->setEnabled("gemini-argon", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto target = f.warmup->state("gemini-argon")["resetAt"].toString();
        QCOMPARE(QDateTime::fromString(target, Qt::ISODate).toSecsSinceEpoch(), argonReset + 60);
        f.advance(161);
        f.control({{"pools", QJsonObject{
            {"gemini", QJsonObject{{"weekly", 1.0}, {"reset", double(f.now + 604800)}}},
            {"gemini-argon", QJsonObject{{"reset", double(argonReset)}}}}}});
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.warmup->checkDue(); QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), 0);
        QCOMPARE(f.warmup->state("gemini-argon")["resetAt"].toString(), target);
        f.advance(900); f.control({{"onlyFamily", "gemini-argon"}, {"weekly", 1.0}}); f.recreate();
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1); QCOMPARE(f.read("pings"), QByteArray("gemini-4-argon-low\n"));
        f.recreate(); f.warmup->checkDue(); QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), 1);
    }

    void argonEarlyResetPingsButAlreadyActiveWindowIsSkipped_data() {
        QTest::addColumn<double>("remaining"); QTest::addColumn<int>("expectedPings");
        QTest::newRow("unused-early-reset") << 1.0 << 1;
        QTest::newRow("ordinary-usage-already-started") << 0.9 << 0;
    }
    void argonEarlyResetPingsButAlreadyActiveWindowIsSkipped() {
        QFETCH(double, remaining); QFETCH(int, expectedPings); AgyFixture f;
        f.write("reset", QByteArray::number(f.now + 3 * 86400));
        QVERIFY(f.warmup->setEnabled("gemini-argon", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.write("reset", QByteArray::number(f.now + 604800)); f.control({{"weekly", 1.0}});
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini-argon")["pending"].toBool());
        f.control({{"weekly", remaining}}); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), expectedPings);
        QVERIFY(!f.warmup->state("gemini-argon")["pending"].toBool());
    }

    void argonFailurePausesOnlyArgonAndDoesNotReplay() {
        AgyFixture f;
        QVERIFY(f.warmup->setEnabled("gemini", true));
        QVERIFY(f.warmup->setEnabled("third-party", true));
        QVERIFY(f.warmup->setEnabled("gemini-argon", true));
        f.control({{"missingOnVerify", "gemini-argon"}});
        QVERIFY(f.warmup->ping("gemini-argon")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1); QVERIFY(f.warmup->state("gemini-argon")["paused"].toBool());
        QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(!f.warmup->state("third-party")["paused"].toBool());
        f.recreate(); f.warmup->checkDue(); QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), 1);
    }

    void existingSchedulesMigrateWithoutArgonOptIn() {
        AgyFixture f;
        QVERIFY(f.warmup->setEnabled("gemini", true));
        QVERIFY(f.warmup->setMorningEnabled("gemini", true, "07:15"));
        QVERIFY(f.warmup->setFollowupEnabled("gemini", true));
        QVERIFY(f.warmup->setEnabled("third-party", true));
        const auto before = QJsonDocument::fromJson(f.read("state.json")).object();
        QCOMPARE(before["families"].toObject().size(), 2);
        f.recreate(); QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(!f.warmup->state("gemini-argon")["enabled"].toBool());
        QVERIFY(!f.warmup->state("gemini-argon")["morningEnabled"].toBool());
        QVERIFY(f.warmup->setEnabled("gemini-argon", true));
        const auto after = QJsonDocument::fromJson(f.read("state.json")).object();
        for (const auto &family : {"gemini", "third-party"})
            QCOMPARE(before["families"].toObject()[family], after["families"].toObject()[family]);
        f.recreate(); QVERIFY(f.warmup->state("gemini-argon")["enabled"].toBool());
        QVERIFY(!f.warmup->state("gemini-argon")["paused"].toBool());
        f.warmup->configure(f.root.filePath("fake-agy"), "gemini-fixture", "claude-fixture", "gemini-4-argon-medium");
        QVERIFY(f.warmup->state("gemini-argon")["paused"].toBool());
        QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(f.read("calls").isEmpty());
    }

    void argonAndSharedModelSelectionsCannotCrossPools() {
        AgyFixture f;
        f.warmup->configure(f.root.filePath("fake-agy"), "gemini-4-argon-low", "claude-fixture", "gemini-fixture");
        QVERIFY(!f.warmup->ping("gemini")); QVERIFY(!f.warmup->ping("gemini-argon"));
        QVERIFY(f.read("calls").isEmpty());
        QVERIFY(AntigravityWarmup::modelMatchesFamily("gemini-argon", "gemini-4-argon-low"));
        QVERIFY(!AntigravityWarmup::modelMatchesFamily("gemini-argon", "gemini-4-argon-low;other"));
    }

    void disabledDefaultsNeverInvokeAgy() {
        AgyFixture f;
        QVERIFY(!f.warmup->monitor()); f.warmup->checkDue();
        QVERIFY(f.read("calls").isEmpty()); QVERIFY(!f.warmup->state("gemini")["enabled"].toBool());
    }
    void freshNativeKeyringOverridesExpiredFallbackWithoutBootstrap() {
        AgyFixture f;
        const auto fresh = QJsonDocument::fromJson(f.read("native/.gemini/antigravity-cli/antigravity-oauth-token")).object();
        f.auth("fixture-refresh", "expired-fallback", -86400);
        const auto oldFile = f.read("native/.gemini/antigravity-cli/antigravity-oauth-token");
        f.credentialReader = [fresh](const QString &) { return AntigravityCredentialResult{fresh, "keyring", {}}; };
        f.recreate();
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0); QCOMPARE(f.calls().size(), 1);
        QCOMPARE(f.calls().first()["kind"].toString(), QString("quota"));
        QVERIFY(f.calls().first()["private"].toBool());
        QVERIFY(f.warmup->state("gemini")["checkedAt"].toDouble() > 0);
        QCOMPARE(f.read("native/.gemini/antigravity-cli/antigravity-oauth-token"), oldFile);
        QVERIFY(!f.read("state.json").contains("fixture-refresh"));
    }
    void defaultNativeExecutableBypassesHomeShimAndPreservesSameAccountConsent() {
        AgyFixture f;
        QVERIFY(QDir().mkpath(f.root.filePath("bin")));
        QVERIFY(QDir().mkpath(f.root.filePath("native/.local/bin")));
        QVERIFY(QFile::link(f.root.filePath("fake-agy"), f.root.filePath("native/.local/bin/agy")));
        f.write("bin/agy", "#!/bin/sh\nexec \"$HOME/.local/bin/agy\" \"$@\"\n");
        QVERIFY(QFile::setPermissions(f.root.filePath("bin/agy"), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        const auto path = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", path); });
        qputenv("PATH", f.root.filePath("bin").toUtf8() + ":" + path);
        f.warmup->configure(f.root.filePath("bin/agy"), "gemini-fixture", "claude-fixture");
        QVERIFY(f.warmup->setEnabled("gemini", true));
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        QVERIFY(f.warmup->setFollowupEnabled("gemini", true));
        f.warmup->configure("agy", "gemini-fixture", "claude-fixture");
        QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(f.warmup->state("gemini")["enabled"].toBool());
        QVERIFY(f.warmup->state("gemini")["morningEnabled"].toBool());
        QVERIFY(f.warmup->state("gemini")["followupEnabled"].toBool());
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.calls().size(), 1); QCOMPARE(f.pings(), 0);
        QVERIFY(f.warmup->state("gemini")["checkedAt"].toDouble() > 0);
        // Migration must not reauthorize an actual account replacement.
        f.warmup->configure(f.root.filePath("bin/agy"), "gemini-fixture", "claude-fixture");
        QVERIFY(f.warmup->setEnabled("gemini", true)); f.auth("other-account");
        f.warmup->configure("agy", "gemini-fixture", "claude-fixture");
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
    }
    void startupFailuresNameStageWithoutPrintingPrivateStderr() {
        AgyFixture f;
        f.write("broken-agy", "#!/bin/sh\necho PRIVATE-SECRET-MARKER >&2\nexit 127\n");
        QVERIFY(QFile::setPermissions(f.root.filePath("broken-agy"), QFileDevice::ReadOwner | QFileDevice::ExeOwner));
        f.warmup->configure(f.root.filePath("broken-agy"), "gemini-fixture", "claude-fixture");
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto status = f.warmup->state("gemini")["status"].toString();
        QVERIFY(status.contains("version check")); QVERIFY(status.contains("exit 127"));
        QVERIFY(!status.contains("PRIVATE-SECRET-MARKER")); QCOMPARE(f.pings(), 0);
    }
    void keyringReplacementIsRecheckedAfterCachedQuotaPreflight() {
        AgyFixture f;
        auto credential = QJsonDocument::fromJson(f.read("native/.gemini/antigravity-cli/antigravity-oauth-token")).object();
        f.credentialReader = [&credential](const QString &) { return AntigravityCredentialResult{credential, "keyring", {}}; };
        f.recreate(); f.control({{"delayKind", "quota"}, {"delay", .3}});
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.calls().isEmpty(), 3000);
        auto token = credential["token"].toObject(); token["refresh_token"] = "different-account"; credential["token"] = token;
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0); QVERIFY(f.warmup->state("gemini")["paused"].toBool());
    }
    void manualPingHasPrivateCredentialsSettingsAndHistory() {
        AgyFixture f;
        const auto original = f.read("native/.gemini/antigravity-cli/antigravity-oauth-token");
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1); QCOMPARE(f.calls().size(), 3);
        QStringList kinds;
        for (const auto &c : f.calls()) {
            kinds.append(c["kind"].toString());
            QVERIFY(!c["apiKeys"].toBool()); QVERIFY(!QDir(c["cwd"].toString()).exists());
            if (!c["private"].toBool()) continue;
            QVERIFY(!QDir(c["home"].toString()).exists());
            QVERIFY(c["bus"].isNull()); QCOMPARE(c["mode"].toInt(), 0600);
            QCOMPARE(c["credentialFields"].toArray(), QJsonArray({"access_token", "expiry", "token_type"}));
            QVERIFY(!c["settings"].toObject()["useG1Credits"].toBool());
            if (c["kind"] == "ping") {
                const auto args = c["args"].toVariant().toStringList();
                QCOMPARE(args[args.indexOf("-p") + 1], QString("ping"));
                QVERIFY(args.contains("--sandbox")); QVERIFY(args.contains("--disable-slash-commands"));
                QVERIFY(!args.contains("--mode"));
                QCOMPARE(c["settings"].toObject()["toolPermission"].toString(), QString("strict"));
                QVERIFY(!args.contains("--continue")); QVERIFY(!args.contains("--dangerously-skip-permissions"));
            }
        }
        QCOMPARE(kinds, QStringList({"quota", "ping", "quota"}));
        QCOMPARE(f.read("native/.gemini/antigravity-cli/antigravity-oauth-token"), original);
        QVERIFY(f.read("native/.gemini/antigravity-cli/settings.json").contains("do-not-inherit"));
        QVERIFY(!f.read("state.json").contains("fixture-refresh"));
        QVERIFY(!f.read("state.json").contains("fixture-access"));
        QVERIFY(f.warmup->state("gemini")["status"].toString().startsWith("Ping completed"));
    }
    void pinnedModelsUseNativePresetAndMatchReadOnlyPreflight_data() {
        QTest::addColumn<QString>("family"); QTest::addColumn<QString>("model");
        QTest::newRow("argon-low") << QString("gemini-argon") << QString("gemini-4-argon-low");
        QTest::newRow("gemini-medium") << QString("gemini") << QString("gemini-3.8-flash-medium");
        QTest::newRow("sonnet-low-preset") << QString("third-party") << QString("claude-sonnet-5-5-low");
    }
    void pinnedModelsUseNativePresetAndMatchReadOnlyPreflight() {
        QFETCH(QString, family); QFETCH(QString, model); AgyFixture f;
        f.warmup->configure(f.root.filePath("fake-agy"), "gemini-3.8-flash-medium", "claude-sonnet-5-5-low");
        QVERIFY(f.warmup->ping(family)); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1); QCOMPARE(f.calls().size(), 3);
        for (const auto &call : f.calls()) {
            const auto args = call["args"].toVariant().toStringList();
            QVERIFY(args.contains("--model"));
            QCOMPARE(args[args.indexOf("--model") + 1], model);
            QVERIFY(!args.contains("--effort"));
            QCOMPARE(args.contains("--disable-slash-commands"), call["kind"] == "ping");
            QCOMPARE(args[args.indexOf("-p") + 1], call["kind"] == "ping" ? QString("ping") : QString("/usage"));
        }
        QVERIFY(!f.warmup->state(family)["paused"].toBool());
    }
    void rejectedModelFailsBeforeClaimingAnInferenceAttempt_data() {
        QTest::addColumn<int>("exitCode");
        QTest::newRow("nonzero-error") << 1;
        QTest::newRow("error-envelope-with-zero-exit") << 0;
    }
    void rejectedModelFailsBeforeClaimingAnInferenceAttempt() {
        QFETCH(int, exitCode); AgyFixture f;
        f.control({{"modelError", "invalid model selection (fixture): PRIVATE-SECRET token=private"}, {"errorExit", exitCode}});
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->ping("gemini"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0); QCOMPARE(f.calls().size(), 1);
        const auto status = f.warmup->state("gemini")["status"].toString();
        QVERIFY(status.contains("private quota check")); QVERIFY(status.contains("model selection rejected"));
        QVERIFY(status.contains("no ping sent")); QVERIFY(status.contains(QString("exit %1").arg(exitCode)));
        QVERIFY(!status.contains("PRIVATE-SECRET")); QVERIFY(!status.contains("token="));
        QCOMPARE(QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini"]["attempted"].toDouble(), 0.0);
    }
    void retiredThirdPartyModelNamesSelectorWithoutFallbackOrInference() {
        AgyFixture f;
        f.warmup->configure(f.root.filePath("fake-agy"), "gemini-fixture", "claude-sonnet-4-6");
        f.control({{"modelError", "invalid model selection (claude-sonnet-4-6): PRIVATE-SECRET"}});
        QVERIFY(f.warmup->ping("third-party"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0);
        QCOMPARE(f.calls().size(), 1);
        const auto state = f.warmup->state("third-party");
        const auto status = state["status"].toString();
        QCOMPARE(state["model"].toString(), QString("claude-sonnet-4-6"));
        QVERIFY(status.contains("claude-sonnet-4-6"));
        QVERIFY(status.contains("agy models"));
        QVERIFY(status.contains("no ping sent"));
        QVERIFY(!f.read("state.json").contains("PRIVATE-SECRET"));
        QCOMPARE(QJsonDocument::fromJson(f.read("state.json"))["families"]["third-party"]["attempted"].toDouble(), 0.0);
    }
    void monitorFailureDoesNotOverwritePausedPoolDiagnostics() {
        AgyFixture f;
        QVERIFY(f.warmup->setEnabled("gemini", true));
        QVERIFY(f.warmup->setEnabled("third-party", true));
        QVERIFY(f.warmup->setMorningEnabled("third-party", true));
        f.control({{"failKind", "ping"}});
        QVERIFY(f.warmup->ping("third-party"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto before = QJsonDocument::fromJson(f.read("state.json"))["families"]["third-party"];
        QVERIFY(f.warmup->state("third-party")["paused"].toBool());
        f.control({{"failKind", "quota"}});
        QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(QJsonDocument::fromJson(f.read("state.json"))["families"]["third-party"], before);
        QVERIFY(f.warmup->state("gemini")["status"].toString().contains("private quota check failed"));
        f.warmup->configure(f.root.filePath("fake-agy"), "gemini-fixture", "claude-sonnet-5-5-low");
        QVERIFY(f.warmup->state("third-party")["paused"].toBool());
        QVERIFY(f.warmup->state("third-party")["morningEnabled"].toBool());
        QCOMPARE(QJsonDocument::fromJson(f.read("state.json"))["families"]["third-party"], before);
        QCOMPARE(f.pings(), 0);
    }
    void pingAndVerificationFailuresNameStageAndKeepPause_data() {
        QTest::addColumn<QString>("phase"); QTest::addColumn<int>("exitCode");
        QTest::newRow("ping") << QString("ping") << 1;
        QTest::newRow("verification") << QString("post-ping quota verification") << 1;
        QTest::newRow("verification-error-envelope") << QString("post-ping quota verification") << 0;
    }
    void pingAndVerificationFailuresNameStageAndKeepPause() {
        QFETCH(QString, phase); QFETCH(int, exitCode); AgyFixture f;
        f.control(phase == "ping" ? QJsonObject{{"failKind", "ping"}} :
            QJsonObject{{"failVerify", true}, {"errorExit", exitCode}});
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->ping("gemini"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto status = f.warmup->state("gemini")["status"].toString();
        QVERIFY(status.contains("agy " + phase + " failed"));
        QVERIFY(status.contains(QString("exit %1").arg(exitCode))); QVERIFY(status.contains("No automatic retry"));
        QVERIFY(!status.contains("PRIVATE-")); QVERIFY(!f.read("state.json").contains("PRIVATE-"));
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        f.recreate(); f.control({}); f.advance(86400); f.warmup->checkDue();
        QVERIFY(!f.warmup->busy()); QVERIFY(f.warmup->state("gemini")["paused"].toBool());
    }
    void successfulMonitorClearsOldQuotaFailureWithoutPing() {
        AgyFixture f; QVERIFY(f.warmup->setEnabled("gemini", true)); f.control({{"failKind", "quota"}});
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["status"].toString().contains("failed"));
        f.control({}); QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0); QVERIFY(f.warmup->state("gemini")["checkedAt"].toDouble() > 0);
        QVERIFY(f.warmup->state("gemini")["status"].toString().startsWith("Waiting for weekly reset"));
        for (const auto &call : f.calls()) QVERIFY(!call["args"].toVariant().toStringList().contains("--disable-slash-commands"));
    }
    void scheduledWeeklyPingSurvivesRestartAndDoesNotRepeat() {
        AgyFixture f;
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 0);
        f.warmup->checkDue(); QVERIFY(!f.warmup->busy());
        f.advance(161); f.control({{"weekly", 1.0}}); f.recreate();
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        f.recreate(); f.warmup->checkDue(); QCOMPARE(f.pings(), 1); QVERIFY(!f.warmup->busy());
    }
    void threePoolsNeedSeparateModelPings() {
        AgyFixture f;
        for (const auto &family : AntigravityWarmup::families()) QVERIFY(f.warmup->setEnabled(family, true));
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(161); f.control({{"weekly", 1.0}});
        for (int i = 0; i < 3; ++i) { f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); }
        QCOMPARE(f.pings(), 3); QCOMPARE(f.read("pings"), QByteArray("gemini-fixture\ngemini-4-argon-low\nclaude-fixture\n"));
    }
    void exhaustedOrUnknownQuotaNeverStartsAModel_data() {
        QTest::addColumn<QJsonObject>("control");
        QTest::newRow("weekly-exhausted") << QJsonObject{{"weekly", 0.0}};
        QTest::newRow("five-hour-exhausted") << QJsonObject{{"session", 0.0}};
        QTest::newRow("unknown-weekly") << QJsonObject{{"weekly", QJsonValue::Null}};
        QTest::newRow("bad-fraction") << QJsonObject{{"weekly", 2.0}};
        QTest::newRow("missing-session") << QJsonObject{{"missingSession", true}};
        QTest::newRow("disabled") << QJsonObject{{"disabled", true}};
        QTest::newRow("missing-family") << QJsonObject{{"missingFamily", "gemini"}};
        QTest::newRow("bad-date") << QJsonObject{{"badDate", true}};
        QTest::newRow("duplicate") << QJsonObject{{"duplicate", true}};
        QTest::newRow("malformed") << QJsonObject{{"malformed", true}};
        QTest::newRow("oversized") << QJsonObject{{"overflow", true}};
        QTest::newRow("old-cli") << QJsonObject{{"old", true}};
        QTest::newRow("pre-usage-cli") << QJsonObject{{"version", "1.1.9"}};
        QTest::newRow("unknown-cli") << QJsonObject{{"version", "unknown"}};
    }
    void exhaustedOrUnknownQuotaNeverStartsAModel() {
        QFETCH(QJsonObject, control); AgyFixture f; f.control(control);
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 0);
    }
    void alreadyUsedNewWindowSkipsPing() {
        AgyFixture f; QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(161); f.write("reset", QByteArray::number(f.now + 604000));
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 0); QVERIFY(f.warmup->state("gemini")["status"].toString().contains("already active"));
    }
    void earlyResetIsObservedWithoutInventingUntouchedTimers() {
        AgyFixture f; f.control({{"weekly", 1.0}});
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["resetAt"].toString().isEmpty());
        f.control({{"weekly", .4}}); f.write("reset", QByteArray::number(f.now + 3 * 86400));
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.control({{"weekly", 1.0}}); f.write("reset", QByteArray::number(f.now + 604800));
        QVERIFY(f.warmup->monitor()); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["pending"].toBool());
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
    }
    void unsuccessfulPaidAttemptPausesAcrossRestart() {
        AgyFixture f; f.control({{"pingStatus", "WAITING"}});
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->ping("gemini"));
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        f.recreate(); f.advance(604800); f.warmup->checkDue(); QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), 1);
    }
    void accessRenewalPreservesConsentButCredentialReplacementDoesNot() {
        AgyFixture f; QVERIFY(f.warmup->setEnabled("gemini", true));
        f.auth("fixture-refresh", "renewed-access"); QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
        f.auth("different-refresh"); QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(!f.warmup->monitor()); f.warmup->checkDue(); QVERIFY(f.read("calls").isEmpty());
    }
    void replacedCredentialsWhileQuotaPendingNeverPing() {
        AgyFixture f; f.control({{"delayKind", "quota"}, {"delay", .3}});
        QVERIFY(f.warmup->ping("gemini"));
        QTRY_VERIFY_WITH_TIMEOUT(f.calls().size() >= 1, 3000); f.auth("replacement");
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 0);
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
    }
    void cannotCopyExpiredTokensOrUseSymlinkedCredentials() {
        AgyFixture f; f.auth("fixture-refresh", "fixture-access", 20);
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 0);
        QVERIFY(QFile::rename(f.root.filePath("native/.gemini/antigravity-cli/antigravity-oauth-token"), f.root.filePath("token")));
        QVERIFY(QFile::link(f.root.filePath("token"), f.root.filePath("native/.gemini/antigravity-cli/antigravity-oauth-token")));
        QVERIFY(!f.warmup->ping("gemini"));
    }
    void nearExpiryUsesOnlyNativeReadForRefresh() {
        AgyFixture f; f.auth("fixture-refresh", "fixture-access", 20); f.control({{"renew", true}});
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1); QCOMPARE(f.calls().size(), 4);
        QCOMPARE(f.calls().first()["kind"].toString(), QString("bootstrap"));
        QVERIFY(!f.calls().first()["private"].toBool());
        for (const auto &c : f.calls()) if (c["kind"] != "bootstrap") QVERIFY(c["private"].toBool());
        QVERIFY(!f.warmup->state("gemini")["paused"].toBool());
    }
    void badStateAndWriteFailureFailClosed() {
        AgyFixture f; f.write("state.json", "{bad"); f.recreate();
        QVERIFY(!f.warmup->ping("gemini")); QVERIFY(!f.warmup->setEnabled("gemini", true));
        AgyFixture g; QVERIFY(QDir().mkpath(g.root.filePath("state.json")));
        QVERIFY(g.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!g.warmup->busy(), 5000); QCOMPARE(g.pings(), 0);
    }
    void destructionKillsOnlyOwnedChildAndLeavesAttemptPaused() {
        AgyFixture f; f.control({{"hangPing", true}});
        QProcess sentinel; sentinel.start("sleep", {"20"}); QVERIFY(sentinel.waitForStarted());
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->ping("gemini"));
        QTRY_COMPARE_WITH_TIMEOUT(f.pings(), 1, 3000);
        const auto last = f.calls().last(); const auto pid = qint64(last["pid"].toDouble());
        const auto home = last["home"].toString();
        f.recreate(); QVERIFY(::kill(pid, 0) != 0); QVERIFY(!QDir(home).exists());
        QCOMPARE(sentinel.state(), QProcess::Running); sentinel.terminate(); QVERIFY(sentinel.waitForFinished());
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
    }
    void modelMustBelongToSelectedPool() {
        AgyFixture f; f.warmup->configure(f.root.filePath("fake-agy"), "claude-fixture", "gemini-fixture");
        QVERIFY(!f.warmup->ping("gemini")); QVERIFY(!f.warmup->ping("third-party")); QVERIFY(f.read("calls").isEmpty());
    }
    void daily0630Targets1130WithoutStartingOnEnable() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 29, 59));
        f.control({{"session", 1.0}, {"sessionSeconds", 18000}});
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        QVERIFY(!f.warmup->state("gemini")["enabled"].toBool());
        QCOMPARE(f.warmup->state("gemini")["morningTime"].toString(), QString("06:30"));
        QVERIFY(!f.warmup->monitor()); // Daily-only schedules do not add hourly reads.
        f.warmup->checkDue(); QVERIFY(f.calls().isEmpty());
        f.advance(1); f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1);
        const auto state = f.warmup->state("gemini");
        QCOMPARE(QDateTime::fromString(state["sessionResetAt"].toString(), Qt::ISODate).toTimeZone(f.zone).time(), QTime(11, 30));
        QCOMPARE(QDateTime::fromString(state["morningNextAt"].toString(), Qt::ISODate).toTimeZone(f.zone).date(), QDate(2026, 9, 26));
        QVERIFY(!state["paused"].toBool());
        f.recreate(); f.warmup->checkDue(); QCOMPARE(f.pings(), 1);
        f.advance(86400); f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 2);
    }
    void morningPoolsAndWeeklySwitchesAreIndependent() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 30));
        f.control({{"session", 1.0}, {"sessionSeconds", 18000}});
        for (const auto &family : AntigravityWarmup::families())
            if (AntigravityWarmup::supportsMorning(family)) QVERIFY(f.warmup->setMorningEnabled(family, true));
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->setEnabled("gemini", false));
        QVERIFY(f.warmup->state("gemini")["morningEnabled"].toBool());
        for (int n = 0; n < 2; ++n) { f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); }
        QCOMPARE(f.read("pings"), QByteArray("gemini-fixture\nclaude-fixture\n"));
        for (const auto &family : AntigravityWarmup::families()) QVERIFY(!f.warmup->state(family)["enabled"].toBool());
        f.advance(18001); f.warmup->checkDue(); QCOMPARE(f.pings(), 2); // Not every five hours.
    }
    void dailySkipsUnsafeOrActiveQuota_data() {
        QTest::addColumn<QJsonObject>("control");
        QTest::newRow("active-session") << QJsonObject{{"session", .8}, {"sessionSeconds", 3600}};
        QTest::newRow("rounded-full-active-session") << QJsonObject{{"session", 1.0}, {"sessionSeconds", 3600}};
        QTest::newRow("weekly-exhausted") << QJsonObject{{"weekly", 0.0}, {"session", 1.0}, {"sessionSeconds", 18000}};
        QTest::newRow("five-hour-exhausted") << QJsonObject{{"session", 0.0}, {"sessionSeconds", 18000}};
        QTest::newRow("missing-weekly") << QJsonObject{{"weekly", QJsonValue::Null}, {"session", 1.0}, {"sessionSeconds", 18000}};
        QTest::newRow("missing-session") << QJsonObject{{"missingSession", true}};
        QTest::newRow("uncertain-reset") << QJsonObject{{"session", 1.0}, {"sessionSeconds", 19000}};
        QTest::newRow("quota-read-fails") << QJsonObject{{"failKind", "quota"}};
    }
    void dailySkipsUnsafeOrActiveQuota() {
        QFETCH(QJsonObject, control); AgyFixture f;
        f.localTime(QDate(2026, 9, 25), QTime(6, 30)); f.control(control);
        QVERIFY(f.warmup->setMorningEnabled("gemini", true)); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 0);
        const auto calls = f.calls().size(); f.advance(300); f.recreate(); f.warmup->checkDue();
        QVERIFY(!f.warmup->busy()); QCOMPARE(f.calls().size(), calls); // Once per date even after a skipped check.
    }
    void lateWakeDoesNotSendAnAfternoonPing() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(12, 0));
        QVERIFY(f.warmup->setMorningEnabled("gemini", true)); f.warmup->checkDue();
        QVERIFY(f.calls().isEmpty());
        QVERIFY(f.warmup->state("gemini")["morningStatus"].toString().contains("Missed"));
        QCOMPARE(QDateTime::fromString(f.warmup->state("gemini")["morningNextAt"].toString(), Qt::ISODate)
            .toTimeZone(f.zone), QDateTime(QDate(2026, 9, 26), QTime(6, 30), f.zone));
    }
    void tenMinuteCatchupAndPreflightCutoffAreBounded() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 39));
        f.control({{"session", 1.0}, {"sessionSeconds", 18000}});
        QVERIFY(f.warmup->setMorningEnabled("gemini", true)); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        AgyFixture slow; slow.localTime(QDate(2026, 9, 25), QTime(6, 39, 59));
        slow.control({{"session", 1.0}, {"sessionSeconds", 18000}, {"delayKind", "quota"}, {"delay", .3}});
        QVERIFY(slow.warmup->setMorningEnabled("gemini", true)); slow.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!slow.calls().isEmpty(), 3000); slow.advance(2);
        QTRY_VERIFY_WITH_TIMEOUT(!slow.warmup->busy(), 5000); QCOMPARE(slow.pings(), 0);
        QVERIFY(slow.warmup->state("gemini")["morningStatus"].toString().contains("window ended"));
    }
    void dailyAndDueWeeklyCoalesceIntoOnePing() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 29));
        f.write("reset", QByteArray::number(f.now));
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        f.advance(60); f.control({{"weekly", 1.0}, {"session", 1.0}, {"sessionSeconds", 18000}});
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        f.advance(61); f.recreate(); f.warmup->checkDue(); QCOMPARE(f.pings(), 1); QVERIFY(!f.warmup->busy());
    }
    void morningDoesNotClaimTheFutureWeeklyReset() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 29));
        const auto weeklyReset = f.now + 3 * 86400;
        QVERIFY(f.warmup->setEnabled("gemini", true)); QVERIFY(f.warmup->monitor());
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->setMorningEnabled("gemini", true)); f.advance(60);
        f.control({{"session", 1.0}, {"sessionSeconds", 18000}, {"unchangedReset", true}});
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        const auto r = QJsonDocument::fromJson(f.read("state.json"))["families"]["gemini"].toObject();
        QCOMPARE(qint64(r["reset"].toDouble()), weeklyReset);
        QVERIFY(qint64(r["claimed"].toDouble()) != weeklyReset);
    }
    void recentWeeklyOrManualPingAlreadyCoversTheMorning() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 28));
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(120); f.recreate(); f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1);
        QVERIFY(f.warmup->state("gemini")["morningStatus"].toString().contains("already active"));
    }
    void dailyTimeChangesAndBackwardClockDoNotRearmToday() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 30));
        f.control({{"session", 1.0}, {"sessionSeconds", 18000}});
        QVERIFY(f.warmup->setMorningEnabled("gemini", true)); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        QVERIFY(f.warmup->setMorningEnabled("gemini", false));
        QVERIFY(f.warmup->setMorningEnabled("gemini", true, "07:00"));
        f.advance(1800); f.warmup->checkDue(); QCOMPARE(f.pings(), 1);
        f.advance(-86400); f.recreate(); f.warmup->checkDue(); QCOMPARE(f.pings(), 1);
        for (const auto &bad : {"6:30", "24:00", "06:60", "06:30Z", "no"})
            QVERIFY(!f.warmup->setMorningEnabled("gemini", true, bad));
        QCOMPARE(f.warmup->state("gemini")["morningTime"].toString(), QString("07:00"));
    }
    void localCalendarFollowsDst_data() {
        QTest::addColumn<QDate>("date"); QTest::addColumn<int>("secondsBetween");
        QTest::newRow("spring-forward") << QDate(2026, 3, 28) << 23 * 3600;
        QTest::newRow("autumn-back") << QDate(2026, 10, 24) << 25 * 3600;
    }
    void localCalendarFollowsDst() {
        QFETCH(QDate, date); QFETCH(int, secondsBetween); AgyFixture f;
        f.localTime(date, QTime(6, 30)); f.control({{"session", 1.0}, {"sessionSeconds", 18000}});
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        const auto before = QDateTime::fromString(f.warmup->state("gemini")["morningNextAt"].toString(), Qt::ISODate);
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto after = QDateTime::fromString(f.warmup->state("gemini")["morningNextAt"].toString(), Qt::ISODate);
        QCOMPARE(after.toTimeZone(f.zone).time(), QTime(6, 30)); QCOMPARE(before.secsTo(after), qint64(secondsBetween));
    }
    void dailyConsentReplacementAndUncertainSendStayPaused() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 30));
        QVERIFY(f.warmup->setMorningEnabled("gemini", true)); f.auth("replacement");
        f.warmup->checkDue(); QVERIFY(f.calls().isEmpty());
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(f.warmup->setEnabled("gemini", false)); // Disabling weekly cannot reauthorize daily.
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        f.control({{"session", 1.0}, {"sessionSeconds", 18000}, {"pingStatus", "WAITING"}});
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        f.advance(86400); f.recreate(); f.warmup->checkDue(); QCOMPARE(f.pings(), 1);
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
    }
    void dailyPersistenceMigrationAndCorruptionFailClosed() {
        AgyFixture f; QVERIFY(f.warmup->setEnabled("gemini", true));
        auto root = QJsonDocument::fromJson(f.read("state.json")).object();
        auto families = root["families"].toObject(); auto r = families["gemini"].toObject();
        r.remove("morning"); families["gemini"] = r; root["families"] = families;
        f.write("state.json", QJsonDocument(root).toJson()); f.recreate();
        QVERIFY(f.warmup->state("gemini")["enabled"].toBool());
        QVERIFY(!f.warmup->state("gemini")["morningEnabled"].toBool());
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        root = QJsonDocument::fromJson(f.read("state.json")).object(); families = root["families"].toObject();
        r = families["gemini"].toObject(); auto m = r["morning"].toObject(); m["enabled"] = "true";
        r["morning"] = m; families["gemini"] = r; root["families"] = families;
        f.write("state.json", QJsonDocument(root).toJson()); f.recreate();
        QVERIFY(!f.warmup->setMorningEnabled("gemini", true)); f.warmup->checkDue(); QVERIFY(f.calls().isEmpty());
    }
    void dailyCannotSendWithoutDurableClaim() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 30));
        QVERIFY(f.warmup->setMorningEnabled("gemini", true));
        QVERIFY(QFile::remove(f.root.filePath("state.json"))); QVERIFY(QDir().mkdir(f.root.filePath("state.json")));
        f.warmup->checkDue(); QVERIFY(f.calls().isEmpty()); QVERIFY(!f.warmup->busy());
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
    }
    void dailyUnexpectedReportedResetPausesInsteadOfClaiming1130() {
        AgyFixture f; f.localTime(QDate(2026, 9, 25), QTime(6, 30));
        f.control({{"session", 1.0}, {"sessionSeconds", 18000}, {"delayKind", "ping"}, {"delay", .3}});
        QVERIFY(f.warmup->setMorningEnabled("gemini", true)); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(f.calls().size() >= 2, 3000);
        f.control({{"unchangedSessionReset", true}, {"sessionSeconds", 3600}});
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(f.warmup->state("gemini")["morningStatus"].toString().contains("not confirmed"));
    }
    void followupRequiresSeparateConsentAndConfirmedMorning() {
        AgyFixture f;
        QVERIFY(!f.warmup->state("gemini")["followupEnabled"].toBool());
        QVERIFY(!f.warmup->setFollowupEnabled("gemini", true));
        f.prepareFollowup();
        QVERIFY(f.calls().isEmpty());
        QVERIFY(f.warmup->state("gemini")["followupNextAt"].toString().isEmpty());
        QVERIFY(!f.warmup->state("gemini")["enabled"].toBool()); // Weekly stays off.
        QVERIFY(f.warmup->setFollowupEnabled("gemini", false));
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 1);
        f.advance(18060); f.warmup->checkDue(); QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), 1);
        // It is safe to opt in later to a still-valid, confirmed morning occurrence.
        QVERIFY(f.warmup->setFollowupEnabled("gemini", true));
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 2);
    }
    void followupUsesActualResetAndStopsAfterSecondPing() {
        AgyFixture f; f.prepareFollowup();
        const auto morningAt = f.now;
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        QCOMPARE(QDateTime::fromString(f.warmup->state("gemini")["followupNextAt"].toString(), Qt::ISODate)
            .toTimeZone(f.zone).time(), QTime(11, 31));
        f.recreate(); f.advance(18059); f.warmup->checkDue(); QVERIFY(!f.warmup->busy());
        f.advance(1); f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 2);
        auto state = f.warmup->state("gemini");
        QVERIFY(state["followupNextAt"].toString().isEmpty());
        QVERIFY(state["followupStatus"].toString().contains("completed"));
        QCOMPARE(QDateTime::fromString(state["sessionResetAt"].toString(), Qt::ISODate)
            .toTimeZone(f.zone).time(), QTime(16, 31));
        const int calls = f.calls().size();
        QVERIFY(f.warmup->setFollowupEnabled("gemini", false));
        QVERIFY(f.warmup->setFollowupEnabled("gemini", true));
        f.recreate(); f.warmup->checkDue(); QCOMPARE(f.calls().size(), calls);
        f.advance(18060); f.warmup->checkDue(); QCOMPARE(f.pings(), 2); QCOMPARE(f.calls().size(), calls);
        f.advance(morningAt + 86400 - f.now); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 3);
        f.advance(18060); f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.pings(), 4); // Next day has its own confirmed morning/reset.
    }
    void followupTracksDelayedMorningDespiteTimeEditsAndTimezoneChange() {
        AgyFixture f; f.prepareFollowup("gemini", QTime(6, 37));
        const auto at = f.now;
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto target = QDateTime::fromString(f.warmup->state("gemini")["followupNextAt"].toString(), Qt::ISODate);
        QCOMPARE(target.toSecsSinceEpoch(), at + 18060);
        QCOMPARE(target.toTimeZone(f.zone).time(), QTime(11, 38));
        QVERIFY(f.warmup->setMorningEnabled("gemini", true, "07:15"));
        f.zone = QTimeZone("UTC"); f.recreate();
        QCOMPARE(QDateTime::fromString(f.warmup->state("gemini")["followupNextAt"].toString(), Qt::ISODate), target);
        f.advance(18059); f.warmup->checkDue(); QVERIFY(!f.warmup->busy());
        f.advance(1); f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 2);
        f.advance(-30); f.recreate(); f.warmup->checkDue(); QCOMPARE(f.pings(), 2);
    }
    void followupPoolsAreIndependentAndMorningDisableCancels_data() {
        QTest::addColumn<bool>("disableGemini");
        QTest::newRow("both-pools") << false;
        QTest::newRow("one-pool-cancelled") << true;
    }
    void followupPoolsAreIndependentAndMorningDisableCancels() {
        QFETCH(bool, disableGemini); AgyFixture f; f.prepareFollowup();
        QVERIFY(f.warmup->setMorningEnabled("third-party", true));
        QVERIFY(f.warmup->setFollowupEnabled("third-party", true));
        for (int n = 0; n < 2; ++n) { f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); }
        QCOMPARE(f.pings(), 2);
        if (disableGemini) {
            QVERIFY(f.warmup->setMorningEnabled("gemini", false));
            QVERIFY(!f.warmup->state("gemini")["followupEnabled"].toBool());
        }
        f.advance(18060);
        for (int n = 0; n < (disableGemini ? 1 : 2); ++n) {
            f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        }
        QCOMPARE(f.read("pings"), disableGemini ? QByteArray("gemini-fixture\nclaude-fixture\nclaude-fixture\n") :
            QByteArray("gemini-fixture\nclaude-fixture\ngemini-fixture\nclaude-fixture\n"));
        f.warmup->checkDue(); QVERIFY(!f.warmup->busy());
    }
    void skippedOrUnconfirmedMorningDoesNotCreateFollowup_data() {
        QTest::addColumn<QString>("mode");
        for (const auto &mode : {"missed", "exhausted", "uncertain", "manual"}) QTest::newRow(mode) << QString(mode);
    }
    void skippedOrUnconfirmedMorningDoesNotCreateFollowup() {
        QFETCH(QString, mode); AgyFixture f; f.prepareFollowup();
        if (mode == "missed") f.advance(601);
        if (mode == "exhausted") f.control({{"weekly", 0.0}});
        if (mode == "uncertain") f.control({{"session", 1.0}, {"sessionSeconds", 18000}, {"pingStatus", "WAITING"}});
        if (mode == "manual") {
            QVERIFY(f.warmup->ping("gemini")); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); f.advance(61);
        }
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QVERIFY(f.warmup->state("gemini")["followupNextAt"].toString().isEmpty());
        const auto sent = f.pings(); f.advance(18060); f.recreate(); f.warmup->checkDue();
        QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), sent);
    }
    void followupSkipsActiveExhaustedOrUnknownQuota_data() {
        QTest::addColumn<QJsonObject>("control");
        QTest::newRow("active") << QJsonObject{{"session", .8}, {"sessionSeconds", 18000}};
        QTest::newRow("rounded-full-active") << QJsonObject{{"session", 1.0}, {"sessionSeconds", 3600}};
        QTest::newRow("weekly-exhausted") << QJsonObject{{"weeklyOverride", 0.0}, {"session", 1.0}, {"sessionSeconds", 18000}};
        QTest::newRow("session-exhausted") << QJsonObject{{"session", 0.0}, {"sessionSeconds", 18000}};
        QTest::newRow("unknown-weekly") << QJsonObject{{"weeklyOverride", QJsonValue::Null}, {"session", 1.0}, {"sessionSeconds", 18000}};
        QTest::newRow("missing-session") << QJsonObject{{"missingSession", true}};
        QTest::newRow("uncertain-reset") << QJsonObject{{"session", 1.0}, {"sessionSeconds", 19000}};
        QTest::newRow("quota-fails") << QJsonObject{{"failKind", "quota"}};
    }
    void followupSkipsActiveExhaustedOrUnknownQuota() {
        QFETCH(QJsonObject, control); AgyFixture f; f.prepareFollowup();
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(18060); f.control(control); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        const auto calls = f.calls().size();
        f.advance(120); f.recreate(); f.warmup->checkDue();
        QVERIFY(!f.warmup->busy()); QCOMPARE(f.calls().size(), calls);
    }
    void followupMissedOrSlowPreflightCannotSendLate_data() {
        QTest::addColumn<bool>("slow");
        QTest::newRow("late-start") << false;
        QTest::newRow("late-after-quota-read") << true;
    }
    void followupMissedOrSlowPreflightCannotSendLate() {
        QFETCH(bool, slow); AgyFixture f; f.prepareFollowup();
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        const auto calls = f.calls().size();
        f.advance(18060 + (slow ? 599 : 600));
        f.control({{"session", 1.0}, {"sessionSeconds", 18000}, {"delayKind", "quota"}, {"delay", .3}});
        f.warmup->checkDue();
        if (slow) { QTRY_VERIFY_WITH_TIMEOUT(f.calls().size() > calls, 3000); f.advance(2); }
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.pings(), 1);
        if (!slow) QCOMPARE(f.calls().size(), calls);
        QVERIFY(f.warmup->state("gemini")["followupNextAt"].toString().isEmpty());
    }
    void followupNeedsDurableClaimAndUnchangedCredentials() {
        AgyFixture f; f.prepareFollowup();
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(18060); f.auth("replacement");
        f.control({{"accountSubject", "different-account"}});
        const auto calls = f.calls().size(); f.warmup->checkDue();
        QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000); QCOMPARE(f.calls().size(), calls);
        QVERIFY(!f.warmup->setFollowupEnabled("gemini", true));
        f.auth(); f.control({});
        QVERIFY(QFile::remove(f.root.filePath("state.json"))); QVERIFY(QDir().mkdir(f.root.filePath("state.json")));
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        QCOMPARE(f.calls().size(), calls); QCOMPARE(f.pings(), 1);
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
    }
    void interruptedFollowupDoesNotReplayOrArmAThirdPing() {
        AgyFixture f; f.prepareFollowup();
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        f.advance(18060); f.control({{"session", 1.0}, {"sessionSeconds", 18000}, {"hangPing", true}});
        f.warmup->checkDue(); QTRY_COMPARE_WITH_TIMEOUT(f.pings(), 2, 3000);
        const auto pid = qint64(f.calls().last()["pid"].toDouble());
        const auto home = f.calls().last()["home"].toString();
        f.recreate(); QVERIFY(::kill(pid, 0) != 0); QVERIFY(!QDir(home).exists());
        QVERIFY(f.warmup->state("gemini")["paused"].toBool());
        QVERIFY(f.warmup->state("gemini")["followupNextAt"].toString().isEmpty());
        f.advance(18060); f.warmup->checkDue(); QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), 2);
    }
    void followupMigrationDoesNotGuessFromOldSessionReset() {
        AgyFixture f; f.prepareFollowup();
        f.warmup->checkDue(); QTRY_VERIFY_WITH_TIMEOUT(!f.warmup->busy(), 5000);
        auto root = QJsonDocument::fromJson(f.read("state.json")).object();
        auto families = root["families"].toObject(); auto r = families["gemini"].toObject();
        r.remove("followup"); families["gemini"] = r; root["families"] = families;
        f.write("state.json", QJsonDocument(root).toJson()); f.recreate();
        QVERIFY(!f.warmup->state("gemini")["followupEnabled"].toBool());
        QVERIFY(f.warmup->setFollowupEnabled("gemini", true));
        f.advance(18060); f.warmup->checkDue(); QVERIFY(!f.warmup->busy()); QCOMPARE(f.pings(), 1);
        QVERIFY(f.warmup->state("gemini")["followupNextAt"].toString().isEmpty());
        root = QJsonDocument::fromJson(f.read("state.json")).object(); families = root["families"].toObject();
        r = families["gemini"].toObject(); auto extra = r["followup"].toObject(); extra["claimedReset"] = 1.5;
        r["followup"] = extra; families["gemini"] = r; root["families"] = families;
        f.write("state.json", QJsonDocument(root).toJson()); f.recreate();
        QVERIFY(!f.warmup->setFollowupEnabled("gemini", true)); QVERIFY(!f.warmup->ping("gemini"));
    }
};

QTEST_GUILESS_MAIN(AntigravityWarmupTests)
#include "tst_antigravity_warmup.moc"
