#include "../DesktopController.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

class AccountActionsTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        // Never discover native keyring credentials from a synthetic home.
        qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/nonexistent/codexbar-account-test-bus");
    }
    void onlySupportedActionsReachTheTerminal() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QByteArray originalPath = qgetenv("PATH");
        qputenv("HOME", temporary.path().toUtf8());
        qputenv("XDG_CONFIG_HOME", (temporary.path() + "/config").toUtf8());
        qputenv("PATH", temporary.path().toUtf8());
        const auto writeExecutable = [&](const QString &name, const QByteArray &content) {
            QFile file(temporary.filePath(name));
            if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size()) return false;
            return file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        };
        QVERIFY(writeExecutable("codex", "#!/bin/sh\nexit 0\n"));
        QVERIFY(writeExecutable("claude", "#!/bin/sh\nexit 0\n"));
        QVERIFY(writeExecutable("fake-cli", "#!/bin/sh\nprintf '[]'\n"));
        qputenv("ACCOUNT_TEST_LOG", temporary.filePath("arguments").toUtf8());
        QVERIFY(writeExecutable("xdg-terminal-exec", "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$ACCOUNT_TEST_LOG\"\n"));
        DesktopController controller(temporary.filePath("fake-cli"));
        QVERIFY(!controller.accountAction("codex;anything", "login"));
        QVERIFY(!controller.accountAction("codex", "unrecognized"));
        QVERIFY(!QFile::exists(temporary.filePath("arguments")));
        QVERIFY(controller.accountAction("claude", "login"));
        QTRY_VERIFY(QFile::exists(temporary.filePath("arguments")));
        QFile file(temporary.filePath("arguments"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("--hold\n--\n") + temporary.filePath("claude").toUtf8() + "\nauth\nlogin\n");
        file.close(); file.remove();
        QVERIFY(controller.accountAction("codex", "logout"));
        QTRY_VERIFY(QFile::exists(temporary.filePath("arguments")));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("--hold\n--\n") + temporary.filePath("codex").toUtf8() + "\nlogout\n");
        qputenv("PATH", originalPath);
    }

    void namedCodexAuthFilesAreCheckedOnDemand() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const QByteArray originalHome = qgetenv("HOME");
        const QByteArray originalCodexHome = qgetenv("CODEX_HOME");
        const QByteArray originalCodexAuthFile = qgetenv("CODEX_AUTH_FILE");
        const QByteArray originalXdgConfig = qgetenv("XDG_CONFIG_HOME");

        const auto codexHome = temporary.filePath("codex-home");
        QVERIFY(QDir().mkpath(codexHome));
        qputenv("HOME", temporary.path().toUtf8());
        qputenv("CODEX_HOME", codexHome.toUtf8());
        qunsetenv("CODEX_AUTH_FILE");
        qputenv("XDG_CONFIG_HOME", temporary.filePath("config").toUtf8());

        for (const auto &name : {QString("auth.json"), QString("auth-office.json")}) {
            QFile file(QDir(codexHome).filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("{}"), qint64(2));
        }
        const auto target = QDir(codexHome).filePath("auth-target.json");
        QFile targetFile(target);
        QVERIFY(targetFile.open(QIODevice::WriteOnly));
        QCOMPARE(targetFile.write("{}"), qint64(2));
        targetFile.close();
        QVERIFY(QFile::link(target, QDir(codexHome).filePath("auth-link.json")));

        const auto logPath = temporary.filePath("usage-log");
        const auto cliPath = temporary.filePath("fake-cli");
        QFile cli(cliPath);
        QVERIFY(cli.open(QIODevice::WriteOnly));
        const auto script = QByteArray("#!/bin/sh\n") +
            "if [ \"$1\" = usage ]; then\n" +
            "  provider=codex\n" +
            "  previous=\n" +
            "  for argument in \"$@\"; do\n" +
            "    if [ \"$previous\" = --provider ]; then provider=\"$argument\"; break; fi\n" +
            "    previous=\"$argument\"\n" +
            "  done\n" +
            "  printf '%s\\n' \"${CODEX_AUTH_FILE:-<unset>}\" >> \"$CODEX_AUTH_TEST_LOG\"\n" +
            "  if [ -n \"${CODEX_AUTH_TEST_DELAY:-}\" ]; then sleep \"$CODEX_AUTH_TEST_DELAY\"; fi\n" +
            "  printf '[{\"provider\":\"%s\",\"usage\":{\"primary\":{\"usedPercent\":25,\"windowMinutes\":300,\"resetsAt\":\"2030-01-01T00:00:00Z\"}}}]\\n' \"$provider\"\n" +
            "elif [ \"$1\" = config ]; then printf '[]'; fi\n";
        QCOMPARE(cli.write(script), qint64(script.size()));
        cli.close();
        QVERIFY(cli.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        qputenv("CODEX_AUTH_TEST_LOG", logPath.toUtf8());

        DesktopController controller(cliPath);
        QTest::qWait(50);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 3000);

        const auto discovered = controller.codexAuthFiles();
        QCOMPARE(discovered.size(), 3); // auth.json, auth-office.json, and regular auth-target.json; symlink excluded.
        QCOMPARE(controller.usageEntries().size(), 3);
        QVERIFY(controller.checkCodexAuthFile("auth-office.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 3000);
        QCOMPARE(controller.entries().size(), 1);
        QCOMPARE(controller.entries().first().toMap().value("accountLabel").toString(), QString("office"));
        const auto codexAccounts = controller.codexAuthFiles();
        const auto officeAccount = std::find_if(codexAccounts.begin(), codexAccounts.end(), [](const QVariant &entry) {
            return entry.toMap().value("file").toString() == "auth-office.json";
        });
        QVERIFY(officeAccount != codexAccounts.end());
        const auto officeSummary = officeAccount->toMap().value("usageSummary").toString();
        QVERIFY(officeSummary.startsWith("Resets in "));
        QVERIFY(officeSummary.endsWith(" · 75% left"));
        QCOMPARE(officeAccount->toMap().value("remaining").toInt(), 75);

        qputenv("CODEX_AUTH_TEST_DELAY", "0.7");
        QElapsedTimer checkAllElapsed;
        checkAllElapsed.start();
        QVERIFY(controller.checkAllCodexAuthFiles());
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 3000);
        QVERIFY2(checkAllElapsed.elapsed() < 1600, "Check all Codex accounts should run account probes in parallel");
        QCOMPARE(controller.entries().size(), 3);
        QStringList labels;
        for (const auto &entry : controller.entries()) labels.append(entry.toMap().value("accountLabel").toString());
        QVERIFY(labels.contains("default"));
        QVERIFY(labels.contains("office"));
        QVERIFY(labels.contains("target"));

        QVERIFY(controller.saveSettings(QVariantMap{
            {"provider", "custom"},
            {"providerOrder", QStringList{"codex", "antigravity"}},
        }));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 3000);
        auto customEntries = controller.usageEntries();
        QVERIFY(std::any_of(customEntries.begin(), customEntries.end(), [](const QVariant &entry) {
            return entry.toMap().value("provider").toString() == "antigravity";
        }));
        QVERIFY(controller.checkCodexAuthFile("auth-office.json"));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 3000);
        customEntries = controller.usageEntries();
        QVERIFY2(std::any_of(customEntries.begin(), customEntries.end(), [](const QVariant &entry) {
            return entry.toMap().value("provider").toString() == "antigravity";
        }), "Checking one Codex account must preserve already-fetched non-Codex providers");

        QFile log(logPath);
        QVERIFY(log.open(QIODevice::ReadOnly));
        const auto lines = QString::fromUtf8(log.readAll()).split('\n', Qt::SkipEmptyParts);
        QVERIFY(lines.count("auth-office.json") >= 2); // singular action plus check-all.
        QVERIFY(lines.contains("auth.json"));
        QVERIFY(lines.contains("auth-target.json"));
        QVERIFY(!lines.contains("auth-link.json"));

        if (originalHome.isNull()) qunsetenv("HOME"); else qputenv("HOME", originalHome);
        if (originalCodexHome.isNull()) qunsetenv("CODEX_HOME"); else qputenv("CODEX_HOME", originalCodexHome);
        if (originalCodexAuthFile.isNull()) qunsetenv("CODEX_AUTH_FILE"); else qputenv("CODEX_AUTH_FILE", originalCodexAuthFile);
        if (originalXdgConfig.isNull()) qunsetenv("XDG_CONFIG_HOME"); else qputenv("XDG_CONFIG_HOME", originalXdgConfig);
        qunsetenv("CODEX_AUTH_TEST_LOG");
        qunsetenv("CODEX_AUTH_TEST_DELAY");
    }

    void accountOrderPersistsWithoutChangingSelectionOrCheckingAccounts() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        QHash<QByteArray, QByteArray> original;
        for (const auto *key : {"HOME", "CODEX_HOME", "CODEX_AUTH_FILE", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"})
            original.insert(key, qgetenv(key));
        const auto restore = qScopeGuard([&] {
            for (auto it = original.cbegin(); it != original.cend(); ++it)
                if (it.value().isNull()) qunsetenv(it.key().constData());
                else qputenv(it.key().constData(), it.value());
        });
        qputenv("HOME", temporary.path().toUtf8());
        qputenv("CODEX_HOME", temporary.filePath("codex").toUtf8());
        qunsetenv("CODEX_AUTH_FILE");
        qputenv("XDG_CONFIG_HOME", temporary.filePath("config").toUtf8());
        qputenv("XDG_CACHE_HOME", temporary.filePath("cache").toUtf8());
        QVERIFY(QDir().mkpath(temporary.filePath("codex")));
        const auto addAccount = [&](const QString &name) {
            QFile file(temporary.filePath("codex/" + name));
            return file.open(QIODevice::WriteOnly) && file.write("{}") == 2;
        };
        for (const auto &name : {"auth.json", "auth-main.json", "auth-main2.json", "auth-office.json"})
            QVERIFY(addAccount(name));

        const auto cliPath = temporary.filePath("fake-cli");
        const auto logPath = temporary.filePath("calls");
        QFile cli(cliPath);
        QVERIFY(cli.open(QIODevice::WriteOnly));
        const auto script = QByteArray("#!/bin/sh\nprintf '%s\\n' \"$1\" >> '") + logPath.toUtf8() +
            "'\nprintf '[]'\n";
        QCOMPARE(cli.write(script), qint64(script.size()));
        cli.close();
        QVERIFY(cli.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        const auto files = [](const QVariantList &accounts, const QString &field = "file") {
            QStringList names;
            for (const auto &account : accounts) names.append(account.toMap().value(field).toString());
            return names;
        };
        const auto calls = [&] {
            QFile file(logPath);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        auto controller = std::make_unique<DesktopController>(cliPath);
        QTest::qWait(100);
        QTRY_VERIFY_WITH_TIMEOUT(!controller->busy(), 3000);
        QCOMPARE(files(controller->codexAuthFiles()),
            (QStringList{"auth-main.json", "auth-main2.json", "auth-office.json", "auth.json"}));
        const auto before = calls();
        QVERIFY(!before.isEmpty());
        const QStringList order{"auth-missing.json", "auth.json", "auth-office.json"};
        QVERIFY(controller->saveSettings({{"codexAccountOrder", order}}));
        const QStringList expected{"auth.json", "auth-office.json", "auth-main.json", "auth-main2.json"};
        QCOMPARE(files(controller->codexAuthFiles()), expected);
        QCOMPARE(files(controller->usageEntries(), "authFile"), expected);
        QCOMPARE(files(controller->codexWarmupAccounts()), expected);
        QVERIFY(controller->codexAuthFiles().first().toMap().value("selected").toBool());
        QCOMPARE(controller->settings().value("codexAuthFile").toString(), QString());
        QTest::qWait(100);
        QCOMPARE(calls(), before);
        QVERIFY(!QFile::exists(temporary.filePath("config/codexbar/warmup.json")));

        QFile settings(temporary.filePath("config/codexbar/linux.json"));
        QVERIFY(settings.open(QIODevice::ReadOnly));
        const auto saved = QJsonDocument::fromJson(settings.readAll()).object().toVariantMap();
        QCOMPARE(saved.value("codexAccountOrder").toStringList(), order);
        controller.reset();
        controller = std::make_unique<DesktopController>(cliPath);
        QCOMPARE(files(controller->codexAuthFiles()), expected);
        QVERIFY(controller->configError().isEmpty());
        QVERIFY(addAccount("auth-added.json"));
        QCOMPARE(files(controller->codexAuthFiles()),
            (QStringList{"auth.json", "auth-office.json", "auth-added.json", "auth-main.json", "auth-main2.json"}));
        QVERIFY(controller->saveSettings({{"codexAccountOrder", QStringList{}}}));
        QCOMPARE(files(controller->codexAuthFiles()),
            (QStringList{"auth-added.json", "auth-main.json", "auth-main2.json", "auth-office.json", "auth.json"}));
    }

    void invalidAccountOrdersAreRejected() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        QHash<QByteArray, QByteArray> original;
        for (const auto *key : {"HOME", "CODEX_HOME", "CODEX_AUTH_FILE", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"})
            original.insert(key, qgetenv(key));
        const auto restore = qScopeGuard([&] {
            for (auto it = original.cbegin(); it != original.cend(); ++it)
                if (it.value().isNull()) qunsetenv(it.key().constData());
                else qputenv(it.key().constData(), it.value());
        });
        qputenv("HOME", temporary.path().toUtf8());
        qputenv("CODEX_HOME", temporary.filePath("codex").toUtf8());
        qunsetenv("CODEX_AUTH_FILE");
        qputenv("XDG_CONFIG_HOME", temporary.path().toUtf8());
        qputenv("XDG_CACHE_HOME", temporary.filePath("cache").toUtf8());
        // Validation is synchronous; queued startup probes never run in this test.
        DesktopController controller("/nonexistent/codexbar-account-order-fixture");
        QStringList oversized;
        for (int index = 0; index < 513; ++index) oversized.append("auth.json");
        const QList<QVariant> invalid{
            QString("auth.json"),
            QVariantList{42},
            QStringList{"auth.json", "auth.json"},
            QStringList{"../auth.json"},
            QStringList{"auth-nested/other.json"},
            QStringList{"auth-nested\\other.json"},
            QStringList{"auth-\nother.json"},
            QStringList{"config.json"},
            QStringList{""},
            QStringList{"auth-" + QString(250, 'x') + ".json"},
            oversized,
        };
        for (const auto &order : invalid) {
            QVERIFY(!controller.saveSettings({{"codexAccountOrder", order}}));
            QVERIFY(!controller.configError().isEmpty());
            QVERIFY(controller.settings().value("codexAccountOrder").toStringList().isEmpty());
            QVERIFY(!QFile::exists(temporary.filePath("codexbar/linux.json")));
        }
    }
};

QTEST_GUILESS_MAIN(AccountActionsTest)
#include "tst_accounts.moc"
