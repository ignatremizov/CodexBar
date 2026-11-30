// Pure model shared by the QML frontend and offline Node tests.
function remaining(window) {
    if (!window || typeof window.usedPercent !== "number" || !isFinite(window.usedPercent)) return null;
    return Math.round(Math.max(0, Math.min(100, 100 - window.usedPercent)));
}

// Numeric metrics stay numeric until the presentation edge. In particular,
// unbounded spend is not a zero-percent quota or an invented prepaid balance.
function numericMetrics(entry) {
    var usage = entry.usage || {}, cost = usage.providerCost || {}, metrics = [];
    function add(key, label, kind, value, unit, limit, period) {
        if (number(value) === null) return;
        metrics.push({key: key, label: label, kind: kind, value: value, unit: unit || "",
            limit: number(limit), period: period || "", estimated: false,
            resetsAt: kind === "budget" ? cost.resetsAt || "" : ""});
    }
    add("balance", cost.balanceIsWorkspace ? "Workspace balance" : "Available balance", "balance", cost.balance, cost.currencyCode);
    add("spend", "Spend", "spend", cost.used, cost.currencyCode, null, cost.period);
    if (number(cost.limit) !== null && cost.limit > 0) {
        add("budget", "Budget used", "budget", cost.used, cost.currencyCode, cost.limit, cost.period);
        add("budget-remaining", "Budget remaining", "balance", Math.max(0, cost.limit - cost.used), cost.currencyCode, null, cost.period);
    }
    var named = {"deepinfra-balance-usd": ["Available balance", "balance"],
        "deepinfra-owed-usd": ["Amount owed", "owed"], "deepinfra-month-spend-usd": ["This month", "spend"],
        "deepinfra-recent-spend-usd": ["Billing-cycle spend", "spend"],
        "openrouter-balance-usd": ["Available balance", "balance"],
        "openrouter-used-usd": ["Total used", "spend"], "openrouter-added-usd": ["Total added", "count"],
        "openrouter-key-budget-usd": ["Key budget used", "budget"],
        "openrouter-key-remaining-usd": ["Key budget remaining", "balance"],
        "openrouter-key-used-usd": ["Key total used", "spend"],
        "openrouter-usage_daily-usd": ["Today", "spend"], "openrouter-usage_weekly-usd": ["This week", "spend"],
        "openrouter-usage_monthly-usd": ["This month", "spend"]};
    (usage.details || []).forEach(function(section, si) {
        (section.rows || []).forEach(function(row, ri) {
            if (number(row.usageValue) === null) return;
            var descriptor = Object.prototype.hasOwnProperty.call(named, row.id) ? named[row.id] : null;
            if (descriptor) add(row.id, descriptor[0], descriptor[1], row.usageValue, "USD",
                row.progress && row.progress.total, row.secondaryValue);
            else add(row.id || "detail-" + si + "-" + ri, row.label, row.progress ? "budget" : "count",
                row.usageValue, "", row.progress && row.progress.total);
        });
    });
    if (entry.credits) add("credits", "Credits", "count", entry.credits.remaining, "credits");
    return metrics;
}

function metricText(metric) {
    var value = number(metric.value);
    if (value === null) return "Unknown";
    var amount = /^[A-Z]{3}$/.test(metric.unit) ?
        (metric.unit === "USD" ? "$" : metric.unit + " ") + value.toFixed(2) : count(value) + (metric.unit ? " " + metric.unit : "");
    if (number(metric.limit) !== null && metric.limit > 0) {
        amount += " / " + (/^[A-Z]{3}$/.test(metric.unit) ? metric.limit.toFixed(2) : count(metric.limit));
    }
    return amount;
}

// Empty optional Codex extras should not lengthen every account card. Keep the
// numeric data (including cached zeroes) and the user's visibility preferences;
// quota windows and other providers' exhausted balances must remain visible.
function metricAutoHidden(provider, metric) {
    return provider === "codex" && (metric.key === "spend" || metric.key === "credits") &&
        number(metric.value) === 0;
}

function orderedMetrics(entry, order) {
    order = order || [];
    return (entry.windows || []).concat(entry.metrics || []).map(function(metric, index) {
        var rank = order.indexOf(entry.provider + "/" + metric.key);
        return {metric: metric, rank: rank < 0 ? order.length + index : rank};
    }).sort(function(a, b) { return a.rank - b.rank; }).map(function(item) { return item.metric; });
}

