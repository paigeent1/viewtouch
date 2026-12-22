import QtQuick
import QtQuick.Layouts

// A report going to a full-page printer: one or two sides, this time only (owner 2026-12-22). The usual
// one is lit (End of Day: two). A receipt printer is never asked about.
Rectangle {
    id: sheet
    objectName: "printSides"
    property var controller: null
    readonly property var ask: controller ? controller.printAsk : ({})
    anchors.fill: parent
    z: 93
    visible: (ask.printer ?? "") !== ""
    color: "#aa0b0f17"

    MouseArea { anchors.fill: parent; hoverEnabled: true }

    component Choice: Rectangle {
        id: c
        property string label
        property bool usual: false
        signal touched()
        Layout.fillWidth: true
        Layout.preferredHeight: 96
        radius: 12
        color: usual ? "#1d4ed8" : "#334155"
        border.width: usual ? 3 : 0
        border.color: "#93c5fd"
        Text { anchors.centerIn: parent; text: c.label; color: "white"; font.pixelSize: 26; font.bold: true }
        MouseArea { anchors.fill: parent; onClicked: c.touched() }
    }

    Rectangle {
        width: Math.min(parent.width * 0.9, 640)
        height: col.implicitHeight + 48
        anchors.centerIn: parent
        radius: 16
        color: "#1e2430"
        border.color: "#3b82f6"
        border.width: 2
        ColumnLayout {
            id: col
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.margins: 24
            spacing: 18
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: qsTr("Print %1 on %2").arg(sheet.ask.title ?? "").arg(sheet.ask.printer ?? "")
                color: "#f8fafc"
                font.pixelSize: 26
                font.bold: true
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 18
                Choice { objectName: "sidesOne"; label: qsTr("One side"); usual: sheet.ask.sides === 1; onTouched: sheet.controller.answerPrintAsk(1) }
                Choice { objectName: "sidesTwo"; label: qsTr("Two sides"); usual: sheet.ask.sides === 2; onTouched: sheet.controller.answerPrintAsk(2) }
            }
            Choice {
                Layout.preferredHeight: 60
                label: qsTr("Cancel")
                onTouched: sheet.controller.answerPrintAsk(0)
            }
        }
    }
}
