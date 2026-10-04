#include <QFile>
#include <QJSEngine>
#include <QtTest>

// Exercise the actual Qt JavaScript engine, not just Node: zero-width regular
// expression replacements can behave differently in the supported Qt runtime.
class ModelFormattingTests : public QObject {
    Q_OBJECT
private:
    QJSEngine m_engine;
    QJSValue m_model;

private slots:
    void initTestCase() {
        QFile source(":/Shared/Usage.js");
        QVERIFY(source.open(QIODevice::ReadOnly));
        m_model = m_engine.evaluate("(function(){\n" + QString::fromUtf8(source.readAll()) +
            "\nreturn {count:count, metricText:metricText, money:money, chartValueText:chartValueText, accountActivityChart:accountActivityChart};})()", source.fileName());
        QVERIFY2(!m_model.isError(), qPrintable(m_model.toString()));
    }

    void countGrouping_data() {
        QTest::addColumn<double>("value");
        QTest::addColumn<QString>("expected");
        QTest::newRow("zero") << 0.0 << QString("0");
        QTest::newRow("three-digits") << 999.0 << QString("999");
        QTest::newRow("thousand") << 1000.0 << QString("1,000");
        QTest::newRow("rounds-below-boundary") << 999.49 << QString("999");
        QTest::newRow("rounds-to-thousand") << 999.5 << QString("1,000");
        QTest::newRow("million") << 1000000.0 << QString("1,000,000");
        QTest::newRow("screenshot-total") << 568876462.0 << QString("568,876,462");
        QTest::newRow("screenshot-input") << 67061812.0 << QString("67,061,812");
        QTest::newRow("screenshot-output") << 882777.0 << QString("882,777");
        QTest::newRow("screenshot-cached") << 500279586.0 << QString("500,279,586");
        QTest::newRow("screenshot-codex") << 3028765.0 << QString("3,028,765");
        QTest::newRow("negative") << -1234567.0 << QString("-1,234,567");
        QTest::newRow("negative-zero") << -0.1 << QString("0");
        QTest::newRow("largest-safe-integer") << 9007199254740991.0 << QString("9,007,199,254,740,991");
        QTest::newRow("scientific") << 1.234e25 << QString("1.234e+25");
        QTest::newRow("negative-scientific") << -1.234e25 << QString("-1.234e+25");
    }

    void accountActivityUsesUtcBucketsWithoutInventingLifetimeHistory() {
        const auto activity = m_engine.evaluate("({summary:{lifetimeTokens:99999},dailyUsageBuckets:["
            "{startDate:'2030-01-06',tokens:1000},{startDate:'2030-01-07',tokens:2000},{startDate:'2030-01-09',tokens:500}]})");
        const auto weekly = m_model.property("accountActivityChart").call({activity, QString("weekly")});
        QVERIFY(!weekly.isError());
        QCOMPARE(weekly.property("points").property(0).property("label").toString(), QString("2029-12-31"));
        QCOMPARE(weekly.property("points").property(1).property("value").toInt(), 2500);
        const auto cumulative = m_model.property("accountActivityChart").call({activity, QString("cumulative")});
        QCOMPARE(cumulative.property("points").property(2).property("value").toInt(), 3500);
        QCOMPARE(m_model.property("count").call({cumulative.property("points").property(2).property("value")}).toString(), QString("3,500"));
    }

    void countGrouping() {
        QFETCH(double, value);
        QFETCH(QString, expected);
        const auto actual = m_model.property("count").call({value});
        QVERIFY2(!actual.isError(), qPrintable(actual.toString()));
        QCOMPARE(actual.toString(), expected);
    }

    void unavailableCountsRemainUnknown() {
        for (const auto &expression : {"null", "undefined", "NaN", "Infinity", "-Infinity", "'1234'", "true"}) {
            const auto actual = m_model.property("count").call({m_engine.evaluate(expression)});
            QCOMPARE(actual.toString(), QString::fromUtf8("—"));
        }
    }

    void chartReadout_data() {
        QTest::addColumn<double>("value");
        QTest::addColumn<QString>("unit");
        QTest::addColumn<QString>("expected");
        QTest::newRow("antigravity-hover") << 167036846.0 << QString("tokens") << QString("167,036,846 tokens");
        QTest::newRow("codex-hover") << 1147023034.0 << QString("tokens") << QString("1,147,023,034 tokens");
        QTest::newRow("zero-tokens") << 0.0 << QString("tokens") << QString("0 tokens");
        QTest::newRow("whole-tokens") << 1234.4 << QString("tokens") << QString("1,234 tokens");
        QTest::newRow("singular-token") << 1.0 << QString("token") << QString("1 token");
        QTest::newRow("normalized-unit") << 1234.0 << QString(" Tokens ") << QString("1,234 Tokens");
        QTest::newRow("safe-integer-tokens") << 9007199254740991.0 << QString("tokens") << QString("9,007,199,254,740,991 tokens");
        QTest::newRow("usd-cents") << 318.59 << QString("USD") << QString("318.59 USD");
        QTest::newRow("usd-zero") << 0.0 << QString("USD") << QString("0.00 USD");
        QTest::newRow("other-fractional-unit") << 12.5 << QString("credits") << QString("12.50 credits");
        QTest::newRow("unitless") << 12.5 << QString() << QString("12.50");
    }

    void chartReadout() {
        QFETCH(double, value);
        QFETCH(QString, unit);
        QFETCH(QString, expected);
        QCOMPARE(m_model.property("chartValueText").call({value, unit}).toString(), expected);
    }

    void unavailableChartValuesStayUnknown() {
        for (const auto &expression : {"null", "undefined", "NaN", "Infinity", "'1234'"})
            QCOMPARE(m_model.property("chartValueText").call({m_engine.evaluate(expression), QString("tokens")}).toString(),
                QString::fromUtf8("—"));
    }

    void metricCountsAndCurrencyStayDistinct() {
        const auto count = m_engine.evaluate("({value:568876462,unit:'tokens'})");
        QCOMPARE(m_model.property("metricText").call({count}).toString(), QString("568,876,462 tokens"));
        const auto budget = m_engine.evaluate("({value:1234,limit:1000000,unit:'credits'})");
        QCOMPARE(m_model.property("metricText").call({budget}).toString(), QString("1,234 credits / 1,000,000"));
        const auto currency = m_engine.evaluate("({value:93.53,unit:'USD'})");
        QCOMPARE(m_model.property("metricText").call({currency}).toString(), QString("$93.53"));
        QCOMPARE(m_model.property("money").call({93.53}).toString(), QString("$93.53"));
    }
};

QTEST_GUILESS_MAIN(ModelFormattingTests)
#include "tst_models.moc"