// Same elapsed-window projection as the core UsagePace, with an early-window
// guard for coarse percentage readings. This also covers named Antigravity lanes.
function pace(window, now) {
    var used = number(window.usedPercent), minutes = number(window.windowMinutes);
    var reset = Date.parse(window.resetsAt), duration = minutes * 60000;
    var elapsed = duration - (reset - now);
    if (used === null || used <= 0 || !minutes || !isFinite(reset) || now >= reset ||
        elapsed < Math.max(60000, duration * 0.01) || elapsed > duration) return null;
    var core = window.corePace;
    var expected = core ? number(core.expectedUsedPercent) : null;
    var projected = expected !== null && expected > 0 ? used * 100 / expected : used * duration / elapsed;
    var seconds = core && number(core.etaSeconds) !== null ? core.etaSeconds :
        used < 100 ? ((100 - used) * elapsed / used) / 1000 : 0;
    var bucket = projected > 100 ? "runningOut" : projected > 90 ? "close" : "healthy";
    var text = used >= 100 ? "Quota exhausted" : bucket === "runningOut" ?
        "At this pace: runs out in " + durationText(seconds) :
        "At this pace: ~" + Math.round(Math.max(0, 100 - projected)) + "% left at reset";
    return {bucket: bucket, projectedUsed: projected, secondsToRunOut: seconds, text: text};
}

function durationText(seconds) {
    var minutes = Math.max(1, Math.ceil(seconds / 60));
    if (minutes < 60) return minutes + "m";
    if (minutes < 1440) return Math.floor(minutes / 60) + "h " + minutes % 60 + "m";
    return Math.floor(minutes / 1440) + "d " + Math.floor(minutes % 1440 / 60) + "h";
}

function freshness(entry, now) {
    if (!entry.lastSuccessAt) return entry.checking ? "Checking…" : "Not checked";
    var age = Math.max(0, (now - entry.lastSuccessAt) / 1000);
    var text = (entry.restored ? "Cached · " : entry.stale ? "Outdated · " :
        entry.provider === "antigravity" ? "Quota checked · " : "Checked · ") +
        (age < 60 ? "just now" : durationText(age) + " ago");
    return text + (entry.checking ? " · checking…" : "");
}

function codexPlanStyle(plan, dark) {
    var key = String(plan || "").trim().toLowerCase();
    var styles = {
        guest: ["Guest", "#58677a", "#b2bdcc"],
        free: ["Free", "#58677a", "#b2bdcc"],
        free_workspace: ["Free workspace", "#58677a", "#b2bdcc"],
        go: ["Go", "#3c6094", "#a0bdee"],
        plus: ["Plus", "#3c6094", "#a0bdee"],
        pro: ["Pro", "#285a85", "#a9c6ea"],
        team: ["Team", "#326774", "#9cc9d5"],
        business: ["Business", "#326774", "#9cc9d5"],
        enterprise: ["Enterprise", "#326774", "#9cc9d5"],
        education: ["Education", "#326774", "#9cc9d5"],
        edu: ["Education", "#326774", "#9cc9d5"],
        k12: ["Education", "#326774", "#9cc9d5"]
    };
    var style = Object.prototype.hasOwnProperty.call(styles, key) ? styles[key] : null;
    return style ? {label: style[0], color: style[dark ? 2 : 1]} : {label: "", color: ""};
}

