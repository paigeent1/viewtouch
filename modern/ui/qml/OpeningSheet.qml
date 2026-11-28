import QtQuick
import QtQuick.Layouts

// Open the store (Store Settings > Cash > Bank the drawer before the first sale; owner 2026-11-28).
// Signed in at a terminal whose cash drawer isn't open: count the till (in the drawer) and the
// change fund (under the drawer), filled in from Store Settings, then Start the day. Nothing rings
// here until then. A manager can touch Not now (noted in Store Check): it comes back after they
// sign out. A tablet (no drawer) waits until a register's drawer is open.
Rectangle {
    id: sheet
    property PosService pos
    property var controller
    readonly property var info: pos && pos.drawer ? (pos.drawer.opening ?? ({})) : ({})
    readonly property string ask: info.ask ?? ""
    visible: ask !== ""
    color: "#ee0f1318"
    property string till: ""
    property string change: ""
    property int field: 0   // 0: till, 1: change fund
    onAskChanged: if (ask === "bank") { till = info.till ?? ""; change = info.change ?? ""; field = 0 }

    function key(k) {
        let t = field === 0 ? till : change
        if (k === "⌫") t = t.slice(0, -1)
        else if (k === "C") t = ""
        else if (k === "." && t.includes(".")) return
        else if (t.includes(".") && t.split(".")[1].length >= 2) return
        else if (t.length < 8) t += k
        if (field === 0) till = t
        else change = t
    }
    function money(t) { return (pos ? pos.currencySymbol : "$") + (t === "" ? "0" : t) }

    // Touches stop here, not on the page behind.
    MouseArea { anchors.fill: parent; hoverEnabled: true }

    component Amount: Rectangle {
        id: box
        property string label
        property string value
        property bool current
        signal picked()
        Layout.fillWidth: true
        Layout.preferredHeight: 64
        radius: 8
        color: current ? "#2f6fd6" : "#14171c"
        border.color: current ? "#9cc0ff" : "#3a4250"
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 14
            anchors.rightMargin: 14
            Text { Layout.fillWidth: true; text: box.label; color: "white"; font.pixelSize: 19; elide: Text.ElideRight }
            Text { text: sheet.money(box.value); color: "white"; font.pixelSize: 28; font.bold: true }
        }
        TapHandler { onTapped: box.picked() }
    }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(parent.width * 0.92, 480)
        height: Math.min(parent.height - 24, column.implicitHeight + 40)
        radius: 14
        color: "#232933"
        border.color: "#1f8a4c"
        border.width: 2

        ColumnLayout {
            id: column
            anchors.fill: parent
            anchors.margins: 20
            spacing: 10

            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: sheet.ask === "wait" ? qsTr("Waiting for the register") : qsTr("Open the store")
                color: "white"
                font.pixelSize: 26
                font.bold: true
            }
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: sheet.ask === "wait"
                      ? qsTr("The register's drawer isn't started yet. Start it at the register, then ring sales here.")
                      : qsTr("Count the bank for %1, then Start the day. Sales ring after the drawer is banked.").arg(sheet.info.name ?? "")
                color: "#b8c0cc"
                font.pixelSize: 16
            }

            Amount {
                objectName: "openingTill"
                visible: sheet.ask === "bank"
                label: qsTr("Till (in the drawer)")
                value: sheet.till
                current: sheet.field === 0
                onPicked: sheet.field = 0
            }
            Amount {
                objectName: "openingChange"
                visible: sheet.ask === "bank"
                label: qsTr("Change fund (under the drawer)")
                value: sheet.change
                current: sheet.field === 1
                onPicked: sheet.field = 1
            }

            GridLayout {
                visible: sheet.ask === "bank"
                Layout.fillWidth: true
                columns: 4
                rowSpacing: 6
                columnSpacing: 6
                Repeater {
                    model: ["7", "8", "9", "⌫", "4", "5", "6", "C", "1", "2", "3", ".", "0", "00"]
                    delegate: WidgetKey {
                        required property string modelData
                        objectName: "openingKey-" + modelData
                        Layout.fillWidth: true
                        Layout.preferredHeight: 54
                        Layout.columnSpan: modelData === "00" ? 2 : 1
                        text: modelData
                        fontScale: 0.4
                        onClicked: modelData === "00" ? (sheet.key("0"), sheet.key("0")) : sheet.key(modelData)
                    }
                }
            }

            WidgetKey {
                objectName: "openingStart"
                visible: sheet.ask === "bank"
                Layout.fillWidth: true
                Layout.preferredHeight: 64
                text: qsTr("Start the day")
                fontScale: 0.3
                baseColor: "#1f6b40"
                onClicked: sheet.pos.startDay(sheet.till, sheet.change)
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                WidgetKey {
                    objectName: "openingSkip"
                    visible: sheet.info.manager ?? false
                    Layout.fillWidth: true
                    Layout.preferredHeight: 56
                    text: qsTr("Not now")
                    fontScale: 0.28
                    onClicked: sheet.pos.skipOpening()
                }
                WidgetKey {
                    objectName: "openingSignOut"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 56
                    text: qsTr("Sign out")
                    fontScale: 0.28
                    onClicked: if (sheet.controller) sheet.controller.command("logout")
                }
            }
        }
    }
}
