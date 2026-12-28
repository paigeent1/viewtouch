import QtQuick
import QtQuick.Controls.Fusion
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
                                 info.changeCents ?? 0, info.manager ?? false, info.last ?? null)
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

    // Each humidor's morning reading (Store Settings > EOD Cover Page > Humidors; owner 2026-12-21): required
    // before the first sale, on every screen. It ticks the Opening tasks and prints on the End of Day cover sheet.
    Rectangle {
        id: humidorSheet
        objectName: "openingHumidors"
        anchors.fill: parent
        visible: sheet.ask === "humidor"
        color: "#ee0f1318"
        MouseArea { anchors.fill: parent; hoverEnabled: true }   // touches stop here
        property var readings: ({})
        // As text, so the rows are made again only when the humidors asked for change: any other drawer news
        // (a sale on another screen) would empty what's typed.
        readonly property string asked: sheet.ask === "humidor" ? (sheet.info.humidors ?? []).join("\n") : ""
        onVisibleChanged: if (visible) readings = ({})
        Rectangle {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.94, 620)
            height: humidorColumn.implicitHeight + 40
            radius: 14
            color: "#232933"
            border.color: "#1f8a4c"
            border.width: 2
            ColumnLayout {
                id: humidorColumn
                anchors.fill: parent
                anchors.margins: 20
                spacing: 12
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    text: qsTr("Humidor readings")
                    color: "white"
                    font.pixelSize: 26
                    font.bold: true
                }
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: qsTr("Before the first sale: each humidor's humidity and TDS.")
                    color: "#b8c0cc"
                    font.pixelSize: 16
                }
                Repeater {
                    model: humidorSheet.asked === "" ? [] : humidorSheet.asked.split("\n")
                    delegate: RowLayout {
                        id: hrow
                        required property string modelData
                        required property int index
                        Layout.fillWidth: true
                        spacing: 10
                        Text {
                            Layout.fillWidth: true
                            text: hrow.modelData
                            color: "white"
                            font.pixelSize: 20
                            font.bold: true
                            elide: Text.ElideRight
                        }
                        TextField {
                            objectName: "humidity-" + hrow.index
                            Layout.preferredWidth: 130
                            placeholderText: qsTr("Humidity %")
                            inputMethodHints: Qt.ImhFormattedNumbersOnly
                            font.pixelSize: 20
                            onTextChanged: { const r = humidorSheet.readings; r[hrow.modelData] = Object.assign({}, r[hrow.modelData] ?? {}, {humidity: text}); humidorSheet.readings = r }
                        }
                        TextField {
                            objectName: "tds-" + hrow.index
                            Layout.preferredWidth: 130
                            placeholderText: qsTr("TDS (3 digits)")
                            maximumLength: 3
                            inputMethodHints: Qt.ImhDigitsOnly
                            font.pixelSize: 20
                            onTextChanged: { const r = humidorSheet.readings; r[hrow.modelData] = Object.assign({}, r[hrow.modelData] ?? {}, {tds: text}); humidorSheet.readings = r }
                        }
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    WidgetKey {
                        objectName: "openingHumidorsSave"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 56
                        text: qsTr("Save")
                        fontScale: 0.28
                        onClicked: {
                            const list = []
                            for (const h of (sheet.info.humidors ?? [])) {
                                const r = humidorSheet.readings[h] ?? {}
                                list.push({humidor: h, humidity: r.humidity ?? "", tds: r.tds ?? ""})
                            }
                            sheet.pos.saveHumidorReadings(list)
                        }
                    }
                    WidgetKey {
                        objectName: "openingHumidorsSignOut"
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