function rows(text, showIdentity, includeIdentityHint) {
    var decoded = JSON.parse(text);
    var entries = Array.isArray(decoded) ? decoded : [decoded];
    if (!entries.length || entries.some(function(e) { return !e || typeof e.provider !== "string"; }))
        throw new Error("Invalid usage response");
    return entries.map(function(entry, entryIndex) {
        var usage = entry.usage || {};
        var identity = usage.identity || {};
        var metrics = numericMetrics(entry);
        var windows = [];
        var antigravityWindows = entry.provider === "antigravity" && Array.isArray(usage.extraRateWindows) ?
            usage.extraRateWindows.filter(function(extra) {
                return extra && extra.usageKnown !== false && extra.window && remaining(extra.window) !== null;
            }) : [];
        if (antigravityWindows.length) {
            antigravityWindows.forEach(function(extra) {
                windows.push({key: String(extra.id || extra.title || "extra"), label: String(extra.title || "Quota"),
                    remaining: remaining(extra.window), windowMinutes: extra.window.windowMinutes,
                    usedPercent: extra.window.usedPercent, resetsAt: extra.window.resetsAt || "",
                    resetDescription: extra.window.resetDescription || "", pace: ""});
            });
        } else {
            ["primary", "secondary", "tertiary"].forEach(function(key, index) {
                var window = usage[key];
                if (["deepinfra", "openrouter"].indexOf(entry.provider) >= 0 && window && !window.windowMinutes) return;
                var left = remaining(window);
                if (left === null) return;
                var minutes = window.windowMinutes;
                var label = minutes >= 1440 ? (minutes / 1440) + " day" :
                    minutes > 0 ? (minutes / 60) + " hour" : ["Session", "Weekly", "Additional"][index];
                windows.push({key: key, label: label, remaining: left, windowMinutes: minutes, usedPercent: window.usedPercent, resetsAt: window.resetsAt || "",
                    corePace: entry.pace && entry.pace[key] ? entry.pace[key] : null,
                    pace: entry.pace && entry.pace[key] ? String(entry.pace[key].summary || "") : ""});
            });
        }
        return {
            provider: entry.provider,
            identityHint: includeIdentityHint ? String(entry.cacheAccountKey || identity.accountID || entry.account ||
                ((identity.accountEmail || "") + "/" + (identity.accountOrganization || ""))) : "",
            failed: !!entry.error,
            accountLabel: showIdentity ? String(identity.accountEmail || usage.accountEmail || "") : "",
            accountNumber: entryIndex + 1,
            plan: String(identity.loginMethod || usage.loginMethod || ""),
            status: entry.status ? String(entry.status.description || entry.status.indicator || "Unknown") : "",
            statusLevel: entry.status ? String(entry.status.indicator || "unknown") : "unknown",
            details: Array.isArray(usage.details) ? usage.details.slice(0, 8).map(function(section) {
                return {title: String(section.title || ""), rows: (section.rows || []).slice(0, 24).map(function(row) {
                    return {label: String(row.label || ""), value: displayText(row.value, showIdentity),
                        secondaryValue: displayText(row.secondaryValue, showIdentity)};
                }), chart: chart(section.chart)};
            }) : [],
            source: entry.source || "",
            windows: windows,
            metrics: metrics,
            updatedAt: usage.updatedAt || "",
            resetCredits: usage.codexResetCredits && typeof usage.codexResetCredits.availableCount === "number" ?
                usage.codexResetCredits.availableCount : null,
            credits: entry.credits && typeof entry.credits.remaining === "number" ? entry.credits.remaining : null,
            error: entry.error ? "Usage unavailable. Check this provider’s CodexBar login/configuration." :
                windows.length || metrics.length ? "" : "No usage metrics reported."
        };
    });
}

function command(settings) {
    var provider = String(settings.provider || "codex");
    var args = ["timeout", "--kill-after=5", "60", String(settings.executable || "codexbar"),
        "usage", "--format", "json", "--json-only"];
    if (provider !== "enabled") args.push("--provider", provider);
    var source = String(settings.source || "auto");
    if (source !== "auto") args.push("--source", source);
    if (settings.showStatus !== false) args.push("--status");
    if (["enabled", "all", "both"].indexOf(provider) === -1) {
        if (settings.allAccounts === true) args.push("--all-accounts");
        else if (Number.isInteger(Number(settings.accountIndex)) && Number(settings.accountIndex) > 0)
            args.push("--account-index", String(settings.accountIndex));
    }
    return args;
}

function displayText(value, showIdentity) {
    var text = String(value || "").slice(0, 500);
    return showIdentity ? text : text.replace(/[^\s@]+@[^\s@]+/g, "[hidden email]");
}

function chart(value) {
    if (!value || !Array.isArray(value.points)) return null;
    var points = value.points.slice(0, 120).filter(function(point) {
        return point && typeof point.value === "number" && isFinite(point.value);
    }).map(function(point) { return {label: String(point.label || ""), value: point.value}; });
    return {title: String(value.title || ""), unit: String(value.unit || ""),
        kind: value.kind === "line" ? "line" : "bars", points: points};
}

