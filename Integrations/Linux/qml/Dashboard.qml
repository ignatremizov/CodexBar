import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../Shared/Usage.js" as Usage

ApplicationWindow {
    id: window
    title: "Usage & Spend"
    width: 900; height: 700
    minimumWidth: 480; minimumHeight: 420
    property int selectedTab: 0
    property var activityViews: ({})
    readonly property bool refreshing: selectedTab === 0 ? desktop.busy : selectedTab === 2 ? desktop.activityBusy : desktop.costBusy
    function refreshCurrent() {
        if (selectedTab === 0) desktop.refresh();
        else if (selectedTab === 2) desktop.refreshAccountActivity();
        else desktop.refreshCosts();
    }
    onClosing: function(event) { event.accepted = false; hide(); }
    Shortcut { sequence: "Ctrl+R"; onActivated: window.refreshCurrent() }
    Shortcut { sequence: "Ctrl+,"; onActivated: desktop.showWindow("settings") }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Escape"; onActivated: window.hide() }
    header: ToolBar {
        RowLayout {
            anchors.fill: parent; anchors.margins: 10
            Label { text: "CodexBar"; font.pixelSize: 22; font.bold: true; Layout.fillWidth: true }
            ToolButton {
                text: "Menu"
                onClicked: appMenu.open()
                Menu {
                    id: appMenu
                    MenuItem { text: "Copy summary"; enabled: desktop.entries.length > 0; onTriggered: desktop.copySummary() }
                    MenuSeparator {}
                    MenuItem { text: "Quit CodexBar"; onTriggered: Qt.quit() }
                }
            }
            ToolButton { text: "Settings…"; onClicked: desktop.showWindow("settings") }
        }
        implicitHeight: 64
    }
    ColumnLayout {
        anchors.fill: parent; anchors.margins: width < 500 ? 8 : 12
        spacing: 8
        TabBar {
            Layout.fillWidth: true
            currentIndex: window.selectedTab
            TabButton { text: "Usage"; onClicked: { window.selectedTab = 0; desktop.showWindow("usage"); } }
            TabButton { text: "Spending"; onClicked: { window.selectedTab = 1; desktop.showWindow("spending"); } }
            TabButton { text: "Account activity"; onClicked: { window.selectedTab = 2; desktop.showWindow("activity"); } }
        }
        Label {
            Layout.fillWidth: true; wrapMode: Text.Wrap
            visible: window.selectedTab === 0
            text: desktop.error || (desktop.busy ? "Refreshing usage…" : desktop.stale ? "Usage is out of date" :
                desktop.updated ? "Updated " + desktop.updated : "Waiting for usage…")
        }
        Label { text: desktop.cacheError; visible: text !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap }
        ScrollView {
            id: scroll
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            ColumnLayout {
                width: scroll.availableWidth
                spacing: window.selectedTab === 0 && desktop.settings.provider === "codex" ? 6 : 16
                Repeater {
                    model: window.selectedTab === 0 ? desktop.usageEntries : []
                    UsageCard { required property var modelData; entry: modelData }
                }
                Label {
                    visible: window.selectedTab === 2
                    Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.7
                    text: "Codex-reported tokens for each account, using the same source as /usage. UTC dates; reporting may lag, and missing days are not assumed to be zero. Separate from local cost estimates. Each check starts and closes its own private stdio server."
                }
                Label {
                    visible: window.selectedTab === 2 && desktop.accountActivity.length === 0
                    text: "No named Codex accounts found. Sign in with your Codex CLI first."
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                }
                Repeater {
                    model: window.selectedTab === 2 ? desktop.accountActivity : []
                    AccountActivityCard {
                        required property var modelData
                        entry: modelData
                        viewState: window.activityViews[modelData.authFile] || ({expanded: false, mode: "daily"})
                        onChangeView: function(expanded, mode) {
                            var next = Object.assign({}, window.activityViews)
                            next[modelData.authFile] = {expanded: expanded, mode: mode}
                            window.activityViews = next
                        }
                    }
                }
                Label {
                    visible: window.selectedTab === 1
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: "Local Codex, Claude, and Antigravity history. Dollar figures are API-equivalent estimates, not subscription bills. Shared history is not assigned to the selected account. Ephemeral sessions are not in these logs."
                    opacity: 0.7
                }
                Label {
                    visible: window.selectedTab === 1
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                    text: !desktop.settings.showCosts ? "Enable local spending in Settings." : desktop.costBusy ? "Reading local history…" : desktop.costError
                }
                Repeater {
                    model: window.selectedTab === 1 && desktop.settings.showCosts ? desktop.spending : []
                    Frame {
                        required property var modelData
                        property bool showTokens: modelData.provider === "antigravity"
                        property bool showModels: false
                        Layout.fillWidth: true; padding: 14
                        contentItem: ColumnLayout {
                            spacing: 12
                            Label { text: Usage.providerName(modelData.provider); font.pixelSize: 18; font.bold: true }
                            Label { text: Usage.provenance(modelData.provenance); opacity: 0.65; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            Label { text: modelData.scope; opacity: 0.65; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            Label { text: modelData.error; visible: text !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            Label { text: "Today  " + Usage.money(modelData.today) + "     Yesterday  " + Usage.money(modelData.yesterday) + "     30 days  " + Usage.money(modelData.month); font.pixelSize: 18; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            Label { text: Usage.count(modelData.tokens) + " tokens" }
                            Label {
                                Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.7
                                text: "Input " + Usage.count(modelData.input) + " · output " + Usage.count(modelData.output) + " · cached " + Usage.count(modelData.cached)
                            }
                            Label { text: modelData.coverage; opacity: 0.7; Layout.fillWidth: true; wrapMode: Text.Wrap }
                            Label {
                                visible: modelData.partialPrice
                                text: "Partial estimate · no complete price for: " + modelData.unpricedModels.join(", ") + ". Their measured tokens remain visible."
                                Layout.fillWidth: true; wrapMode: Text.Wrap
                            }
                            RowLayout {
                                Button { text: "Tokens"; checked: showTokens; checkable: true; onClicked: showTokens = true }
                                Button { text: "Cost"; checked: !showTokens; checkable: true; onClicked: showTokens = false }
                                Button { text: showModels ? "Hide models" : "Model breakdown"; onClicked: showModels = !showModels }
                            }
                            UsageChart { Layout.fillWidth: true; chart: showTokens ? modelData.tokenChart : modelData.chart }
                            Repeater {
                                model: showModels ? modelData.breakdowns : []
                                RowLayout {
                                    required property var modelData
                                    Layout.fillWidth: true
                                    Label { text: modelData.name; Layout.fillWidth: true; wrapMode: Text.Wrap }
                                    Label { text: Usage.count(modelData.tokens) + " tokens" }
                                    Label { text: Usage.money(modelData.cost) + (modelData.unknown && modelData.cost !== null ? " (partial)" : "") }
                                }
                            }
                        }
                    }
                }
                Item { Layout.fillHeight: true }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Button {
                text: window.refreshing ? "Refreshing…" : window.selectedTab === 2 ? "Refresh selected account" : "Refresh"
                enabled: !window.refreshing && (window.selectedTab !== 1 || desktop.settings.showCosts)
                onClicked: window.refreshCurrent()
            }
            Button {
                text: "Check all account activity"
                visible: window.selectedTab === 2 && desktop.accountActivity.length > 1
                enabled: !desktop.activityBusy && !desktop.warmupBusy
                onClicked: desktop.checkAllAccountActivity()
            }
            Button {
                text: "Check all Codex accounts"
                visible: window.selectedTab === 0 && desktop.codexAuthFiles.length > 1 &&
                    (desktop.settings.provider === "codex" ||
                     (desktop.settings.provider === "custom" && desktop.settings.providerOrder.indexOf("codex") >= 0))
                enabled: !window.refreshing
                onClicked: desktop.checkAllCodexAuthFiles()
            }
            Item { Layout.fillWidth: true }
            Button { text: "Close"; onClicked: window.hide() }
        }
    }
}
