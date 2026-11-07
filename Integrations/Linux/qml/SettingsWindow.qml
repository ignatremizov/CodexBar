import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../Shared/Usage.js" as Usage

ApplicationWindow {
    id: window
    title: "Settings"
    width: 680; height: 720
    minimumWidth: 500; minimumHeight: 480
    property string feedback: ""
    property int section: 0
    property var providerOrder: []
    property var orderedCodexAccounts: []
    function availableMetrics() {
        var seen = {}, result = [];
        desktop.usageEntries.forEach(function(entry) {
            Usage.orderedMetrics(entry, desktop.settings.metricOrder).forEach(function(metric) {
                var id = entry.provider + "/" + metric.key;
                if (seen[id]) return;
                seen[id] = true;
                result.push({provider: entry.provider, key: metric.key, label: metric.label,
                    visible: desktop.settings.hiddenMetrics.indexOf(id) < 0});
            });
        });
        return result;
    }
    function moveProvider(index, offset) {
        var order = providerOrder.slice();
        var item = order.splice(index, 1)[0]; order.splice(index + offset, 0, item);
        providerOrder = order;
    }
    function moveCodexAccount(index, offset) {
        var nextIndex = index + offset;
        if (index < 0 || index >= orderedCodexAccounts.length || nextIndex < 0 || nextIndex >= orderedCodexAccounts.length) return;
        var accounts = orderedCodexAccounts.slice();
        var item = accounts.splice(index, 1)[0]; accounts.splice(nextIndex, 0, item);
        orderedCodexAccounts = accounts;
    }
    onClosing: function(event) { event.accepted = false; hide(); }
    onVisibleChanged: if (visible) load()
    function load() {
        var s = desktop.settings;
        provider.editText = s.provider; source.currentIndex = source.model.indexOf(s.source);
        account.value = s.accountIndex; allAccounts.checked = s.allAccounts;
        var codexIndex = 0;
        for (var i = 0; i < desktop.codexAuthFiles.length; ++i) {
            if (desktop.codexAuthFiles[i].file === s.codexAuthFile || desktop.codexAuthFiles[i].selected) {
                codexIndex = i; break;
            }
        }
        codexAccount.currentIndex = codexIndex;
        identity.checked = s.showIdentity; costs.checked = s.showCosts; status.checked = s.showStatus;
        notices.checked = s.notifications; threshold.value = s.notifyThreshold; interval.value = s.refreshSeconds;
        noticeLow.checked = s.notifyLow; noticePace.checked = s.notifyPace; noticeReset.checked = s.notifyReset;
        providerOrder = s.providerOrder.slice();
        orderedCodexAccounts = desktop.codexAuthFiles.slice();
        quota.currentIndex = quota.model.indexOf(s.quotaDisplay);
        reset.currentIndex = reset.model.indexOf(s.resetDisplay);
        trayStyle.currentIndex = trayStyle.model.indexOf(s.trayStyle);
        theme.checked = s.followOmarchyTheme; pace.checked = s.showPace; warnings.checked = s.warningColors;
        refreshOnOpen.checked = s.refreshOnOpen;
        tray.checked = s.showTray; executable.text = s.executable; feedback = "";
        warmupCLI.text = s.codexWarmupCLI; warmupModel.text = s.codexWarmupModel;
        agyCLI.text = s.antigravityWarmupCLI;
        agyGemini.text = s.antigravityWarmupGeminiModel;
        agyThirdParty.text = s.antigravityWarmupThirdPartyModel;
        agyArgon.text = s.antigravityWarmupArgonModel;
    }
    Shortcut { sequence: "Escape"; onActivated: window.hide() }
    header: ToolBar {
        Label { anchors.left: parent.left; anchors.leftMargin: 24; anchors.verticalCenter: parent.verticalCenter; text: "Settings"; font.pixelSize: 22; font.bold: true }
        implicitHeight: 64
    }
    ColumnLayout {
        anchors.fill: parent; anchors.margins: 16; spacing: 12
        TabBar {
            Layout.fillWidth: true
            currentIndex: window.section
            TabButton { text: "General"; onClicked: window.section = 0 }
            TabButton { text: "Providers"; onClicked: window.section = 1 }
            TabButton { text: "Advanced"; onClicked: window.section = 2 }
        }
        ScrollView {
            id: scroll
            Layout.fillWidth: true; Layout.fillHeight: true
            contentWidth: availableWidth; clip: true
            ColumnLayout {
                width: scroll.availableWidth; spacing: 20
                GroupBox {
                    title: "Provider"; Layout.fillWidth: true; visible: window.section === 1
                    contentItem: ColumnLayout {
                        spacing: 10
                        Label { text: "Provider" }
                        ComboBox {
                            id: provider; Layout.fillWidth: true; editable: true
                            model: ["codex", "claude", "both", "enabled", "cursor", "gemini", "copilot", "antigravity", "custom", "all"]
                            validator: RegularExpressionValidator { regularExpression: /^[a-z0-9-]{1,80}$/ }
                        }
                        ColumnLayout {
                            visible: provider.editText === "custom"
                            Layout.fillWidth: true
                            RowLayout {
                                Layout.fillWidth: true
                                ComboBox { id: available; model: desktop.providers; textRole: "displayName"; Layout.fillWidth: true }
                                Button {
                                    text: "Add"
                                    enabled: available.currentIndex >= 0
                                    onClicked: {
                                        var id = desktop.providers[available.currentIndex].provider;
                                        if (window.providerOrder.indexOf(id) < 0) window.providerOrder = window.providerOrder.concat([id]);
                                    }
                                }
                            }
                            Repeater {
                                model: window.providerOrder
                                RowLayout {
                                    required property string modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    Label { text: Usage.providerName(modelData); Layout.fillWidth: true; wrapMode: Text.Wrap }
                                    Button { text: "↑"; Accessible.name: "Move " + modelData + " up"; enabled: index > 0; onClicked: window.moveProvider(index, -1) }
                                    Button { text: "↓"; Accessible.name: "Move " + modelData + " down"; enabled: index < window.providerOrder.length - 1; onClicked: window.moveProvider(index, 1) }
                                    Button { text: "Remove"; onClicked: { var order = window.providerOrder.slice(); order.splice(index, 1); window.providerOrder = order; } }
                                }
                            }
                        }
                        Label { text: "Choose custom to select and order providers, or enabled to follow your CLI configuration."; Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.65 }
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "Source"; Layout.fillWidth: true }
                            ComboBox { id: source; model: ["auto", "oauth", "cli", "api", "web"] }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            visible: provider.editText === "codex"
                            Label { text: "Codex account"; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            ComboBox {
                                id: codexAccount
                                Layout.preferredWidth: 260
                                model: desktop.codexAuthFiles
                                textRole: "label"
                                valueRole: "file"
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            visible: provider.editText !== "codex"
                            Label { text: "Account (0 = default)"; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            SpinBox { enabled: !allAccounts.checked && ["custom", "both", "all", "enabled"].indexOf(provider.editText) < 0; id: account; from: 0; to: 999; editable: true }
                        }
                        Option { visible: provider.editText !== "codex"; enabled: ["custom", "both", "all", "enabled"].indexOf(provider.editText) < 0; id: allAccounts; text: "All accounts" }
                        Option { id: identity; text: "Show account identity" }
                        RowLayout {
                            Layout.fillWidth: true
                            ComboBox { id: loginProvider; model: ["codex", "claude"]; Layout.fillWidth: true }
                            Button { text: "Sign in…"; onClicked: { if (desktop.accountAction(loginProvider.currentText, "login")) window.feedback = "Finish signing in in the terminal, then refresh usage."; } }
                            Button { text: "Sign out…"; onClicked: signOut.open() }
                        }
                        Label { text: "Sign-in opens your provider CLI in a terminal. Account selection above only changes displayed usage."; Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.65 }
                    }
                }
                GroupBox {
                    title: "Codex account order"
                    Layout.fillWidth: true
                    visible: window.section === 1 && window.orderedCodexAccounts.length > 1
                    contentItem: ColumnLayout {
                        spacing: 6
                        Repeater {
                            model: window.orderedCodexAccounts
                            RowLayout {
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                Label { text: modelData.label; Layout.fillWidth: true; elide: Text.ElideRight }
                                Button {
                                    text: "↑"
                                    objectName: "move-account-up:" + modelData.file
                                    Accessible.name: "Move " + modelData.label + " up"
                                    enabled: index > 0
                                    onClicked: window.moveCodexAccount(index, -1)
                                }
                                Button {
                                    text: "↓"
                                    objectName: "move-account-down:" + modelData.file
                                    Accessible.name: "Move " + modelData.label + " down"
                                    enabled: index < window.orderedCodexAccounts.length - 1
                                    onClicked: window.moveCodexAccount(index, 1)
                                }
                            }
                        }
                    }
                }
                GroupBox {
                    title: "Codex warm-up · uses quota"
                    Layout.fillWidth: true
                    visible: window.section === 1 && desktop.codexAuthFiles.length > 0
                    contentItem: ColumnLayout {
                        spacing: 8
                        Label {
                            text: "Send one ephemeral ping, without saving a rollout. Auto-ping is off by default and runs once after a known weekly reset, while CodexBar is running. It cannot reset an exhausted limit early."
                            Layout.fillWidth: true; wrapMode: Text.Wrap
                        }
                        Label { text: "Codex executable · activity checks and warm-up (not CodexBarCLI)"; Layout.fillWidth: true; wrapMode: Text.Wrap }
                        TextField { id: warmupCLI; Layout.fillWidth: true; placeholderText: "codex"; selectByMouse: true }
                        Label { text: "Warm-up model (low reasoning)" }
                        TextField { id: warmupModel; Layout.fillWidth: true; selectByMouse: true; placeholderText: "gpt-5.6-luna" }
                        Label {
                            text: "The bundled minimal catalogue supports gpt-5.6-luna; blank also selects it. Save executable/model changes first. Account actions below apply immediately. Check an account to learn its reset time; unknown timers are never guessed."
                            Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.7
                        }
                        Repeater {
                            model: desktop.codexWarmupAccounts
                            ColumnLayout {
                                required property var modelData
                                Layout.fillWidth: true; spacing: 3
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: modelData.label; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
                                    Button {
                                        text: "Ping now…"; enabled: !desktop.busy
                                        onClicked: warmupConsent.ask(modelData.file, modelData.label, false)
                                    }
                                    Button {
                                        text: modelData.enabled && !modelData.paused ? "Disable auto-ping" : "Enable auto-ping…"
                                        enabled: !desktop.busy
                                        onClicked: {
                                            if (modelData.enabled && !modelData.paused) desktop.setCodexAutoPing(modelData.file, false);
                                            else warmupConsent.ask(modelData.file, modelData.label, true);
                                        }
                                    }
                                }
                                Label {
                                    text: (modelData.paused ? "Paused · " : modelData.enabled ? "Auto-ping on · " : "Auto-ping off · ") +
                                        (modelData.status || "No ping sent") +
                                        (modelData.enabled && modelData.resetAt ? "\nScheduled after reset: " + new Date(modelData.resetAt).toLocaleString() : "")
                                    Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.8
                                }
                            }
                        }
                    }
                }
                GroupBox {
                    title: "Antigravity warm-up · agy account · uses quota"
                    Layout.fillWidth: true; visible: window.section === 1
                    contentItem: ColumnLayout {
                        spacing: 8
                        Label {
                            text: "Weekly Auto follows quota resets. Daily five-hour warm-up targets a chosen local time, initially 06:30 for a reset around 11:30. Argon has its own weekly-only pool. Each pool has independent switches, off by default."
                            Layout.fillWidth: true; wrapMode: Text.Wrap
                        }
                        Label { text: "agy executable" }
                        TextField { id: agyCLI; Layout.fillWidth: true; placeholderText: "agy"; selectByMouse: true }
                        Label { text: "Shared Gemini model (uses the model's effort preset)" }
                        TextField { id: agyGemini; Layout.fillWidth: true; selectByMouse: true }
                        Label { text: "Gemini 4 Argon model (weekly-only; default low preset)" }
                        TextField { id: agyArgon; objectName: "agyArgonModel"; Layout.fillWidth: true; selectByMouse: true }
                        Label { text: "Claude/GPT model (uses the model's effort preset)" }
                        TextField { id: agyThirdParty; Layout.fillWidth: true; selectByMouse: true }
                        Label {
                            text: "Uses the native agy sign-in, not a separately selected Google OAuth or desktop-app account. The model runs with temporary history, restrictive permissions, and paid AI credits disabled. Save model/path changes first."
                            Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.7
                        }
                        Repeater {
                            model: desktop.antigravityWarmupPools
                            ColumnLayout {
                                required property var modelData
                                objectName: "agyWarmupPool:" + modelData.family
                                Layout.fillWidth: true; spacing: 3
                                RowLayout {
                                    Layout.fillWidth: true
                                    Label { text: modelData.label; font.bold: true; Layout.fillWidth: true }
                                    Button {
                                        text: "Ping now…"; enabled: !desktop.busy && modelData.available
                                        onClicked: agyConsent.ask(modelData.family, modelData.label, false)
                                    }
                                    Button {
                                        text: modelData.enabled && !modelData.paused ? "Disable auto-ping" : "Enable auto-ping…"
                                        enabled: !desktop.busy && (modelData.available || modelData.enabled)
                                        onClicked: {
                                            if (modelData.enabled && !modelData.paused) desktop.setAntigravityAutoPing(modelData.family, false);
                                            else agyConsent.ask(modelData.family, modelData.label, true);
                                        }
                                    }
                                }
                                Label {
                                    text: (modelData.paused ? "Paused · " : modelData.enabled ? "Auto-ping on · " : "Auto-ping off · ") +
                                        (modelData.status || "No ping sent") +
                                        (modelData.enabled && modelData.resetAt ? "\nAfter weekly reset: " + new Date(modelData.resetAt).toLocaleString() : "")
                                    Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.8
                                }
                                RowLayout {
                                    objectName: "agyMorning:" + modelData.family
                                    visible: modelData.supportsMorning
                                    Layout.fillWidth: true
                                    Label { text: "Daily five-hour warm-up"; Layout.fillWidth: true }
                                    TextField {
                                        id: morningTime
                                        text: modelData.morningTime
                                        placeholderText: "06:30"; maximumLength: 5
                                        Layout.preferredWidth: 78
                                        validator: RegularExpressionValidator { regularExpression: /(?:[01][0-9]|2[0-3]):[0-5][0-9]/ }
                                        Accessible.name: modelData.label + " daily ping time (local HH:mm)"
                                    }
                                    Button {
                                        text: modelData.morningEnabled && !modelData.paused ? "Disable daily" : "Enable daily…"
                                        enabled: !desktop.busy && (modelData.available || modelData.morningEnabled) && morningTime.acceptableInput
                                        onClicked: {
                                            if (modelData.morningEnabled && !modelData.paused)
                                                desktop.setAntigravityMorningPing(modelData.family, false, modelData.morningTime);
                                            else agyMorningConsent.ask(modelData.family, modelData.label, morningTime.text);
                                        }
                                    }
                                    Button {
                                        text: "Apply time…"
                                        visible: modelData.morningEnabled && !modelData.paused
                                        enabled: !desktop.busy && morningTime.acceptableInput && morningTime.text !== modelData.morningTime
                                        onClicked: agyMorningConsent.ask(modelData.family, modelData.label, morningTime.text)
                                    }
                                }
                                Label {
                                    visible: modelData.supportsMorning
                                    text: (modelData.paused && modelData.morningEnabled ? "Daily ping paused · " : "") +
                                        (modelData.morningStatus || "Daily ping off") +
                                        (modelData.morningEnabled && !modelData.paused && modelData.morningNextAt ?
                                            "\nNext daily check: " + new Date(modelData.morningNextAt).toLocaleString() : "")
                                    Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.8
                                }
                                RowLayout {
                                    objectName: "agyFollowup:" + modelData.family
                                    visible: modelData.supportsMorning
                                    Layout.fillWidth: true
                                    Label { text: "One ping after morning reset"; Layout.fillWidth: true; wrapMode: Text.Wrap }
                                    Button {
                                        text: modelData.followupEnabled ? "Disable follow-up" : "Enable follow-up…"
                                        enabled: !desktop.busy && (modelData.followupEnabled ||
                                            (modelData.morningEnabled && !modelData.paused && modelData.available))
                                        onClicked: {
                                            if (modelData.followupEnabled) desktop.setAntigravityFollowupPing(modelData.family, false);
                                            else agyFollowupConsent.ask(modelData.family, modelData.label);
                                        }
                                    }
                                }
                                Label {
                                    visible: modelData.supportsMorning
                                    text: modelData.paused && modelData.followupEnabled ? "Follow-up paused" :
                                        modelData.followupNextAt ? "Follow-up: " + new Date(modelData.followupNextAt).toLocaleString() :
                                        modelData.followupStatus || "Off · requires a confirmed daily warm-up; no five-hour repeat loop"
                                    Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.8
                                }
                            }
                        }
                    }
                }
                GroupBox {
                    title: "Updates"; Layout.fillWidth: true; visible: window.section === 0
                    contentItem: ColumnLayout {
                        spacing: 10
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "Refresh every (seconds)"; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            SpinBox { id: interval; from: 60; to: 3600; stepSize: 60; editable: true }
                        }
                        Option { id: refreshOnOpen; text: "Refresh when opening usage" }
                        Option { id: notices; text: "Notify about low quota, resets, and outages" }
                        Option { id: noticeLow; text: "Almost out: remaining-quota threshold"; enabled: notices.checked }
                        Option { id: noticePace; text: "Pace worsens or quota will run out before reset"; enabled: notices.checked }
                        Option { id: noticeReset; text: "Quota window resets"; enabled: notices.checked }
                        RowLayout {
                            Layout.fillWidth: true; enabled: notices.checked
                            Label { text: "Remaining quota threshold (%)"; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            SpinBox { id: threshold; from: 1; to: 99; editable: true }
                        }
                        Option { id: status; text: "Service status" }
                    }
                }
                GroupBox {
                    title: "Desktop"; Layout.fillWidth: true; visible: window.section === 0
                    contentItem: ColumnLayout {
                        spacing: 10
                        Button {
                            text: desktop.launchAtLogin ? "Disable start at login" : "Enable start at login"
                            onClicked: desktop.setLaunchAtLogin(!desktop.launchAtLogin)
                        }
                        Option { id: tray; text: "Tray icon" }
                        Label { text: "Optional with the Omarchy widget. CodexBar is also available in the application launcher."; Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.65 }
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "Tray style"; Layout.fillWidth: true }
                            ComboBox { id: trayStyle; model: ["meters", "icon"] }
                        }
                        Option { id: costs; text: "Local spending" }
                    }
                }
                GroupBox {
                    title: "Display"; Layout.fillWidth: true; visible: window.section === 0
                    contentItem: ColumnLayout {
                        spacing: 10
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "Quota"; Layout.fillWidth: true }
                            ComboBox { id: quota; model: ["remaining", "used"] }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            Label { text: "Reset time"; Layout.fillWidth: true }
                            ComboBox { id: reset; model: ["countdown", "absolute", "both"] }
                        }
                        Option { id: theme; text: "Follow Omarchy theme colors" }
                        Option { id: pace; text: "Show pace" }
                        Option { id: warnings; text: "Highlight low quota" }
                    }
                }
                GroupBox {
                    title: "Visible metrics"; Layout.fillWidth: true; visible: window.section === 0
                    contentItem: ColumnLayout {
                        spacing: 6
                        Label { text: "These changes apply immediately to each provider's metrics. Account cards stay visible. Codex spend and credits appear only when non-zero."; Layout.fillWidth: true; wrapMode: Text.Wrap }
                        Repeater {
                            model: window.availableMetrics()
                            RowLayout {
                                required property var modelData
                                Layout.fillWidth: true
                                CheckBox {
                                    text: Usage.providerName(modelData.provider) + " · " + modelData.label
                                    checked: modelData.visible; Layout.fillWidth: true
                                    onClicked: desktop.setMetricVisible(modelData.provider, modelData.key, checked)
                                }
                                ToolButton { text: "↑"; onClicked: desktop.moveMetric(modelData.provider, modelData.key, -1) }
                                ToolButton { text: "↓"; onClicked: desktop.moveMetric(modelData.provider, modelData.key, 1) }
                            }
                        }
                    }
                }
                GroupBox {
                    title: "CLI"; Layout.fillWidth: true; visible: window.section === 2
                    contentItem: ColumnLayout {
                        spacing: 10
                        Label { text: "Executable" }
                        TextField { id: executable; Layout.fillWidth: true; selectByMouse: true; placeholderText: "codexbar" }
                    }
                }
            }
        }
        Label { text: desktop.configError || window.feedback; visible: text !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap }
        RowLayout {
            Layout.fillWidth: true
            Label { text: "Closing windows keeps CodexBar running."; Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.65; font.pixelSize: 12 }
            Button { text: "Cancel"; onClicked: window.hide() }
            Button {
                objectName: "saveSettings"
                text: "Save"; highlighted: true
                onClicked: {
                    if (desktop.saveSettings({provider: provider.editText.trim(), source: source.currentText,
                        accountIndex: account.value, allAccounts: allAccounts.checked, showIdentity: identity.checked,
                        codexAuthFile: provider.editText === "codex" && codexAccount.currentIndex >= 0
                            ? codexAccount.currentValue : desktop.settings.codexAuthFile,
                        codexAccountOrder: window.orderedCodexAccounts.map(function(account) { return account.file; }),
                        showCosts: costs.checked, showStatus: status.checked, notifications: notices.checked,
                        notifyLow: noticeLow.checked, notifyPace: noticePace.checked, notifyReset: noticeReset.checked,
                        notifyThreshold: threshold.value, refreshSeconds: interval.value,
                        providerOrder: window.providerOrder, quotaDisplay: quota.currentText, resetDisplay: reset.currentText,
                        followOmarchyTheme: theme.checked, showPace: pace.checked, warningColors: warnings.checked, trayStyle: trayStyle.currentText,
                        refreshOnOpen: refreshOnOpen.checked, showTray: tray.checked, executable: executable.text.trim(),
                        codexWarmupCLI: warmupCLI.text.trim(), codexWarmupModel: warmupModel.text.trim(),
                        antigravityWarmupCLI: agyCLI.text.trim(), antigravityWarmupGeminiModel: agyGemini.text.trim(),
                        antigravityWarmupThirdPartyModel: agyThirdParty.text.trim(), antigravityWarmupArgonModel: agyArgon.text.trim()})) {
                        window.load();
                        window.feedback = "Settings saved";
                    }
                }
            }
        }
    }
    Dialog {
        id: warmupConsent
        property string accountFile: ""
        property string accountLabel: ""
        property bool automatic: false
        function ask(file, label, autoPing) {
            accountFile = file; accountLabel = label; automatic = autoPing; open();
        }
        title: (automatic ? "Enable auto-ping for " : "Send ping to ") + accountLabel + "?"
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Cancel | Dialog.Ok
        Label {
            text: warmupConsent.automatic
                ? "This permits one real Codex ping after each known weekly reset for this account. It consumes quota, may start the next usage window, and runs only while CodexBar is open. No rollout is saved. A failed or uncertain attempt is not automatically retried."
                : "Send one real Codex prompt: ping. This consumes quota. No rollout is saved, and the active Codex account is not switched."
            wrapMode: Text.Wrap; width: Math.min(window.width - 80, 400)
        }
        onAccepted: {
            var ok = automatic ? desktop.setCodexAutoPing(accountFile, true) : desktop.pingCodexAccount(accountFile);
            window.feedback = ok ? (automatic ? "Auto-ping enabled for " + accountLabel : "Ping started for " + accountLabel)
                : "Action not started. Check the account warm-up status or wait for the current check.";
        }
    }
    Dialog {
        id: signOut
        title: "Sign out of " + loginProvider.currentText + "?"
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Cancel | Dialog.Ok
        Label { text: "This signs out the provider CLI on this machine."; wrapMode: Text.Wrap; width: Math.min(window.width - 80, 350) }
        onAccepted: desktop.accountAction(loginProvider.currentText, "logout")
    }
    Dialog {
        id: agyConsent
        property string family: ""
        property string label: ""
        property bool automatic: false
        function ask(pool, name, autoPing) { family = pool; label = name; automatic = autoPing; open(); }
        title: (automatic ? "Enable agy auto-ping for " : "Send agy ping to ") + label + "?"
        anchors.centerIn: parent; modal: true
        standardButtons: Dialog.Cancel | Dialog.Ok
        Label {
            text: (agyConsent.automatic ? "Allow one ping after each observed weekly reset, with hourly quota checks. " : "Send the single prompt: ping. ") +
                "Uses the agy CLI's signed-in account and consumes quota. Paid AI credits are disabled. " +
                "The model runs in a temporary profile; an uncertain sent attempt is not automatically retried."
            wrapMode: Text.Wrap; width: Math.min(window.width - 80, 400)
        }
        onAccepted: {
            var ok = automatic ? desktop.setAntigravityAutoPing(family, true) : desktop.pingAntigravity(family);
            window.feedback = ok ? (automatic ? "agy auto-ping enabled for " : "agy ping started for ") + label :
                "Action not started. Check agy sign-in and warm-up status, or wait for the current check.";
        }
    }
    Dialog {
        id: agyMorningConsent
        property string family: ""
        property string label: ""
        property string time: "06:30"
        function ask(pool, name, at) { family = pool; label = name; time = at; open(); }
        title: "Daily " + time + " agy ping · " + label + "?"
        anchors.centerIn: parent; modal: true
        standardButtons: Dialog.Cancel | Dialog.Ok
        Label {
            text: "Send one ping at the chosen local time each day to target a reset about five hours later. " +
                "Skips a running five-hour window, unknown or exhausted quota, and attempts more than ten minutes late. " +
                "Uses the agy CLI account and consumes quota, with paid AI credits disabled. " +
                "CodexBar must be running. Weekly Auto stays separate; uncertain sent attempts pause the pool."
            wrapMode: Text.Wrap; width: Math.min(window.width - 80, 400)
        }
        onAccepted: {
            var ok = desktop.setAntigravityMorningPing(family, true, time);
            window.feedback = ok ? "Daily " + time + " warm-up enabled for " + label :
                "Not scheduled. Check the time, agy sign-in, and current check status.";
        }
    }
    Dialog {
        id: agyFollowupConsent
        property string family: ""
        property string label: ""
        function ask(pool, name) { family = pool; label = name; open(); }
        title: "Morning-reset follow-up · " + label + "?"
        anchors.centerIn: parent; modal: true
        standardButtons: Dialog.Cancel | Dialog.Ok
        Label {
            text: "Allow one additional ping after the morning warm-up's confirmed reset plus one minute " +
                "(normally around 11:31 after a 06:30 start). Skips missing morning pings, active or exhausted quota, " +
                "and checks more than ten minutes late. Uses agy quota with paid AI credits disabled. " +
                "Does not repeat every five hours. Disabling daily warm-up also disables the follow-up."
            wrapMode: Text.Wrap; width: Math.min(window.width - 80, 400)
        }
        onAccepted: {
            window.feedback = desktop.setAntigravityFollowupPing(family, true) ? "Morning-reset follow-up enabled for " + label :
                "Not enabled. Enable the daily warm-up first, and check agy sign-in and current check status.";
        }
    }
    component Option: CheckBox {
        Layout.fillWidth: true
        contentItem: Text {
            text: parent.text
            font: parent.font
            color: parent.palette.windowText
            leftPadding: parent.indicator.width + parent.spacing
            verticalAlignment: Text.AlignVCenter
            wrapMode: Text.Wrap
        }
    }
}