function number(value) { return typeof value === "number" && isFinite(value) ? value : null; }

function money(value) { return number(value) === null ? "Unavailable" : "$" + value.toFixed(2); }

function count(value) {
    if (number(value) === null) return "—";
    // Qt 6.4's zero-width regex replacement inserts each separator twice.
    // Group the digits explicitly and keep already-integral counts exact.
    var rounded = Number.isInteger(value) ? value : Math.round(value);
    var digits = Math.abs(rounded).toString();
    if (digits.indexOf("e") !== -1) return rounded.toString();
    var groups = [];
    for (var end = digits.length; end > 0; end -= 3)
        groups.unshift(digits.slice(Math.max(0, end - 3), end));
    return (rounded < 0 ? "-" : "") + groups.join(",");
}

function chartValueText(value, unit) {
    if (number(value) === null) return "—";
    unit = String(unit || "").trim();
    var tokenCount = unit.toLowerCase() === "tokens" || unit.toLowerCase() === "token";
    return (tokenCount ? count(value) : value.toFixed(2)) + (unit ? " " + unit : "");
}

function provenance(value) {
    return {listPriceEstimate: "List-price estimate", actual: "Reported cost", unknown: "Cost source unavailable"}[value] || value;
}

// Provider-reported UTC buckets, distinct from locally scanned cost history.
// Missing dates are not fabricated as zero; cumulative is supplied-history only.
function accountActivityChart(activity, mode) {
    var days = activity && Array.isArray(activity.dailyUsageBuckets) ? activity.dailyUsageBuckets : [];
    var points = [], total = 0, weeks = Object.create(null);
    days.forEach(function(day) {
        if (mode === "weekly") {
            var monday = new Date(day.startDate + "T00:00:00Z");
            monday.setUTCDate(monday.getUTCDate() - (monday.getUTCDay() + 6) % 7);
            var week = monday.toISOString().slice(0, 10);
            weeks[week] = (weeks[week] || 0) + day.tokens;
        } else {
            total += day.tokens;
            points.push({label: day.startDate, value: mode === "cumulative" ? total : day.tokens});
        }
    });
    if (mode === "weekly") points = Object.keys(weeks).sort().map(function(week) { return {label: week, value: weeks[week]}; });
    var safe = points.every(function(point) { return Number.isSafeInteger(point.value) && point.value >= 0; });
    return {title: !safe ? "Reported totals exceed the exact display range" : mode === "weekly" ? "Reported tokens by UTC week" :
        mode === "cumulative" ? "Cumulative reported tokens · supplied history" : "Reported daily tokens · UTC",
        unit: "tokens", kind: mode === "cumulative" ? "line" : "bars", points: safe ? points.slice(-120) : []};
}

