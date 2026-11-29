import QtQuick
import QtQuick.Layouts

// Open the store (Store Settings > Cash > Bank the drawer before the first sale; owner 2026-11-28).
// Signed in at a terminal whose cash drawer isn't open: count the till (in the drawer) and the
// change fund (under the drawer) bill by bill (owner 2026-11-29: part of the audit, to see what
// change each store needs), then Start the day. Nothing rings here until then. A manager can touch
// Not now (noted in Store Check): it comes back after they sign out. A tablet (no drawer) waits
// until a register's drawer is open.
Item {
    id: sheet
    property PosService pos
    property var controller
    readonly property var info: pos && pos.drawer ? (pos.drawer.opening ?? ({})) : ({})
    readonly property string ask: info.ask ?? ""
    visible: ask !== ""

    function begin() {
        if (ask === "bank")
            counter.startOpening(info.name ?? "", info.denominations ?? [], info.tillCents ?? 0,
                                 info.changeCents ?? 0, info.manager ?? false)
        else
            counter.visible = false
    }
    onAskChanged: begin()
    Component.onCompleted: begin()

    DrawerCount {
        id: counter
        objectName: "openingCount"
        anchors.fill: parent
        pos: sheet.pos
        controller: sheet.controller
    }

    // A tablet: waiting for the register.
    Rectangle {
        anchors.fill: parent
        visible: sheet.ask === "wait"
        color: "#ee0f1318"
        MouseArea { anchors.fill: parent; hoverEnabled: true }   // touches stop here
        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.92, 480)
            height: column.implicitHeight + 40
            radius: 14
            color: "#232933"
            border.color: "#1f8a4c"
            border.width: 2
            ColumnLayout {
                id: column
                anchors.fill: parent
                anchors.margins: 20
                spacing: 12
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("Waiting for the register")
                    color: "white"
                    font.pixelSize: 26
                    font.bold: true
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: qsTr("The register's drawer isn't started yet. Start it at the register, then ring sales here.")
                    color: "#b8c0cc"
                    font.pixelSize: 16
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
}
