import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../Shared/Usage.js" as Usage

Frame {
    id: root
    required property var entry
    readonly property var activity: entry.activity || {}
    readonly property var summary: activity.summary || {}
    property var viewState: ({expanded: false, mode: "daily"})
    readonly property bool expanded: !!viewState.expanded
    readonly property string chartMode: viewState.mode || "daily"
    signal changeView(bool expanded, string mode)
    Layout.fillWidth: true
    padding: 10
    contentItem: ColumnLayout {
        spacing: 6
        RowLayout {
            Layout.fillWidth: true
            Label { text: root.entry.accountLabel; font.bold: true; font.pixelSize: 16; Layout.fillWidth: true; textFormat: Text.PlainText }
            Label { text: "Selected"; visible: root.entry.selected; opacity: 0.65 }
            Button {
                text: root.entry.checking ? "Checking…" : "Check"
                enabled: !root.entry.checking && root.entry.eligible && !desktop.warmupBusy
                onClicked: desktop.checkAccountActivity(root.entry.authFile)
            }
        }
        Label { text: root.entry.freshness || "Not checked"; opacity: 0.65; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Label { text: root.entry.error || root.entry.cacheError || ""; visible: text !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap; textFormat: Text.PlainText }
        Label {
            visible: !!root.activity.summary
            text: "Lifetime  " + Usage.count(root.summary.lifetimeTokens) + " tokens     Peak day  " + Usage.count(root.summary.peakDailyTokens) + " tokens"
            Layout.fillWidth: true; wrapMode: Text.Wrap
        }
        RowLayout {
            visible: !!root.activity.summary
            Layout.fillWidth: true
            Label {
                text: "Current streak  " + Usage.count(root.summary.currentStreakDays) + " days"
                opacity: 0.7; Layout.fillWidth: true; wrapMode: Text.Wrap
            }
            Button { text: root.expanded ? "Hide history" : "Show history"; onClicked: root.changeView(!root.expanded, root.chartMode) }
        }
        ColumnLayout {
            visible: root.expanded && !!root.activity.summary
            Layout.fillWidth: true
            Label {
                text: "Longest streak  " + Usage.count(root.summary.longestStreakDays) + " days · Longest turn  " + Usage.count(root.summary.longestRunningTurnSec) + " seconds"
                Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.7
            }
            RowLayout {
                Button { text: "Daily"; checkable: true; checked: root.chartMode === "daily"; onClicked: root.changeView(root.expanded, "daily") }
                Button { text: "Weekly"; checkable: true; checked: root.chartMode === "weekly"; onClicked: root.changeView(root.expanded, "weekly") }
                Button { text: "Cumulative"; checkable: true; checked: root.chartMode === "cumulative"; onClicked: root.changeView(root.expanded, "cumulative") }
            }
            UsageChart { Layout.fillWidth: true; chart: Usage.accountActivityChart(root.activity, root.chartMode) }
            Label {
                text: !Array.isArray(root.activity.dailyUsageBuckets) ? "Daily activity was not supplied by Codex." :
                    root.activity.dailyUsageBuckets.length === 0 ? "No daily activity returned." :
                    "Latest 120 reported periods · weekly/cumulative values sum supplied days only, not the lifetime total."
                Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.65
            }
        }
    }
}