function costs(text, today) {
    if (!today) {
        var now = new Date();
        today = now.getFullYear() + "-" + String(now.getMonth() + 1).padStart(2, "0") + "-" + String(now.getDate()).padStart(2, "0");
    }
    var decoded = JSON.parse(text);
    if (!Array.isArray(decoded) || decoded.some(function(row) { return !row || typeof row.provider !== "string"; }))
        throw new Error("Invalid cost response");
    return decoded.map(function(row) {
        var totals = row.totals || {};
        var daily = Array.isArray(row.daily) ? row.daily.slice(-30) : [];
        var todayRow = daily.find(function(day) { return day.date === today; });
        var dayBefore = new Date(today + "T12:00:00");
        dayBefore.setDate(dayBefore.getDate() - 1);
        var yesterday = dayBefore.getFullYear() + "-" + String(dayBefore.getMonth() + 1).padStart(2, "0") + "-" + String(dayBefore.getDate()).padStart(2, "0");
        var yesterdayRow = daily.find(function(day) { return day.date === yesterday; });
        var models = Object.create(null), unpriced = Object.create(null);
        daily.forEach(function(day) {
            (day.modelBreakdowns || []).forEach(function(model) {
                var name = String(model.modelName || "unknown"), value = number(model.cost === undefined ? model.costUSD : model.cost);
                var current = models[name] || {name: name, tokens: 0, cost: 0, hasCost: false, unknown: false};
                current.tokens += number(model.totalTokens) || 0;
                if (value === null) { current.unknown = true; unpriced[name] = true; }
                else { current.hasCost = true; current.cost += value; }
                models[name] = current;
            });
        });
        var breakdowns = Object.keys(models).map(function(name) {
            var value = models[name];
            if (!value.hasCost) value.cost = null;
            return value;
        }).sort(function(a, b) { return b.tokens - a.tokens; });
        return {provider: row.provider, today: todayRow ? number(todayRow.totalCost) :
                row.historyCoverageIsEstablished === true && !row.error ? 0 : null, month: number(row.last30DaysCostUSD),
            yesterday: yesterdayRow ? number(yesterdayRow.totalCost) : row.historyCoverageIsEstablished === true && !row.error ? 0 : null,
            todayTokens: todayRow ? number(todayRow.totalTokens) : null,
            yesterdayTokens: yesterdayRow ? number(yesterdayRow.totalTokens) : null,
            tokens: number(row.last30DaysTokens), input: number(totals.inputTokens), output: number(totals.outputTokens),
            cached: number(totals.cacheReadTokens), provenance: String(row.provenance || "unknown"),
            coverage: row.historyCoverageIsEstablished === true ? "Local history" : "History may be incomplete",
            scope: "Local history across accounts · not allocated to the selected login",
            unpricedModels: Object.keys(unpriced), breakdowns: breakdowns.slice(0, 100),
            partialPrice: Object.keys(unpriced).length > 0,
            error: row.error ? "Local cost history unavailable" : "",
            tokenChart: chart({title: "Recorded daily tokens", unit: "tokens", kind: "bars",
                points: daily.map(function(day) { return {label: day.date, value: day.totalTokens}; })}),
            chart: chart({title: "Recorded daily cost · USD", unit: "USD", kind: "bars",
                points: daily.map(function(day) { return {label: day.date, value: day.totalCost}; })})};
    });
}

function summary(entries, mode) {
    var label = entries.slice(0, 2).map(function(entry) {
        var label = entry.provider === "codex" ? "CX" : entry.provider === "claude" ? "CL" : entry.provider;
        return label + " " + (entry.windows.length ? quotaValue(entry.windows[0].remaining, mode) + "%" : "—");
    }).join("  ·  ");
    return label + (entries.length > 2 ? "  +" + (entries.length - 2) : "");
}

function resetLabel(value, now) {
    var timestamp = Date.parse(value);
    if (!isFinite(timestamp)) return "Reset time unavailable";
    var minutes = Math.ceil((timestamp - now) / 60000);
    if (minutes <= 0) return "Reset due · refresh to update";
    if (minutes < 60) return "Resets in " + minutes + "m";
    if (minutes < 1440) return "Resets in " + Math.floor(minutes / 60) + "h " + minutes % 60 + "m";
    return "Resets in " + Math.floor(minutes / 1440) + "d " + Math.floor(minutes % 1440 / 60) + "h";
}

function providerName(id) {
    var names = {codex: "Codex", claude: "Claude", copilot: "GitHub Copilot", gemini: "Gemini",
        cursor: "Cursor", antigravity: "Antigravity", openrouter: "OpenRouter", kiro: "Kiro"};
    return names[id] || (id ? id.charAt(0).toUpperCase() + id.slice(1) : "Unknown provider");
}

// Keep near-full and near-empty quotas truthful without crowding compact cards.
// A tiny successful ping must not look identical to an untouched 100% bucket.
function quotaPercentText(window, mode) {
    var used = number(window.usedPercent);
    var left = number(window.remaining);
    if (used === null && left === null) return "—";
    var value = used === null ? quotaValue(left, mode) : mode === "used" ? used : 100 - used;
    value = Math.max(0, Math.min(100, value));
    var rounded = Math.round(value);
    if (value > 0 && rounded === 0) return "<1%";
    if (value < 100 && rounded === 100) return ">99%";
    return rounded + "%";
}

function quotaValue(remaining, mode) { return mode === "used" ? 100 - remaining : remaining; }

function resetText(timestamp, now, mode, description) {
    var date = new Date(timestamp);
    if (!timestamp || !isFinite(date.getTime()) || date.getTime() <= 0)
        return description || "Reset time unavailable";
    var absolute = date.toLocaleString();
    if (mode === "absolute") return "Resets " + absolute;
    if (mode === "both") return resetLabel(timestamp, now) + " · " + absolute;
    return resetLabel(timestamp, now);
}
