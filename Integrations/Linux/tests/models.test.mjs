import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
import test from 'node:test';

const usage = vm.createContext({});
const notices = vm.createContext({});
vm.runInContext(fs.readFileSync(new URL('../Shared/Usage.js', import.meta.url), 'utf8'), usage);
vm.runInContext(fs.readFileSync(new URL('../Shared/Notifications.js', import.meta.url), 'utf8'), notices);
const opts = {low: true, pace: true, reset: true};
const row = (accountKey, remaining, bucket = 'healthy', reset = '2030-01-08') => ({
    provider: 'codex', accountKey, accountLabel: accountKey,
    windows: [{key: 'weekly', label: 'Weekly', remaining, resetsAt: reset,
        paceInfo: {bucket, text: 'At this pace: runs out in 2d'}}]
});

test('subscription tints distinguish known plans and leave unknown plans neutral', () => {
    const plans = ['free', 'plus', 'pro', 'business'];
    assert.equal(new Set(plans.map(plan => usage.codexPlanStyle(plan).color)).size, plans.length);
    for (const plan of plans) {
        const light = usage.codexPlanStyle(plan);
        const dark = usage.codexPlanStyle(` ${plan.toUpperCase()} `, true);
        assert.match(light.color, /^#[0-9a-f]{6}$/);
        assert.match(dark.color, /^#[0-9a-f]{6}$/);
        assert.notEqual(light.color, dark.color);
        assert.equal(light.label, dark.label);
    }
    assert.equal(usage.codexPlanStyle(' Pro ').label, 'Pro');
    assert.equal(usage.codexPlanStyle('free_workspace').color, usage.codexPlanStyle('free').color);
    for (const plan of [null, undefined, '', 'unknown', 'future-plan', 'constructor', '__proto__']) {
        assert.equal(usage.codexPlanStyle(plan).label, '');
        assert.equal(usage.codexPlanStyle(plan, true).color, '');
    }
});

test('account activity groups UTC weeks and cumulative supplied days without adding missing dates', () => {
    const activity = {summary: {lifetimeTokens: 99999}, dailyUsageBuckets: [
        {startDate: '2030-01-06', tokens: 1000}, // Sunday
        {startDate: '2030-01-07', tokens: 2000}, // Monday
        {startDate: '2030-01-09', tokens: 500}
    ]};
    const plain = value => JSON.parse(JSON.stringify(value));
    assert.deepEqual(plain(usage.accountActivityChart(activity, 'daily').points), [
        {label: '2030-01-06', value: 1000}, {label: '2030-01-07', value: 2000}, {label: '2030-01-09', value: 500}]);
    assert.deepEqual(plain(usage.accountActivityChart(activity, 'weekly').points), [
        {label: '2029-12-31', value: 1000}, {label: '2030-01-07', value: 2500}]);
    assert.equal(usage.accountActivityChart(activity, 'cumulative').points.at(-1).value, 3500);
    assert.equal(usage.accountActivityChart(activity, 'cumulative').kind, 'line');
    assert.equal(usage.accountActivityChart({dailyUsageBuckets: null}, 'daily').points.length, 0);
    const unsafe = {dailyUsageBuckets: [{startDate: '2030-01-01', tokens: Number.MAX_SAFE_INTEGER}, {startDate: '2030-01-02', tokens: 1}]};
    assert.equal(usage.accountActivityChart(unsafe, 'cumulative').points.length, 0);
});

test('count formatting uses single separators and preserves zero, rounding, and unknown values', () => {
    const examples = [
        [0, '0'], [999, '999'], [1000, '1,000'], [999.49, '999'], [999.5, '1,000'],
        [1000000, '1,000,000'], [568876462, '568,876,462'], [67061812, '67,061,812'],
        [882777, '882,777'], [500279586, '500,279,586'], [3028765, '3,028,765'],
        [-1234567, '-1,234,567'], [-0.1, '0'], [Number.MAX_SAFE_INTEGER, '9,007,199,254,740,991'],
        [1.234e25, '1.234e+25'], [-1.234e25, '-1.234e+25']
    ];
    for (const [value, expected] of examples) assert.equal(usage.count(value), expected);
    for (const value of [null, undefined, NaN, Infinity, -Infinity, '1234', true])
        assert.equal(usage.count(value), '—');
});

test('typed counts share grouping without changing currency formatting', () => {
    assert.equal(usage.metricText({value: 568876462, unit: 'tokens'}), '568,876,462 tokens');
    assert.equal(usage.metricText({value: 1234, limit: 1000000, unit: 'credits'}), '1,234 credits / 1,000,000');
    assert.equal(usage.metricText({value: 93.53, unit: 'USD'}), '$93.53');
    assert.equal(usage.money(93.53), '$93.53');
});

test('Codex reset-credit inventory remains separate from quota windows', () => {
    const result = usage.rows(JSON.stringify([{provider: 'codex', usage: {
        primary: {usedPercent: 0, windowMinutes: 10080, resetsAt: '2030-01-01T00:00:00Z'},
        codexResetCredits: {availableCount: 2}
    }}]))[0];
    assert.equal(result.resetCredits, 2);
    assert.equal(result.windows.length, 1);
    assert.equal(result.windows[0].usedPercent, 0);
});

test('chart hover counts use grouped whole tokens while money keeps cents', () => {
    assert.equal(usage.chartValueText(167036846, 'tokens'), '167,036,846 tokens');
    assert.equal(usage.chartValueText(1147023034, 'tokens'), '1,147,023,034 tokens');
    assert.equal(usage.chartValueText(0, 'tokens'), '0 tokens');
    assert.equal(usage.chartValueText(1234.4, 'tokens'), '1,234 tokens');
    assert.equal(usage.chartValueText(1, 'token'), '1 token');
    assert.equal(usage.chartValueText(1234, ' Tokens '), '1,234 Tokens');
    assert.equal(usage.chartValueText(Number.MAX_SAFE_INTEGER, 'tokens'), '9,007,199,254,740,991 tokens');
    assert.equal(usage.chartValueText(318.59, 'USD'), '318.59 USD');
    assert.equal(usage.chartValueText(0, 'USD'), '0.00 USD');
    assert.equal(usage.chartValueText(12.5, 'credits'), '12.50 credits');
    assert.equal(usage.chartValueText(12.5), '12.50');
    for (const value of [null, undefined, NaN, Infinity, '1234'])
        assert.equal(usage.chartValueText(value, 'tokens'), '—');
});

test('all seven accounts are independently primed and partial checks preserve other baselines', () => {
    const accounts = Array.from({length: 7}, (_, i) => row(`account-${i}`, 50));
    const baseline = notices.transition({}, accounts, 10, opts);
    assert.equal(baseline.events.length, 0);
    const first = notices.transition(baseline.state, [row('account-0', 5)], 10, opts);
    assert.equal(first.events.length, 1);
    assert.equal(first.events[0].accountLabel, 'account-0');
    const delivered = notices.delivered(first.state, first.events[0]);
    const other = notices.transition(delivered, [row('account-6', 5)], 10, opts);
    assert.equal(other.events.length, 1);
    assert.equal(other.events[0].accountLabel, 'account-6');
    assert.equal(Object.keys(other.state).length, 7);
});

test('failed delivery retries, acknowledged milestones do not repeat', () => {
    const baseline = notices.transition({}, [row('one', 50)], 10, opts).state;
    const low = notices.transition(baseline, [row('one', 5)], 10, opts);
    const retry = notices.transition(low.state, [row('one', 4)], 10, opts);
    assert.equal(retry.events[0].id, low.events[0].id);
    const acknowledged = notices.delivered(retry.state, retry.events[0]);
    assert.equal(notices.transition(acknowledged, [row('one', 3)], 10, opts).events.length, 0);
});

test('stale, restored, and failed snapshots never notify or replace the baseline', () => {
    const baseline = notices.transition({}, [row('one', 50)], 10, opts).state;
    for (const extra of [{stale: true}, {restored: true}, {failed: true}, {lastError: 'failed'}]) {
        const value = notices.transition(baseline, [{...row('one', 0), ...extra}], 10, opts);
        assert.equal(value.events.length, 0);
        assert.equal(JSON.stringify(value.state), JSON.stringify(baseline));
    }
});

test('pace milestones are distinct, reset jitter does not rearm them', () => {
    const baseline = notices.transition({}, [row('one', 50)], 10, opts).state;
    const close = notices.transition(baseline, [row('one', 49, 'close')], 10, opts);
    assert.equal(close.events[0].kind, 'close');
    const acknowledged = notices.delivered(close.state, close.events[0]);
    const danger = notices.transition(acknowledged, [row('one', 40, 'runningOut')], 10, opts);
    assert.equal(danger.events[0].kind, 'runningOut');
    const committed = notices.delivered(danger.state, danger.events[0]);
    assert.equal(notices.transition(committed, [row('one', 40, 'runningOut', '2030-01-08T00:00:01Z')], 10, opts).events.length, 0);
    const reset = notices.transition(committed, [row('one', 99, 'healthy', '2030-01-15')], 10, opts);
    assert.equal(reset.events[0].kind, 'reset');
});

test('pace avoids unstable early windows and reports only useful projections', () => {
    const reset = Date.parse('2030-01-08T00:00:00Z');
    const week = 10080 * 60000;
    const metric = {usedPercent: 60, windowMinutes: 10080, resetsAt: new Date(reset).toISOString()};
    assert.equal(usage.pace(metric, reset - week + 1), null);
    assert.equal(usage.pace({...metric, usedPercent: 0}, reset - week / 2), null);
    assert.equal(usage.pace(metric, reset - week / 2).bucket, 'runningOut');
    assert.ok(usage.pace(metric, reset - week / 2).text.includes('runs out'));
    assert.equal(usage.pace(metric, reset), null);
    assert.equal(usage.pace({...metric, corePace: {expectedUsedPercent: 80, willLastToReset: true}}, reset - week / 2).bucket, 'healthy');
});

test('a real monetary budget can alert without inventing a rolling window', () => {
    const budget = value => ({provider: 'deepinfra', accountKey: 'one', windows: [],
        metrics: [{key: 'budget', label: 'Budget', kind: 'budget', value, limit: 100}]});
    const baseline = notices.transition({}, [budget(50)], 10, opts).state;
    const next = notices.transition(baseline, [budget(95)], 10, opts);
    assert.equal(next.events.length, 1);
    assert.equal(next.events[0].kind, 'low');
    assert.equal(next.events[0].reset, '');
});

test('unbounded Fireworks spend is not a balance or a fabricated quota', () => {
    const result = usage.rows(JSON.stringify([{provider: 'fireworks', usage: {
        providerCost: {used: 17.25, limit: 0, currencyCode: 'USD', period: 'Last 30 days'}}}]))[0];
    assert.equal(result.windows.length, 0);
    assert.equal(result.metrics.length, 1);
    assert.equal(result.metrics[0].kind, 'spend');
    assert.equal(usage.metricText(result.metrics[0]), '$17.25');
    assert.equal(result.error, '');
});

test('metric ordering is consistent across quota and money groups', () => {
    const entry = {provider: 'codex', windows: [{key: 'primary'}, {key: 'secondary'}], metrics: [{key: 'credits'}]};
    const keys = usage.orderedMetrics(entry, ['codex/credits', 'codex/secondary']).map(metric => metric.key);
    assert.deepEqual(Array.from(keys), ['credits', 'secondary', 'primary']);
});

test('zero Codex spend and credits are hidden without removing their numeric values', () => {
    const result = usage.rows(JSON.stringify([{provider: 'codex', credits: {remaining: 0}, usage: {
        primary: {usedPercent: 100, windowMinutes: 10080},
        providerCost: {used: 0, limit: 0, currencyCode: 'Credits', period: 'Extra usage'}}}]))[0];
    assert.deepEqual(Array.from(result.metrics, metric => metric.key), ['spend', 'credits']);
    for (const metric of result.metrics) {
        assert.equal(metric.value, 0);
        assert.equal(usage.metricAutoHidden(result.provider, metric), true);
    }
    assert.equal(result.windows[0].remaining, 0);
    assert.equal(usage.metricAutoHidden(result.provider, result.windows[0]), false);
});

test('Codex extras reappear for any non-zero amount without hiding unrelated zero metrics', () => {
    for (const key of ['spend', 'credits']) {
        for (const value of [0.001, 1, 25, -1, null, undefined]) {
            assert.equal(usage.metricAutoHidden('codex', {key, value}), false);
        }
        for (const provider of ['deepinfra', 'fireworks', 'openrouter', 'antigravity']) {
            assert.equal(usage.metricAutoHidden(provider, {key, value: 0}), false);
        }
    }
    for (const key of ['balance', 'budget', 'budget-remaining', 'primary', 'secondary']) {
        assert.equal(usage.metricAutoHidden('codex', {key, value: 0, remaining: 0}), false);
    }
});

test('typed DeepInfra amounts retain zero, debt, and currency without parsing strings', () => {
    const result = usage.rows(JSON.stringify([{provider: 'deepinfra', usage: {
        primary: {usedPercent: 100, resetDescription: '$9999 invented text'},
        details: [{rows: [
            {id: 'deepinfra-balance-usd', label: 'Balance', value: 'localized', usageValue: 0},
            {id: 'deepinfra-owed-usd', label: 'Debt', value: 'localized', usageValue: 3.75}
        ]}]}}]))[0];
    assert.equal(result.windows.length, 0);
    assert.equal(usage.metricText(result.metrics[0]), '$0.00');
    assert.equal(result.metrics[1].kind, 'owed');
    assert.equal(usage.metricText(result.metrics[1]), '$3.75');
});

test('history keeps unknown costs separate from measured tokens and priced subtotals', () => {
    const result = usage.costs(JSON.stringify([{provider: 'antigravity', last30DaysTokens: 1200, last30DaysCostUSD: 1,
        historyCoverageIsEstablished: true, daily: [{date: '2030-01-01', totalTokens: 1200, totalCost: 1,
            modelBreakdowns: [{modelName: 'known', totalTokens: 200, cost: 1}, {modelName: 'unknown', totalTokens: 1000}]}]}]), '2030-01-01')[0];
    assert.equal(result.tokens, 1200);
    assert.equal(result.month, 1);
    assert.equal(result.partialPrice, true);
    assert.deepEqual(Array.from(result.unpricedModels), ['unknown']);
    assert.equal(result.breakdowns[0].cost, null);
    assert.equal(result.tokenChart.points[0].value, 1200);
    assert.ok(result.scope.includes('not allocated'));
});

test('unrecognized model names cannot collide with object prototype properties', () => {
    const result = usage.costs(JSON.stringify([{provider: 'antigravity', daily: [{date: '2030-01-01',
        modelBreakdowns: [{modelName: '__proto__', totalTokens: 20}, {modelName: 'constructor', totalTokens: 10}]}]}]))[0];
    assert.deepEqual(Array.from(result.unpricedModels).sort(), ['__proto__', 'constructor']);
    assert.equal(result.breakdowns[0].tokens, 20);
    assert.equal(result.breakdowns[0].cost, null);
});


test('Antigravity percentage text distinguishes a tiny ping from unused quota', () => {
    assert.equal(usage.quotaPercentText({usedPercent: 0}, 'remaining'), '100%');
    assert.equal(usage.quotaPercentText({usedPercent: 0.01513957977}, 'remaining'), '>99%');
    assert.equal(usage.quotaPercentText({usedPercent: 0.01513957977}, 'used'), '<1%');
    assert.equal(usage.quotaPercentText({usedPercent: 100}, 'remaining'), '0%');
    assert.equal(usage.quotaPercentText({usedPercent: 99.999}, 'remaining'), '<1%');
    assert.equal(usage.quotaPercentText({usedPercent: 13.4}, 'remaining'), '87%');
    assert.equal(usage.quotaPercentText({remaining: 87}, 'remaining'), '87%');
    assert.equal(usage.quotaPercentText({}, 'remaining'), '—');
});


test('unused Antigravity windows keep quota without a fake reset deadline', () => {
    const description = 'Quota available · timer starts on use';
    const row = usage.rows(JSON.stringify([{provider: 'antigravity', usage: {extraRateWindows: [{
        id: 'antigravity-quota-summary-3p-5h', title: 'Claude/GPT 5-hour',
        window: {usedPercent: 0, windowMinutes: 300, resetDescription: description}
    }]}}]))[0];
    assert.equal(row.windows.length, 1);
    assert.equal(row.windows[0].remaining, 100);
    assert.equal(row.windows[0].resetsAt, '');
    assert.equal(row.windows[0].resetDescription, description);
    for (const mode of ['relative', 'absolute', 'both']) {
        assert.equal(usage.resetText('', Date.now(), mode, description), description);
        assert.equal(usage.resetText('1970-01-01T00:00:00Z', Date.now(), mode), 'Reset time unavailable');
    }
    assert.equal(usage.pace(row.windows[0], Date.now()), null);
});
