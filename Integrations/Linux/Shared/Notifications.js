// Pure, account-keyed transitions. Partial refreshes preserve untouched accounts.
// Delivery acknowledgement, not scheduling, commits the per-window dedup marker.
function transition(previous, entries, threshold, options) {
    var implicitDelivery = !options; // Legacy adapters acknowledge by consuming the transition.
    options = options || {low: true, pace: false, reset: true};
    var limit = Math.max(1, Math.min(99, Number(threshold) || 10));
    var next = JSON.parse(JSON.stringify(previous || {})), events = [], counts = {};
    entries.forEach(function(row) { counts[row.provider] = (counts[row.provider] || 0) + 1; });
    entries.forEach(function(row) {
        if (row.failed || row.stale || row.restored || row.lastError || (!row.accountKey && counts[row.provider] !== 1)) return;
        var owner = row.provider + "/" + (row.accountKey || "default");
        var windows = row.windows || [];
        if (!windows.length) windows = (row.metrics || []).filter(function(metric) {
            return metric.kind === "budget" && typeof metric.value === "number" && isFinite(metric.value) &&
                typeof metric.limit === "number" && isFinite(metric.limit) && metric.limit > 0;
        }).map(function(metric) {
            return {key: metric.key, label: metric.label, visible: metric.visible,
                remaining: Math.max(0, 100 - 100 * metric.value / metric.limit), resetsAt: metric.resetsAt || ""};
        });
        windows.forEach(function(window) {
            if (window.visible === false || typeof window.remaining !== "number" || !isFinite(window.remaining)) return;
            var key = owner + "/" + window.key;
            var old = next[key], bucket = window.paceInfo ? window.paceInfo.bucket : "unknown";
            var reset = window.resetsAt || "";
            var moved = old && Date.parse(reset) - Date.parse(old.reset) > 60000 && window.remaining > old.remaining;
            var state = {remaining: window.remaining, reset: reset, bucket: bucket,
                fired: old && !moved ? old.fired || [] : [], pending: old && !moved ? old.pending || [] : []};
            function queue(kind, message) {
                if (state.fired.indexOf(kind) >= 0 || state.pending.some(function(e) { return e.kind === kind; })) return;
                state.pending.push({kind: kind, message: message});
            }
            if (old) {
                if (options.low && old.remaining > limit && window.remaining <= limit)
                    queue("low", window.label + ": " + window.remaining + "% remaining.");
                if (options.reset && moved) queue("reset", window.label + " reset · " + window.remaining + "% remaining.");
                if (options.pace && old.bucket !== "unknown" && bucket !== "unknown") {
                    if (bucket === "close" && old.bucket === "healthy") queue("close", window.label + ": cutting it close at this pace.");
                    if (bucket === "runningOut" && old.bucket !== "runningOut")
                        queue("runningOut", window.label + ": " + window.paceInfo.text + ".");
                }
            }
            state.pending = state.pending.filter(function(e) {
                return e.kind === "low" ? options.low : e.kind === "reset" ? options.reset : options.pace;
            });
            next[key] = state;
            state.pending.forEach(function(e) {
                events.push({id: key + "/" + reset + "/" + e.kind, key: key, reset: reset,
                    kind: e.kind, provider: row.provider, accountLabel: row.accountLabel || "",
                    message: e.message});
            });
        });
        // Provider status is not account quota. Keep its transition separate.
        if (["none", "minor", "major", "critical", "maintenance"].indexOf(row.statusLevel) >= 0) {
            var key = row.provider + "/status", old = next[key];
            next[key] = {level: row.statusLevel};
            if (old && old.level !== row.statusLevel) events.push({id: key + "/" + row.statusLevel,
                key: key, reset: "", kind: "status", provider: row.provider,
                message: row.statusLevel === "none" ? "Service has recovered." : "Service status changed: " + row.statusLevel + "."});
        }
    });
    // Bound abandoned identities without dropping active partial-refresh state.
    var keys = Object.keys(next);
    keys.slice(0, Math.max(0, keys.length - 2048)).forEach(function(key) { delete next[key]; });
    if (implicitDelivery) events.forEach(function(event) { next = delivered(next, event); });
    return {state: next, events: events};
}

function delivered(previous, event) {
    var next = JSON.parse(JSON.stringify(previous || {})), state = next[event.key];
    if (!state || state.reset !== event.reset || !state.fired) return next;
    if (state.fired.indexOf(event.kind) < 0) state.fired.push(event.kind);
    state.pending = (state.pending || []).filter(function(item) { return item.kind !== event.kind; });
    return next;
}

function summary(entries) {
    return entries.map(function(row) {
        var text = row.provider.toUpperCase() + (row.authFile && row.accountLabel && row.accountLabel.indexOf("@") < 0 ? " · " + row.accountLabel : "");
        (row.windows || []).forEach(function(window) { text += "\n" + window.label + ": " + window.remaining + "% remaining"; });
        (row.metrics || []).forEach(function(metric) { text += "\n" + metric.label + ": " + metric.value + " " + metric.unit; });
        if (row.error) text += "\n" + row.error;
        return text;
    }).join("\n\n");
}
