#include "../DesktopController.h"
#include "../NativeStatusNotifier.h"
#include "../TrayHostMonitor.h"
#include "../TrayMenu.h"
#include "../TrayPopup.h"

#include <QDBusConnectionInterface>
#include <QDBusContext>
#include <QDBusMetaType>
#include <QCheckBox>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QToolButton>
#include <QtTest>
#include <cstdio>
#include <cstdlib>

class EnvironmentScope {
public:
    void set(const QByteArray &key, const QByteArray &value) {
        if (!m_original.contains(key)) m_original.insert(key, qgetenv(key));
        if (value.isNull()) qunsetenv(key); else qputenv(key, value);
    }
    ~EnvironmentScope() {
        for (auto it = m_original.cbegin(); it != m_original.cend(); ++it) {
            if (it.value().isNull()) qunsetenv(it.key()); else qputenv(it.key(), it.value());
        }
    }
private:
    QMap<QByteArray, QByteArray> m_original;
};

class TrayFixture {
public:
    QTemporaryDir root;
    EnvironmentScope environment;
    std::unique_ptr<DesktopController> controller;

    TrayFixture() {
        environment.set("HOME", root.path().toUtf8());
        environment.set("CODEX_HOME", root.filePath("codex").toUtf8());
        environment.set("CODEX_AUTH_FILE", QByteArray());
        environment.set("XDG_CONFIG_HOME", root.filePath("config").toUtf8());
        environment.set("XDG_DATA_HOME", root.filePath("data").toUtf8());
        environment.set("XDG_CACHE_HOME", root.filePath("cache").toUtf8());
        environment.set("XDG_STATE_HOME", root.filePath("state").toUtf8());
        environment.set("TRAY_FIXTURE_HOME", root.path().toUtf8());
        QDir().mkpath(root.filePath("codex"));
        QDir().mkpath(root.filePath("config/codexbar"));
        for (const auto &name : {"auth.json", "auth-office.json", "auth-iremizov.json", "auth-iremizov2.json",
                "auth-iremizov3.json", "auth-iremizov4.json", "auth-iremizov5.json"})
            write(QString("codex/") + name, "{}");
        write("config/codexbar/linux.json", R"({"provider":"custom","providerOrder":["codex","antigravity"],"showStatus":false})");
        write("fake-cli", R"PY(#!/usr/bin/python3
import datetime,json,os,pathlib,sys,time
root=pathlib.Path(os.environ['TRAY_FIXTURE_HOME'])
args=sys.argv[1:]
if args[0]=='config':
    print(json.dumps([{'provider':p,'displayName':p.title()} for p in ['codex','antigravity','claude','fireworks']]))
    sys.exit(0)
provider=args[args.index('--provider')+1] if '--provider' in args else 'codex'
auth=os.environ.get('CODEX_AUTH_FILE','auth.json')
state=json.loads((root/'control.json').read_text()) if (root/'control.json').exists() else {}
with (root/'calls').open('a') as f: f.write(provider+':'+auth+'\n')
time.sleep(state.get('delay',0))
if state.get('invalid') or state.get('failProvider')==provider:
    print('broken'); sys.exit(1)
reset=(datetime.datetime.now(datetime.timezone.utc)+datetime.timedelta(days=3,hours=5)).isoformat()
values={'auth.json':0,'auth-office.json':3,'auth-iremizov.json':11,'auth-iremizov2.json':29,
        'auth-iremizov3.json':48,'auth-iremizov4.json':76,'auth-iremizov5.json':92}
left=state.get('remaining',values.get(auth,65))
usage={'updatedAt':datetime.datetime.now(datetime.timezone.utc).isoformat(),
       'primary':{'usedPercent':100-left,'windowMinutes':10080,'resetsAt':reset}}
if auth in state.get('plans',{}):
    usage['identity']={'loginMethod':state['plans'][auth]}
if provider=='antigravity':
    usage['extraRateWindows']=[{'id':'antigravity-quota-summary-'+k,'title':name,
        'window':{'usedPercent':100-left,'windowMinutes':minutes,'resetsAt':
          (datetime.datetime.now(datetime.timezone.utc)+datetime.timedelta(hours=3,minutes=38)).isoformat() if minutes==300 else reset}}
        for k,name,left,minutes in [('gemini-5h','Gemini 5-hour',95,300),('gemini-weekly','Gemini weekly',48,10080),
                                  ('3p-5h','Claude/GPT 5-hour',99,300),('3p-weekly','Claude/GPT weekly',83,10080)]]
    if state.get('argon'):
        usage['extraRateWindows'].insert(2, {'id':'antigravity-quota-summary-gemini-argon-wtu-weekly',
            'title':'Gemini 4 Argon weekly','window':{'usedPercent':100-state.get('argonRemaining',87),'windowMinutes':10080,
            'resetsAt':(datetime.datetime.now(datetime.timezone.utc)+datetime.timedelta(days=6)).isoformat()}})
if provider=='antigravity' and state.get('unstarted'):
    for extra in usage['extraRateWindows']:
        if extra['id'].endswith('3p-5h'):
            extra['window']={'usedPercent':0,'windowMinutes':300,'resetDescription':'Quota available · timer starts on use'}
if provider=='antigravity' and state.get('weeklyExhausted'):
    for extra in usage['extraRateWindows']:
        if extra['id'].endswith('3p-5h'):
            extra['usageKnown']=False
            extra['window']={'usedPercent':0,'windowMinutes':300}
        if extra['id'].endswith('3p-weekly'):extra['window']['usedPercent']=100
if provider=='fireworks':
    usage={'providerCost':{'used':23.45,'limit':0,'currencyCode':'USD','period':'Last 30 days'}}
print(json.dumps([{'provider':provider,'usage':usage}]))
)PY");
        QFile::setPermissions(root.filePath("fake-cli"), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        controller = std::make_unique<DesktopController>(root.filePath("fake-cli"), nullptr, [](const QString &, AntigravityAccountCallback callback) { callback("fixture-google-subject", {}); });
    }
    void write(const QString &path, const QByteArray &data) {
        QFile file(root.filePath(path));
        if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size()) qFatal("Fixture write failed");
    }
    int calls() const {
        QFile file(root.filePath("calls"));
        return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
    }
    bool ready() const { return !controller->busy() && controller->entries().size() == 2; }
};

class VisibilityRecorder : public QObject {
public:
    int shows = 0, hides = 0, closes = 0;
    bool eventFilter(QObject *, QEvent *event) override {
        if (event->type() == QEvent::Show) ++shows;
        if (event->type() == QEvent::Hide) ++hides;
        if (event->type() == QEvent::Close) ++closes;
        return false;
    }
};

class FakeWatcher : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.StatusNotifierWatcher")
    Q_PROPERTY(bool IsStatusNotifierHostRegistered READ hostRegistered)
    Q_PROPERTY(int ProtocolVersion READ protocolVersion)
public:
    QStringList registrations;
    QList<QPair<QString, QString>> endpoints;
    bool hostRegistered() const { return true; }
    int protocolVersion() const { return 0; }
public slots:
    void RegisterStatusNotifierItem(const QString &name) {
        registrations.append(name);
        endpoints.append(name.startsWith('/') ? qMakePair(message().service(), name) :
            qMakePair(name, QString("/StatusNotifierItem")));
    }
};

