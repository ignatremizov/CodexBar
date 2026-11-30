import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../Shared/Usage.js" as Usage

Frame {
    id: root
    required property var entry
    property color accent: palette.highlight
    readonly property bool compactCodexAccount: entry.provider === "codex" && !!entry.authFile
    readonly property bool compactQuotaCard: compactCodexAccount || entry.provider === "antigravity"
    readonly property var planStyle: Usage.codexPlanStyle(entry.plan, palette.window.hslLightness < 0.5)
    padding: compactCodexAccount ? 8 : compactQuotaCard ? 10 : 14
    Layout.fillWidth: true
    contentItem: ColumnLayout {
        id: content
        spacing: root.compactCodexAccount ? 5 : root.compactQuotaCard ? 7 : 12
        RowLayout {
            Layout.fillWidth: true
            Label {
                id: accountTitle
                objectName: "account-title"
                text: root.compactCodexAccount ? (root.entry.accountLabel || root.entry.authFile) : Usage.providerName(root.entry.provider)
                color: root.compactCodexAccount && root.planStyle.color ? root.planStyle.color : palette.text
                Accessible.description: root.compactCodexAccount ? root.planStyle.label : ""
                font.bold: true
                font.pixelSize: root.compactCodexAccount ? 15 : 18
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                ToolTip.visible: titleHover.hovered && root.compactCodexAccount && root.planStyle.label !== ""
                ToolTip.text: root.planStyle.label
                HoverHandler { id: titleHover }
            }
            Label { text: root.entry.selected ? "Selected" : ""; visible: text !== ""; opacity: 0.65 }
            Label {
                text: root.entry.plan || ""
                visible: text !== ""
                opacity: 0.65
                Layout.maximumWidth: root.width / 3
                elide: Text.ElideRight
                textFormat: Text.PlainText
            }
            Button {
                text: "Check"
                visible: root.entry.provider === "codex" && root.entry.authFile
                enabled: !root.entry.checking && !desktop.warmupBusy
                onClicked: desktop.checkCodexAuthFile(root.entry.authFile)
            }
        }
        Label {
            text: root.entry.accountLabel || ""
            visible: !root.compactCodexAccount && text !== ""
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
        }
        Label { text: root.entry.status || ""; visible: !root.compactCodexAccount && text !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap; opacity: 0.7 }
        Label { text: root.entry.error || ""; visible: text !== ""; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Label { text: root.entry.freshness || ""; visible: text !== ""; Layout.fillWidth: true; opacity: 0.65; wrapMode: Text.Wrap }
        Repeater {
            model: Usage.orderedMetrics(root.entry, desktop.settings.metricOrder)
            ColumnLayout {
                required property var modelData
                readonly property bool scalar: !!modelData.kind
                visible: modelData.visible !== false
                Layout.fillWidth: true
                spacing: root.compactQuotaCard ? 2 : 6
                RowLayout {
                    Layout.fillWidth: true
                    Label { text: modelData.label; Layout.fillWidth: true; textFormat: Text.PlainText; wrapMode: Text.Wrap }
                    Label {
                        text: scalar ? (modelData.displayValue || Usage.metricText(modelData)) :
                            (root.entry.provider === "antigravity" ? Usage.quotaPercentText(modelData, desktop.settings.quotaDisplay) :
                                Usage.quotaValue(modelData.remaining, desktop.settings.quotaDisplay) + "%") +
                            " " + (desktop.settings.quotaDisplay === "used" ? "used" : "left")
                        font.bold: true
                    }
                }
                ProgressBar {
                    visible: !scalar || modelData.limit > 0
                    Layout.fillWidth: true
                    Layout.preferredHeight: scalar ? 6 : root.compactQuotaCard ? 8 : implicitHeight
                    from: 0; to: scalar ? Math.max(1, modelData.limit || 1) : 100
                    value: scalar ? modelData.value : Usage.quotaValue(modelData.remaining, desktop.settings.quotaDisplay)
                    palette.highlight: !scalar && desktop.settings.warningColors && modelData.remaining <= desktop.settings.notifyThreshold ? "#d97732" : root.accent
                }
                RowLayout {
                    visible: !scalar
                    Layout.fillWidth: true
                    Label {
                        text: Usage.resetText(modelData.resetsAt, clock.now, desktop.settings.resetDisplay, modelData.resetDescription)
                        opacity: 0.65
                        Layout.preferredWidth: implicitWidth
                    }
                    Label {
                        text: modelData.paceInfo ? modelData.paceInfo.text : (modelData.pace || "")
                        visible: desktop.settings.showPace && text !== ""
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignRight
                        wrapMode: Text.Wrap
                        opacity: 0.7
                    }
                }
                Label { text: modelData.period || ""; visible: scalar && text !== ""; opacity: 0.65 }
            }
        }
        Repeater {
            model: root.compactCodexAccount ? [] : (root.entry.details || [])
            ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                Label { text: modelData.title; visible: text !== ""; font.bold: true }
                Repeater {
                    model: modelData.rows
                    Label {
                        required property var modelData
                        Layout.fillWidth: true
                        text: modelData.label + ": " + modelData.value + (modelData.secondaryValue ? " · " + modelData.secondaryValue : "")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                    }
                }
                UsageChart { Layout.fillWidth: true; chart: modelData.chart; accent: root.accent }
            }
        }
    }
    Timer { id: clock; property double now: Date.now(); interval: 30000; running: root.visible; repeat: true; onTriggered: now = Date.now() }
}