using ExtensionMap = QMap<QString, QVariantMap>;
class FakeExtensions : public QObject, protected QDBusContext {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.gnome.Shell.Extensions")
public:
    QString root;
    int state = 2, reads = 0, failures = 0, delay = 0;
    void setState(int value) {
        state = value;
        emit ExtensionStateChanged("fixture@codexbar", {{"state", state}, {"path", root}});
    }
public slots:
    ExtensionMap ListExtensions() {
        ++reads;
        if (failures > 0) {
            --failures;
            sendErrorReply("org.gnome.Shell.NotReady", "Synthetic startup failure");
            return {};
        }
        const ExtensionMap result{{"fixture@codexbar", {{"state", state}, {"path", root}}}};
        if (delay > 0) {
            const auto request = message();
            const auto bus = connection();
            setDelayedReply(true);
            const auto wait = delay;
            delay = 0;
            QTimer::singleShot(wait, this, [bus, request, result] {
                bus.send(request.createReply(QVariant::fromValue(result)));
            });
        }
        return result;
    }
signals:
    void ExtensionStateChanged(const QString &uuid, const QVariantMap &info);
};

class TrayTests : public QObject {
    Q_OBJECT
public:
    // QtTest calls initMain before constructing QApplication. Fixture-level
    // overrides happen too late to isolate GTK/Qt accessibility initialization.
    static void initMain() {
        const auto root = qEnvironmentVariable("CODEXBAR_TEST_RUNTIME_ROOT");
        const auto runtime = QFileInfo(qEnvironmentVariable("XDG_RUNTIME_DIR")).canonicalFilePath();
        if (root.isEmpty() || runtime.isEmpty() || runtime != QFileInfo(root + "/runtime").canonicalFilePath() ||
                qEnvironmentVariable("CODEXBAR_TEST_PRIVATE_BUS") != "1" ||
                qEnvironmentVariable("CODEXBAR_TEST_PRIVATE_DISPLAY") != "1") {
            std::fputs("Run via python3 Integrations/Linux/tests/run_isolated_gui.py -- ./tst_tray\n", stderr);
            std::exit(2);
        }
    }
private slots:
    void lateHostSwitchesRunningAppWithoutDuplicateTrayOrProviderQueries() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        fixture.environment.set("CODEXBAR_TRAY_MODE", "auto");
        fixture.environment.set("XDG_CURRENT_DESKTOP", "ubuntu:GNOME");
        QVERIFY(QDir().mkpath(fixture.root.filePath("extension/interfaces-xml")));
        fixture.write("extension/interfaces-xml/StatusNotifierItem.xml", "XClevoPreferActivate");
        fixture.write("extension/indicatorStatusIcon.js", "clevoPreferActivate");
        qDBusRegisterMetaType<ExtensionMap>();
        auto bus = QDBusConnection::sessionBus();
        FakeExtensions extensions;
        extensions.root = fixture.root.filePath("extension");
        FakeWatcher watcher;
        QVERIFY(bus.registerObject("/org/gnome/Shell/Extensions", &extensions,
            QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals));
        QVERIFY(bus.registerService("org.gnome.Shell.Extensions"));
        QVERIFY(bus.registerObject("/StatusNotifierWatcher", &watcher,
            QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllProperties));
        QVERIFY(bus.registerService("org.kde.StatusNotifierWatcher"));
        const auto cleanupBus = qScopeGuard([&] {
            bus.unregisterService("org.kde.StatusNotifierWatcher");
            bus.unregisterObject("/StatusNotifierWatcher");
            bus.unregisterService("org.gnome.Shell.Extensions");
            bus.unregisterObject("/org/gnome/Shell/Extensions");
        });
        QProcess child;
        child.start(QFileInfo(qEnvironmentVariable("CODEXBAR_LINUX_BINARY", ".local/linux-build/codexbar-linux")).absoluteFilePath(),
            {"--background", "--cli", fixture.root.filePath("fake-cli")});
        QVERIFY(child.waitForStarted());
        const auto cleanupChild = qScopeGuard([&] { child.terminate(); child.waitForFinished(3000); });
        const auto native = QString("org.kde.StatusNotifierItem-%1-1").arg(child.processId());
        QTRY_VERIFY_WITH_TIMEOUT(extensions.reads > 0 && !watcher.endpoints.isEmpty(), 5000);
        QVERIFY(!bus.interface()->isServiceRegistered(native));
        const auto fallback = watcher.endpoints.first();
        QTest::qWait(300);
        const auto calls = fixture.calls();
        extensions.setState(1);
        QTRY_VERIFY_WITH_TIMEOUT(bus.interface()->isServiceRegistered(native), 5000);
        QTRY_VERIFY(watcher.registrations.contains(native));
        auto request = QDBusMessage::createMethodCall(fallback.first, fallback.second,
            "org.freedesktop.DBus.Properties", "GetAll");
        request << QString("org.kde.StatusNotifierItem");
        QDBusPendingCallWatcher removed(bus.asyncCall(request));
        QTRY_VERIFY(removed.isFinished());
        QVERIFY(QDBusPendingReply<QVariantMap>(removed).isError());
        request = QDBusMessage::createMethodCall(native, "/StatusNotifierItem",
            "org.freedesktop.DBus.Properties", "GetAll");
        request << QString("org.kde.StatusNotifierItem");
        QDBusPendingCallWatcher properties(bus.asyncCall(request));
        QTRY_VERIFY(properties.isFinished());
        QVERIFY(QDBusPendingReply<QVariantMap>(properties).value().value("XClevoPreferActivate").toBool());
        const int registrations = watcher.registrations.size();
        extensions.setState(1);
        QTest::qWait(300);
        QCOMPARE(watcher.registrations.size(), registrations);
        extensions.setState(2);
        QTRY_VERIFY(!bus.interface()->isServiceRegistered(native));
        QTRY_VERIFY(watcher.registrations.size() > registrations);
        extensions.setState(1);
        QTRY_VERIFY(bus.interface()->isServiceRegistered(native));
        QCOMPARE(child.state(), QProcess::Running);
        QCOMPARE(fixture.calls(), calls);
    }

    void hostProbeRetriesTransientErrorsAndIgnoresStaleReplies() {
        TrayFixture fixture;
        fixture.environment.set("CODEXBAR_TRAY_MODE", "auto");
        fixture.environment.set("XDG_CURRENT_DESKTOP", "GNOME");
        QVERIFY(QDir().mkpath(fixture.root.filePath("extension/interfaces-xml")));
        fixture.write("extension/interfaces-xml/StatusNotifierItem.xml", "XClevoPreferActivate");
        fixture.write("extension/indicatorStatusIcon.js", "clevoPreferActivate");
        TrayHostMonitor monitor;
        FakeExtensions extensions;
        extensions.root = fixture.root.filePath("extension");
        extensions.state = 1; extensions.failures = 1;
        // Keep the fake server on a separate connection: Qt's local-call
        // shortcut cannot model an asynchronous delayed reply on its own bus.
        auto bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "tray-host-fixture");
        QVERIFY(bus.registerObject("/org/gnome/Shell/Extensions", &extensions,
            QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals));
        QVERIFY(bus.registerService("org.gnome.Shell.Extensions"));
        const auto cleanup = qScopeGuard([&] {
            bus.unregisterService("org.gnome.Shell.Extensions");
            bus.unregisterObject("/org/gnome/Shell/Extensions");
            QDBusConnection::disconnectFromBus("tray-host-fixture");
        });
        monitor.start();
        QTRY_VERIFY_WITH_TIMEOUT(monitor.supportsPopup(), 4000);
        const int reads = extensions.reads;
        QTest::qWait(1100);
        QCOMPARE(extensions.reads, reads); // No steady-state polling.
        // The old active snapshot cannot win a subsequent disable signal.
        extensions.delay = 250; extensions.setState(1);
        QTRY_VERIFY(extensions.reads > reads);
        extensions.setState(2);
        QTRY_VERIFY(!monitor.supportsPopup());
        extensions.setState(1);
        QTRY_VERIFY(monitor.supportsPopup());
        // Unrelated source files alone must not opt an unpatched host in.
        fixture.write("extension/indicatorStatusIcon.js", "unpatched host");
        extensions.setState(1);
        QTRY_VERIFY(!monitor.supportsPopup());
    }

    void explicitMenuModeNeverQueriesExtensions() {
        EnvironmentScope env;
        env.set("CODEXBAR_TRAY_MODE", "menu");
        env.set("XDG_CURRENT_DESKTOP", "GNOME");
        TrayHostMonitor monitor;
        QSignalSpy changes(&monitor, &TrayHostMonitor::changed);
        monitor.start();
        QTest::qWait(200);
        QVERIFY(!monitor.supportsPopup());
        QCOMPARE(changes.size(), 0);
    }

    void unknownRowsDoNotAutoFetch() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        const int calls = fixture.calls();
        TrayPopup popup(*fixture.controller);
        popup.toggleAt({390, 10});
        QVERIFY(popup.isVisible());
        auto *pending = popup.findChild<QWidget *>("quota-row:codex:auth-office.json");
        QVERIFY(pending);
        QCOMPARE(pending->property("quotaRemaining").toInt(), -1);
        QCOMPARE(pending->property("checking").toBool(), false);
        for (int i = 0; i < 20; ++i) popup.syncNow();
        QTest::qWait(100);
        QCOMPARE(fixture.calls(), calls);
        popup.toggleAt({390, 10});
        QVERIFY(!popup.isVisible());
    }

    void panelIsNonModalAndFocusLossKeepsItVisible() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        TrayPopup popup(*fixture.controller);
        QCOMPARE(popup.windowType(), Qt::Tool);
        QCOMPARE(popup.windowModality(), Qt::NonModal);
        popup.toggleAt({390, 10});
        QVERIFY(popup.isVisible());
        QVERIFY(QApplication::activePopupWidget() != &popup);
        QEvent deactivate(QEvent::WindowDeactivate);
        QApplication::sendEvent(&popup, &deactivate);
        QVERIFY(popup.isVisible()); // A screenshot tool taking focus is not an outside click.
        popup.hide();
    }

    void popupRetainsRowsFocusAndScrollDuringUpdates() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        TrayPopup popup(*fixture.controller);
        VisibilityRecorder recorder;
        popup.installEventFilter(&recorder);
        popup.toggleAt({390, 10});
        QTest::qWait(30);
        auto *office = popup.findChild<QWidget *>("quota-row:codex:auth-office.json");
        QString antigravityKey;
        for (const auto &entry : fixture.controller->usageEntries())
            if (entry.toMap().value("provider") == "antigravity") antigravityKey = entry.toMap().value("accountKey").toString();
        auto *antigravity = popup.findChild<QWidget *>("quota-row:antigravity:" + antigravityKey + ":antigravity-quota-summary-gemini-weekly");
        QVERIFY(office);
        QVERIFY(antigravity);
        QVERIFY(antigravity->isEnabled());
        for (auto *label : antigravity->findChildren<QLabel *>()) QVERIFY(label->isEnabled());
        for (auto *bar : antigravity->findChildren<QProgressBar *>()) QCOMPARE(bar->height(), 5);
        auto *settings = popup.findChild<QPushButton *>("settings");
        QVERIFY(settings);
        settings->setFocus();
        popup.setFixedHeight(320);
        auto *scroll = popup.findChild<QScrollArea *>("quotaScroll");
        QVERIFY(scroll);
        QTest::qWait(30);
        QVERIFY(scroll->verticalScrollBar()->maximum() > 0);
        scroll->verticalScrollBar()->setValue(50);
        const int scrollPosition = scroll->verticalScrollBar()->value();
        const auto geometry = popup.geometry();
        fixture.write("control.json", R"({"delay":0.25})");
        QVERIFY(fixture.controller->checkAllCodexAuthFiles());
        popup.syncNow();
        QVERIFY(office->property("checking").toBool());
        QVERIFY(!antigravity->property("checking").toBool());
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        popup.syncNow();
        QCOMPARE(popup.findChild<QWidget *>(office->objectName()), office);
        QCOMPARE(popup.findChild<QWidget *>(antigravity->objectName()), antigravity);
        QCOMPARE(office->property("quotaRemaining").toInt(), 3);
        QCOMPARE(popup.geometry(), geometry);
        QCOMPARE(scroll->verticalScrollBar()->value(), scrollPosition);
        QCOMPARE(QApplication::focusWidget(), settings);
        QCOMPARE(recorder.shows, 1);
        QCOMPARE(recorder.hides, 0);
        QCOMPARE(recorder.closes, 0);
        // A failed single-account refresh must not drop either provider or close.
        fixture.write("control.json", R"({"invalid":true})");
        QVERIFY(fixture.controller->checkCodexAuthFile("auth-office.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        popup.syncNow();
        QCOMPARE(office->property("quotaRemaining").toInt(), 3);
        QCOMPARE(popup.findChild<QWidget *>(antigravity->objectName()), antigravity);
        QCOMPARE(recorder.hides, 0);
        QTest::keyClick(&popup, Qt::Key_Escape);
        QTRY_VERIFY(!popup.isVisible());
    }

    void scopedAntigravityRefreshKeepsCodexAndItsSelection() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        QVERIFY(fixture.controller->checkCodexAuthFile("auth-office.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        const auto codex = fixture.controller->codexAuthFiles();
        QVERIFY(fixture.controller->checkProvider("antigravity"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        QCOMPARE(fixture.controller->codexAuthFiles(), codex);
        QCOMPARE(fixture.controller->usageEntries().size(), 8);
        QVERIFY(!fixture.controller->checkProvider("unconfigured;command"));
    }

    void oldParallelResultsCannotReplaceNewProvider() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        fixture.write("control.json", R"({"delay":0.25})");
        QVERIFY(fixture.controller->checkAllCodexAuthFiles());
        QVERIFY(fixture.controller->saveSettings({{"provider", "claude"}}));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy() && fixture.controller->entries().size() == 1, 4000);
        QCOMPARE(fixture.controller->entries().first().toMap().value("provider").toString(), QString("claude"));
    }

    void fallbackMenuKeepsActionsAndReadableAntigravityRows() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        TrayMenu menu(*fixture.controller);
        menu.syncNow();
        const auto actions = menu.actions();
        auto *google = menu.findChild<QAction *>("antigravity:quota:0");
        QVERIFY(google);
        QVERIFY(google->isEnabled());
        VisibilityRecorder recorder;
        menu.installEventFilter(&recorder);
        menu.popup({30, 30});
        menu.setActiveAction(google);
        for (int i = 0; i < 30; ++i) {
            fixture.controller->changed();
            menu.syncNow();
        }
        QCOMPARE(menu.actions(), actions);
        QCOMPARE(menu.activeAction(), google);
        QCOMPARE(recorder.hides, 0);
        QCOMPARE(recorder.shows, 1);
        QCOMPARE(fixture.calls(), 2);
        menu.hide();
    }

    void placementClampsAcrossScreens() {
        for (const auto &screen : {QRect(0, 30, 1920, 1050), QRect(-1920, 0, 1920, 1080), QRect(0, 0, 340, 500)}) {
            for (const auto &point : {screen.topLeft(), screen.topRight(), screen.bottomLeft(), screen.bottomRight()}) {
                const auto result = TrayPopup::placedGeometry(screen, point, {740, 720});
                QVERIFY(screen.contains(result));
                QCOMPARE(result.width(), qMin(screen.width(), 740));
                QCOMPARE(result.height(), qMin(screen.height(), 720));
            }
        }
    }

    void outsideClickDismissesPopup() {
        if (qEnvironmentVariable("CODEXBAR_TEST_PRIVATE_DISPLAY") != "1") QSKIP("Requires isolated Xvfb display");
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        QWidget outside;
        outside.setGeometry(0, 820, 200, 200);
        outside.show();
        TrayPopup popup(*fixture.controller);
        popup.toggleAt({500, 20});
        QTRY_VERIFY(popup.isVisible());
        QProcess click;
        click.start("xdotool", {"mousemove", "--sync", "30", "920", "click", "1"});
        QTRY_VERIFY_WITH_TIMEOUT(click.state() == QProcess::NotRunning, 3000);
        QCOMPARE(click.exitCode(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(!popup.isVisible(), 3000);
    }

    void syntheticPreviewHasColoredRows() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        QVERIFY(fixture.controller->checkAllCodexAuthFiles());
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        TrayPopup popup(*fixture.controller);
        popup.toggleAt({400, 10});
        QTest::qWait(80);
        auto *red = popup.findChild<QWidget *>("quota-row:codex:auth-office.json");
        auto *green = popup.findChild<QWidget *>("quota-row:codex:auth-iremizov5.json");
        QVERIFY(red);
        QVERIFY(green);
        const auto redImage = red->grab().toImage();
        const auto greenImage = green->grab().toImage();
        QCOMPARE(redImage.pixelColor(3, 40), QColor("#fbe7e5"));
        QCOMPARE(greenImage.pixelColor(3, 40), QColor("#e3f2e9"));
        const auto preview = qEnvironmentVariable("CODEXBAR_TRAY_PREVIEW");
        if (!preview.isEmpty()) QVERIFY(popup.grab().save(preview));
        popup.hide();
    }


    void mergedPoolsRemoveArgonAndShowUnstartedThirdPartyWindow() {
        TrayFixture fixture; QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        fixture.write("control.json", R"({"argon":true})");
        QVERIFY(fixture.controller->checkProvider("antigravity"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        QString accountKey;
        for (const auto &entry : fixture.controller->usageEntries())
            if (entry.toMap().value("provider") == "antigravity") accountKey = entry.toMap().value("accountKey").toString();
        const auto prefix = "quota-row:antigravity:" + accountKey + ":antigravity-quota-summary-";
        TrayPopup popup(*fixture.controller); popup.toggleAt({400, 12});
        QTRY_VERIFY(popup.isVisible()); popup.syncNow();
        auto *shared = popup.findChild<QWidget *>(prefix + "gemini-weekly");
        QVERIFY(shared);
        fixture.write("control.json", R"({"unstarted":true})");
        QVERIFY(fixture.controller->checkProvider("antigravity"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        popup.syncNow(); QTest::qWait(60);
        auto *thirdParty = popup.findChild<QWidget *>(prefix + "3p-5h");
        QVERIFY(thirdParty);
        QCOMPARE(popup.findChild<QWidget *>(prefix + "gemini-weekly"), shared);
        QVERIFY(!popup.findChild<QWidget *>(prefix + "gemini-argon-wtu-weekly"));
        QCOMPARE(thirdParty->findChild<QLabel *>("quota-value")->text(), QString("100%"));
        auto *note = thirdParty->findChild<QLabel *>("quota-note"); QVERIFY(note);
        QVERIFY(note->text().contains("Quota available · timer starts on use"));
        QVERIFY(!note->text().contains("Reset due"));
        QVERIFY(note->height() >= note->heightForWidth(note->width()));
        const auto preview = qEnvironmentVariable("CODEXBAR_UNUSED_QUOTA_PREVIEW");
        if (!preview.isEmpty()) QVERIFY(popup.grab().save(preview));
    }

    void exhaustedWeeklyHidesInactiveSessionAndRecoveryRestoresIt() {
        TrayFixture fixture; QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        QString accountKey;
        for (const auto &entry : fixture.controller->usageEntries())
            if (entry.toMap().value("provider") == "antigravity") accountKey = entry.toMap().value("accountKey").toString();
        const auto prefix = "quota-row:antigravity:" + accountKey + ":antigravity-quota-summary-";
        TrayPopup popup(*fixture.controller); popup.toggleAt({400, 12});
        QTRY_VERIFY(popup.isVisible()); popup.syncNow();
        auto *weekly = popup.findChild<QWidget *>(prefix + "3p-weekly"); QVERIFY(weekly);
        QVERIFY(popup.findChild<QWidget *>(prefix + "3p-5h"));
        fixture.write("control.json", R"({"weeklyExhausted":true})");
        QVERIFY(fixture.controller->checkProvider("antigravity"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000); popup.syncNow(); QTest::qWait(50);
        QVERIFY(!popup.findChild<QWidget *>(prefix + "3p-5h"));
        QCOMPARE(popup.findChild<QWidget *>(prefix + "3p-weekly"), weekly);
        QCOMPARE(weekly->findChild<QLabel *>("quota-value")->text(), QString("0%"));
        for (const auto &entry : fixture.controller->usageEntries()) {
            const auto e = entry.toMap();
            if (e.value("provider") != "antigravity") continue;
            QVERIFY(!e.value("stale").toBool()); QVERIFY(e.value("error").toString().isEmpty());
            QCOMPARE(e.value("windows").toList().size(), 3);
        }
        fixture.write("control.json", R"({"unstarted":true})");
        QVERIFY(fixture.controller->checkProvider("antigravity"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000); popup.syncNow(); QTest::qWait(50);
        auto *session = popup.findChild<QWidget *>(prefix + "3p-5h"); QVERIFY(session);
        QCOMPARE(session->findChild<QLabel *>("quota-value")->text(), QString("100%"));
        QCOMPARE(popup.findChild<QWidget *>(prefix + "3p-weekly"), weekly);
        QVERIFY(session->findChild<QLabel *>("quota-note")->text().contains("timer starts on use"));
    }

    void argonWeeklyCardHasIndependentWeeklyPingControls() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        fixture.write("control.json", R"({"argon":true})");
        QVERIFY(fixture.controller->checkProvider("antigravity"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        QString accountKey;
        for (const auto &entry : fixture.controller->usageEntries())
            if (entry.toMap().value("provider") == "antigravity") accountKey = entry.toMap().value("accountKey").toString();
        const auto prefix = "quota-row:antigravity:" + accountKey + ":antigravity-quota-summary-";
        const int calls = fixture.calls();
        TrayPopup popup(*fixture.controller);
        popup.toggleAt({400, 10});
        QTest::qWait(80);
        auto *shared = popup.findChild<QWidget *>(prefix + "gemini-weekly");
        auto *argon = popup.findChild<QWidget *>(prefix + "gemini-argon-wtu-weekly");
        QVERIFY(shared); QVERIFY(argon); QVERIFY(shared != argon);
        QCOMPARE(shared->property("quotaRemaining").toInt(), 48);
        QCOMPARE(argon->property("quotaRemaining").toInt(), 87);
        QLabel *title = nullptr;
        for (auto *label : argon->findChildren<QLabel *>())
            if (label->text() == "Gemini 4 Argon weekly") title = label;
        QVERIFY(title); QVERIFY(title->isVisible());
        QVERIFY(title->height() >= title->fontMetrics().boundingRect(
            QRect(0, 0, title->width(), 10000), Qt::TextWordWrap, title->text()).height());
        QVERIFY(shared->findChild<QCheckBox *>("auto-ping")->isVisible());
        QVERIFY(argon->findChild<QCheckBox *>("auto-ping")->isVisible());
        QVERIFY(!argon->findChild<QCheckBox *>("auto-ping")->isChecked());
        QVERIFY(argon->findChild<QToolButton *>("ping")->isVisible());
        QVERIFY(argon->findChild<QToolButton *>("ping")->toolTip().contains("gemini-4-argon-low"));
        QVERIFY(!argon->findChild<QCheckBox *>("followup-ping")->isVisible());
        QVERIFY(argon->findChild<QLabel *>("quota-note")->text().contains("Weekly auto: off"));
        TrayMenu menu(*fixture.controller);
        menu.syncNow();
        int argonLabels = 0, sharedLabels = 0;
        for (const auto *action : menu.actions()) {
            argonLabels += action->text().contains("Gemini 4 Argon weekly");
            sharedLabels += action->text().contains("Gemini weekly");
        }
        QCOMPARE(argonLabels, 1); QCOMPARE(sharedLabels, 1);
        QCOMPARE(fixture.calls(), calls);
        fixture.write("control.json", R"({"argon":true,"argonRemaining":100})");
        QVERIFY(fixture.controller->checkProvider("antigravity"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        popup.syncNow(); QTest::qWait(60);
        QCOMPARE(argon->property("quotaRemaining").toInt(), 100);
        QVERIFY(title->height() >= title->fontMetrics().boundingRect(
            QRect(0, 0, title->width(), 10000), Qt::TextWordWrap, title->text()).height());

        fixture.write("control.json", R"({"argon":true,"argonRemaining":99.9849})");
        QVERIFY(fixture.controller->checkProvider("antigravity"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        popup.syncNow(); QTest::qWait(60);
        auto *amount = argon->findChild<QLabel *>("quota-value"); QVERIFY(amount);
        QCOMPARE(amount->text(), QString(">99%"));
        QVERIFY(amount->toolTip().contains("99.9849%"));
        QVERIFY(title->height() >= title->fontMetrics().boundingRect(
            QRect(0, 0, title->width(), 10000), Qt::TextWordWrap, title->text()).height());
        const auto preview = qEnvironmentVariable("CODEXBAR_ARGON_PREVIEW");
        if (!preview.isEmpty()) QVERIFY(popup.grab().save(preview));
    }

    void subscriptionTintsUpdateAccountNamesWithoutChangingQuotaColors() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        fixture.write("control.json", R"({"plans":{"auth.json":"pro","auth-office.json":"plus","auth-iremizov2.json":"free"}})");
        QVERIFY(fixture.controller->checkAllCodexAuthFiles());
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        TrayPopup popup(*fixture.controller);
        popup.toggleAt({400, 10});
        QTest::qWait(80);
        auto *pro = popup.findChild<QWidget *>("quota-row:codex:auth.json");
        auto *plus = popup.findChild<QWidget *>("quota-row:codex:auth-office.json");
        auto *free = popup.findChild<QWidget *>("quota-row:codex:auth-iremizov2.json");
        auto *unknown = popup.findChild<QWidget *>("quota-row:codex:auth-iremizov.json");
        QVERIFY(pro && plus && free && unknown);
        auto *proTitle = pro->findChild<QLabel *>("account-title");
        auto *plusTitle = plus->findChild<QLabel *>("account-title");
        auto *freeTitle = free->findChild<QLabel *>("account-title");
        auto *unknownTitle = unknown->findChild<QLabel *>("account-title");
        QVERIFY(proTitle && plusTitle && freeTitle && unknownTitle);
        QCOMPARE(proTitle->palette().color(QPalette::WindowText), QColor("#285a85"));
        QCOMPARE(plusTitle->palette().color(QPalette::WindowText), QColor("#3c6094"));
        QCOMPARE(freeTitle->palette().color(QPalette::WindowText), QColor("#58677a"));
        QCOMPARE(unknownTitle->palette().color(QPalette::WindowText), QColor("#203148"));
        QCOMPARE(proTitle->toolTip(), QString("default · Pro"));
        QCOMPARE(freeTitle->accessibleDescription(), QString("Free"));
        QCOMPARE(unknownTitle->toolTip(), unknownTitle->text());
        const auto surface = pro->grab().toImage().pixelColor(3, 40);
        QCOMPARE(surface, QColor("#fbe7e5"));
        auto *bar = pro->findChild<QProgressBar *>();
        QVERIFY(bar);
        const auto quotaStyle = bar->styleSheet();
        const int calls = fixture.calls();
        popup.syncNow();
        QCOMPARE(fixture.calls(), calls);
        const auto preview = qEnvironmentVariable("CODEXBAR_PLAN_PREVIEW");
        if (!preview.isEmpty()) QVERIFY(popup.grab().save(preview));

        fixture.write("control.json", R"({"plans":{"auth.json":"free"}})");
        QVERIFY(fixture.controller->checkCodexAuthFile("auth.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        popup.syncNow();
        QCOMPARE(pro->findChild<QLabel *>("account-title"), proTitle);
        QCOMPARE(proTitle->palette().color(QPalette::WindowText), QColor("#58677a"));
        QCOMPARE(proTitle->toolTip(), QString("default · Free"));
        QCOMPARE(pro->grab().toImage().pixelColor(3, 40), surface);
        QCOMPARE(bar->styleSheet(), quotaStyle);
        QCOMPARE(plusTitle->palette().color(QPalette::WindowText), QColor("#3c6094"));
    }

    void dashboardSubscriptionTintsFollowPaletteAndProvider() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        QQmlEngine engine;
        engine.rootContext()->setContextProperty("desktop", fixture.controller.get());
        QQmlComponent component(&engine);
        component.setData(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import \"qrc:/qml\"\n"
            "UsageCard {\n"
            "    property bool dark: false\n"
            "    width: 360\n"
            "    palette.window: dark ? '#202530' : '#f6f8fb'\n"
            "    palette.text: dark ? '#e5e9ef' : '#203148'\n"
            "    entry: ({provider: 'codex', authFile: 'auth.json', accountLabel: 'Example', plan: 'pro', windows: []})\n"
            "}\n", QUrl("qrc:/plan-preview.qml"));
        QScopedPointer<QObject> card(component.create());
        QVERIFY2(card, qPrintable(component.errorString()));
        auto *title = card->findChild<QObject *>("account-title");
        QVERIFY(title);
        QCOMPARE(title->property("color").value<QColor>(), QColor("#285a85"));
        card->setProperty("dark", true);
        QCOMPARE(title->property("color").value<QColor>(), QColor("#a9c6ea"));
        card->setProperty("entry", QVariantMap{{"provider", "codex"}, {"authFile", "auth.json"},
            {"accountLabel", "Example"}, {"plan", "unknown"}, {"windows", QVariantList{}}});
        QCOMPARE(title->property("color").value<QColor>(), QColor("#e5e9ef"));
        card->setProperty("entry", QVariantMap{{"provider", "antigravity"}, {"plan", "pro"}, {"windows", QVariantList{}}});
        QCOMPARE(title->property("color").value<QColor>(), QColor("#e5e9ef"));
        card->setProperty("dark", false);
        QCOMPARE(title->property("color").value<QColor>(), QColor("#203148"));
    }

    void settingsReorderAccountsAndRetainPopupCards() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        QVERIFY(fixture.controller->checkAllCodexAuthFiles());
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        const auto selected = fixture.controller->settings().value("codexAuthFile");
        const int calls = fixture.calls();
        TrayPopup popup(*fixture.controller);
        popup.toggleAt({400, 10});
        QTRY_VERIFY(popup.isVisible());
        auto *defaultTile = popup.findChild<QWidget *>("quota-row:codex:auth.json");
        auto *mainTile = popup.findChild<QWidget *>("quota-row:codex:auth-iremizov.json");
        auto *officeTile = popup.findChild<QWidget *>("quota-row:codex:auth-office.json");
        auto *altTile = popup.findChild<QWidget *>("quota-row:codex:auth-iremizov2.json");
        QVERIFY(defaultTile && mainTile && officeTile && altTile);
        QVERIFY(defaultTile->y() > officeTile->y());

        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("desktop", fixture.controller.get());
        engine.load(QUrl("qrc:/qml/SettingsWindow.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *preferences = engine.rootObjects().first();
        preferences->setProperty("section", 1);
        preferences->setProperty("visible", true);
        QTest::qWait(50);
        const auto findControl = [&](const QString &name) -> QQuickItem * {
            QList<QQuickItem *> pending{qobject_cast<QQuickWindow *>(preferences)->contentItem()};
            while (!pending.isEmpty()) {
                auto *item = pending.takeLast();
                if (item->objectName() == name) return item;
                pending.append(item->childItems());
            }
            return nullptr;
        };
        for (int index = 0; index < 6; ++index) {
            auto *up = findControl("move-account-up:auth.json");
            QVERIFY(up);
            QVERIFY(up->property("enabled").toBool());
            QVERIFY(QMetaObject::invokeMethod(up, "clicked"));
            QCoreApplication::processEvents();
        }
        auto *firstUp = findControl("move-account-up:auth.json");
        QVERIFY(firstUp);
        QVERIFY(!firstUp->property("enabled").toBool());
        for (int index = 0; index < 4; ++index) {
            auto *up = findControl("move-account-up:auth-office.json");
            QVERIFY(up);
            QVERIFY(QMetaObject::invokeMethod(up, "clicked"));
            QCoreApplication::processEvents();
        }
        // Moving controls alone does not change the saved or displayed order.
        QVERIFY(fixture.controller->settings().value("codexAccountOrder").toStringList().isEmpty());
        QVERIFY(defaultTile->y() > officeTile->y());
        auto *save = findControl("saveSettings");
        QVERIFY(save);
        QVERIFY(QMetaObject::invokeMethod(save, "clicked"));
        const QStringList expected{"auth.json", "auth-iremizov.json", "auth-office.json",
            "auth-iremizov2.json", "auth-iremizov3.json", "auth-iremizov4.json", "auth-iremizov5.json"};
        QCOMPARE(fixture.controller->settings().value("codexAccountOrder").toStringList(), expected);
        QTRY_VERIFY(defaultTile->y() < mainTile->y());
        QVERIFY(mainTile->y() < officeTile->y());
        QVERIFY(officeTile->y() < altTile->y());
        QCOMPARE(popup.findChild<QWidget *>("quota-row:codex:auth.json"), defaultTile);
        QCOMPARE(popup.findChild<QWidget *>("quota-row:codex:auth-office.json"), officeTile);
        QCOMPARE(fixture.controller->settings().value("codexAuthFile"), selected);
        QTest::qWait(100);
        QCOMPARE(fixture.calls(), calls);
        QCOMPARE(preferences->property("feedback").toString(), QString("Settings saved"));
        const auto preview = qEnvironmentVariable("CODEXBAR_ACCOUNT_ORDER_PREVIEW");
        if (!preview.isEmpty()) QVERIFY(popup.grab().save(preview));
    }

    void antigravityWeeklyDailyAndFollowupControlsUseOwnProfileAndNotesFit() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        fixture.write("control.json", R"({"argon":true})");
        QVERIFY(fixture.controller->checkProvider("antigravity"));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        QDir().mkpath(fixture.root.filePath(".gemini/antigravity-cli"));
        fixture.write(".gemini/antigravity-cli/antigravity-oauth-token", QJsonDocument(QJsonObject{
            {"auth_method", "fixture"}, {"token", QJsonObject{{"access_token", "fixture-access"},
                {"refresh_token", "fixture-refresh"}, {"token_type", "Bearer"},
                {"expiry", QDateTime::currentDateTimeUtc().addSecs(3600).toString(Qt::ISODate)}}}}).toJson());
        fixture.write("fake-agy", R"PY(#!/usr/bin/python3
import datetime,json,pathlib,sys,os
root=pathlib.Path(__file__).parent
args=sys.argv[1:]
if '--version' in args: print('1.2.10');sys.exit(0)
if '--help' in args:
 print('--output-format --print-timeout --sandbox --model --disable-slash-commands');sys.exit(0)
assert args[args.index('-p')+1]=='/usage', 'UI test must not invoke a model'
with (root/'agy-calls').open('a') as f: f.write(os.environ['HOME']+'\n')
now=datetime.datetime.now(datetime.timezone.utc)
groups=[{'name':family,'buckets':[{'id':prefix+'-weekly','remaining_fraction':.4,
 'reset_time':(now+datetime.timedelta(days=3)).isoformat()},
 {'id':prefix+'-5h','remaining_fraction':.8,'reset_time':(now+datetime.timedelta(hours=3)).isoformat()}]}
 for family,prefix in [('Gemini','gemini'),('Claude/GPT','3p')]]
groups.append({'name':'Gemini 4 Argon','buckets':[{'id':'gemini-argon-wtu-weekly','remaining_fraction':.87,
 'reset_time':(now+datetime.timedelta(days=6)).isoformat()}]})
print(json.dumps({'status':'SUCCESS','num_turns':0,'command':{'name':'usage','data':{'groups':groups}}}))
)PY");
        QFile::setPermissions(fixture.root.filePath("fake-agy"), QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        QVERIFY(fixture.controller->saveSettings({{"antigravityWarmupCLI", fixture.root.filePath("fake-agy")}}));
        const auto selected = fixture.controller->settings().value("codexAuthFile");
        const int quotaCalls = fixture.calls();
        for (const auto &family : AntigravityWarmup::families()) {
            QVERIFY(fixture.controller->setAntigravityAutoPing(family, true));
            QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
            if (AntigravityWarmup::supportsMorning(family)) {
                QVERIFY(fixture.controller->setAntigravityMorningPing(family, true, "06:30"));
                QVERIFY(fixture.controller->setAntigravityFollowupPing(family, true));
            }
        }
        QCOMPARE(fixture.controller->settings().value("codexAuthFile"), selected);
        QCOMPARE(fixture.calls(), quotaCalls);
        TrayPopup popup(*fixture.controller);
        popup.toggleAt({420, 12});
        QTRY_VERIFY(popup.isVisible());
        popup.syncNow(); QTest::qWait(100);
        int weekly = 0, session = 0;
        QCheckBox *geminiAuto = nullptr;
        QCheckBox *argonAuto = nullptr;
        QToolButton *argonPing = nullptr;
        QCheckBox *geminiMorning = nullptr;
        QCheckBox *geminiFollowup = nullptr;
        for (auto *tile : popup.findChildren<QWidget *>()) {
            const auto name = tile->objectName();
            if (!name.startsWith("quota-row:antigravity:")) continue;
            auto *check = tile->findChild<QCheckBox *>("auto-ping");
            auto *ping = tile->findChild<QToolButton *>("ping");
            auto *followup = tile->findChild<QCheckBox *>("followup-ping");
            QVERIFY(check); QVERIFY(ping); QVERIFY(followup);
            if (name.endsWith("-weekly")) {
                QVERIFY(!followup->isVisible());
                ++weekly;
                if (name.endsWith("-gemini-weekly")) geminiAuto = check;
                if (name.endsWith("-gemini-argon-wtu-weekly")) { argonAuto = check; argonPing = ping; }
                QVERIFY(check->isVisible()); QVERIFY(check->isChecked()); QVERIFY(ping->isVisible());
                QVERIFY(check->toolTip().contains("agy CLI account"));
                auto *note = tile->findChild<QLabel *>("quota-note"); QVERIFY(note);
                QVERIFY(note->text().contains("Weekly auto: on"));
                QVERIFY2(note->height() >= note->heightForWidth(note->width()), qPrintable(note->text()));
                QVERIFY(note->geometry().bottom() < tile->height());
                for (auto *bar : tile->findChildren<QProgressBar *>())
                    if (bar->isVisible()) QVERIFY(bar->geometry().bottom() < note->geometry().top());
            } else {
                ++session; QVERIFY(check->isVisible()); QVERIFY(ping->isVisible());
                QVERIFY(followup->isVisible()); QVERIFY(followup->isChecked()); QVERIFY(followup->isEnabled());
                if (name.endsWith("-gemini-5h")) geminiFollowup = followup;
                QVERIFY(check->isChecked()); QCOMPARE(check->text(), QString("06:30"));
                QVERIFY(check->toolTip().contains("Daily 06:30 local"));
                if (name.endsWith("-gemini-5h")) geminiMorning = check;
                auto *note = tile->findChild<QLabel *>("quota-note"); QVERIFY(note);
                QVERIFY(note->text().contains("Next morning ping:") && note->text().contains("06:30 local"));
                QVERIFY2(note->height() >= note->heightForWidth(note->width()), qPrintable(note->text()));
                QVERIFY(note->geometry().bottom() < tile->height());
                QVERIFY(note->geometry().bottom() < followup->geometry().top());
                QVERIFY(followup->geometry().bottom() < tile->height());
            }
        }
        QCOMPARE(weekly, 3); QCOMPARE(session, 2);
        QVERIFY(argonAuto); QVERIFY(argonPing);
        QVERIFY(!fixture.controller->antigravityWarmupState("gemini-argon")["morningEnabled"].toBool());
        argonAuto->click();
        QVERIFY(!fixture.controller->antigravityWarmupState("gemini-argon")["enabled"].toBool());
        QVERIFY(fixture.controller->antigravityWarmupState("gemini")["enabled"].toBool());
        const auto beforeArgonConsent = fixture.controller->antigravityWarmupState("gemini");
        bool argonConsent = false;
        QTimer::singleShot(0, [&argonConsent] {
            if (auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                argonConsent = dialog->text().contains("Gemini 4 Argon");
                dialog->button(QMessageBox::Yes)->click();
            }
        });
        argonAuto->click(); QVERIFY(argonConsent);
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        QVERIFY(fixture.controller->antigravityWarmupState("gemini-argon")["enabled"].toBool());
        QCOMPARE(fixture.controller->antigravityWarmupState("gemini")["morningEnabled"], beforeArgonConsent["morningEnabled"]);
        bool argonManualConsent = false;
        const auto beforeManual = fixture.root.filePath("agy-calls");
        const auto priorSize = QFileInfo(beforeManual).size();
        QTimer::singleShot(0, [&argonManualConsent] {
            if (auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                argonManualConsent = dialog->text().contains("gemini-4-argon-low");
                dialog->button(QMessageBox::Cancel)->click();
            }
        });
        popup.syncNow(); argonPing->click(); QVERIFY(argonManualConsent);
        QCOMPARE(QFileInfo(beforeManual).size(), priorSize);
        const auto preview = qEnvironmentVariable("CODEXBAR_AGY_PREVIEW");
        if (!preview.isEmpty()) QVERIFY(popup.grab().save(preview));
        QVERIFY(geminiFollowup); geminiFollowup->click();
        QVERIFY(!fixture.controller->antigravityWarmupState("gemini")["followupEnabled"].toBool());
        QVERIFY(fixture.controller->antigravityWarmupState("third-party")["followupEnabled"].toBool());
        // Exercise confirmation and the real checkbox handler, not only the API.
        bool answered = false;
        QTimer::singleShot(0, [&answered] {
            if (auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                answered = true;
                dialog->button(QMessageBox::Yes)->click();
            }
        });
        geminiFollowup->click();
        QVERIFY(answered);
        QVERIFY(fixture.controller->antigravityWarmupState("gemini")["followupEnabled"].toBool());
        QVERIFY(geminiAuto); geminiAuto->click();
        QVERIFY(!fixture.controller->antigravityWarmupState("gemini")["enabled"].toBool());
        QVERIFY(fixture.controller->antigravityWarmupState("third-party")["enabled"].toBool());
        QVERIFY(fixture.controller->antigravityWarmupState("gemini")["morningEnabled"].toBool());
        QVERIFY(geminiMorning); geminiMorning->click();
        QVERIFY(!fixture.controller->antigravityWarmupState("gemini")["morningEnabled"].toBool());
        QVERIFY(!fixture.controller->antigravityWarmupState("gemini")["followupEnabled"].toBool());
        QVERIFY(fixture.controller->antigravityWarmupState("third-party")["morningEnabled"].toBool());
        const auto callsBefore = fixture.calls();
        QVERIFY(fixture.controller->setAntigravityMorningPing("gemini", true, "07:15"));
        popup.syncNow();
        QCOMPARE(geminiMorning->text(), QString("07:15"));
        QVERIFY(geminiMorning->isChecked());
        QVERIFY(!geminiFollowup->isChecked()); // Re-enabling morning does not silently re-enable extra inference.
        QCOMPARE(fixture.calls(), callsBefore);
        popup.hide();
    }

    void argonSettingsShowOnlyWeeklyControlsAndSaveItsOwnModel() {
        TrayFixture fixture; QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        const auto previous = fixture.controller->settings();
        const auto calls = fixture.calls();
        QQmlApplicationEngine engine;
        engine.rootContext()->setContextProperty("desktop", fixture.controller.get());
        engine.load(QUrl("qrc:/qml/SettingsWindow.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *preferences = engine.rootObjects().first();
        preferences->setProperty("section", 1); preferences->setProperty("visible", true);
        QTest::qWait(50);
        const auto findControl = [&](const QString &name) -> QQuickItem * {
            QList<QQuickItem *> pending{qobject_cast<QQuickWindow *>(preferences)->contentItem()};
            while (!pending.isEmpty()) {
                auto *item = pending.takeLast();
                if (item->objectName() == name) return item;
                pending.append(item->childItems());
            }
            return nullptr;
        };
        auto *pool = findControl("agyWarmupPool:gemini-argon");
        auto *morning = findControl("agyMorning:gemini-argon");
        auto *followup = findControl("agyFollowup:gemini-argon");
        auto *model = findControl("agyArgonModel");
        QVERIFY(pool && morning && followup && model);
        QVERIFY(pool->isVisible()); QVERIFY(!morning->isVisible()); QVERIFY(!followup->isVisible());
        auto *weeklyStatus = findControl("agyWeeklyStatus:gemini-argon"); QVERIFY(weeklyStatus);
        QVERIFY(weeklyStatus->property("text").toString().startsWith("Weekly auto: off"));
        QVERIFY(findControl("agyMorning:gemini")->isVisible());
        QCOMPARE(model->property("text").toString(), QString("gemini-4-argon-low"));
        model->setProperty("text", "gemini-4-argon-medium");
        auto *save = findControl("saveSettings"); QVERIFY(save);
        QVERIFY(QMetaObject::invokeMethod(save, "clicked"));
        QCOMPARE(fixture.controller->settings().value("antigravityWarmupArgonModel").toString(), QString("gemini-4-argon-medium"));
        QCOMPARE(fixture.controller->settings().value("antigravityWarmupGeminiModel"), previous.value("antigravityWarmupGeminiModel"));
        QCOMPARE(fixture.controller->settings().value("antigravityWarmupThirdPartyModel"), previous.value("antigravityWarmupThirdPartyModel"));
        QVERIFY(!fixture.controller->antigravityWarmupState("gemini-argon")["enabled"].toBool());
        QCOMPARE(fixture.calls(), calls);
    }

    void unboundedSpendHasANumericCardWithoutAFakeQuotaBar() {
        TrayFixture fixture;
        QTRY_VERIFY_WITH_TIMEOUT(fixture.ready(), 4000);
        QVERIFY(fixture.controller->saveSettings({{"provider", "fireworks"}}));
        QTRY_VERIFY_WITH_TIMEOUT(!fixture.controller->busy(), 4000);
        TrayPopup popup(*fixture.controller);
        popup.toggleAt({390, 10});
        QTest::qWait(30);
        bool amount = false;
        for (auto *label : popup.findChildren<QLabel *>()) amount |= label->text() == "$23.45";
        QVERIFY(amount);
        for (auto *bar : popup.findChildren<QProgressBar *>()) QVERIFY(!bar->isVisible());
        const auto preview = qEnvironmentVariable("CODEXBAR_TRAY_PREVIEW");
        if (!preview.isEmpty()) QVERIFY(popup.grab().save(preview + "-spend.png"));
        popup.hide();
    }

    void nativeSniRegistersAndSurvivesWatcherRestart() {
        if (qEnvironmentVariable("CODEXBAR_TEST_PRIVATE_BUS") != "1") QSKIP("Requires dbus-run-session");
        auto bus = QDBusConnection::sessionBus();
        QVERIFY(bus.isConnected());
        QVERIFY(!bus.interface()->isServiceRegistered("org.kde.StatusNotifierWatcher"));
        FakeWatcher watcher;
        QVERIFY(bus.registerService("org.kde.StatusNotifierWatcher"));
        QVERIFY(bus.registerObject("/StatusNotifierWatcher", &watcher, QDBusConnection::ExportAllSlots));
        QString service;
        {
            NativeStatusNotifier native;
            QVERIFY(native.start());
            service = native.serviceName();
            native.setEnabled(true);
            QTRY_COMPARE(watcher.registrations.size(), 1);
            QCOMPARE(watcher.registrations.first(), service);
            auto request = QDBusMessage::createMethodCall(service, "/StatusNotifierItem",
                "org.freedesktop.DBus.Properties", "GetAll");
            request << QString("org.kde.StatusNotifierItem");
            QDBusPendingCallWatcher propertyCall(bus.asyncCall(request));
            QTRY_VERIFY(propertyCall.isFinished());
            QDBusPendingReply<QVariantMap> properties = propertyCall;
            QVERIFY2(!properties.isError(), qPrintable(properties.error().message()));
            QCOMPARE(properties.value().value("IconName").toString(), QString("codexbar"));
            QVERIFY(properties.value().value("XClevoPreferActivate").toBool());
            QVERIFY(properties.value().value("XClevoShowIcon").toBool());
            QCOMPARE(properties.value().value("Status").toString(), QString("Active"));
            QSignalSpy active(&native, &NativeStatusNotifier::activationRequested);
            request = QDBusMessage::createMethodCall(service, "/StatusNotifierItem", "org.kde.StatusNotifierItem", "Activate");
            request << 321 << 30;
            QDBusPendingCallWatcher activation(bus.asyncCall(request));
            QTRY_COMPARE(active.size(), 1);
            QCOMPARE(active.first().first().toInt(), 321);
            QVERIFY(bus.unregisterService("org.kde.StatusNotifierWatcher"));
            QVERIFY(bus.registerService("org.kde.StatusNotifierWatcher"));
            QTRY_VERIFY(watcher.registrations.size() >= 2);
            QSignalSpy status(&native, &NativeStatusNotifier::NewStatus);
            for (int i = 0; i < 20; ++i) native.setEnabled(true);
            QCOMPARE(status.size(), 0);
            native.setEnabled(false);
            QCOMPARE(status.size(), 1);
        }
        QVERIFY(!bus.interface()->isServiceRegistered(service));
        bus.unregisterObject("/StatusNotifierWatcher");
        bus.unregisterService("org.kde.StatusNotifierWatcher");
    }
};

QTEST_MAIN(TrayTests)
#include "tst_tray.moc"
