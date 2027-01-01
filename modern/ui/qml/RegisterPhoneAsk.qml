import QtQuick
import QtQuick.Layouts

// On the register: ask the customer for their phone number (owner 2027-01-01; Store Settings > Loyalty). Up with the
// first item, after any ID check, until the customer has typed it on the guest screen; while a new one types their
// email and name it says so, then goes away by itself. Items can still be scanned behind it.
Rectangle {
    id: ov
    anchors.fill: parent
    z: 91   // under the ID check (93) and "not on file" (92)
    color: "#990b0f17"
    property var controller: null
    readonly property var pos: controller ? controller.pos : null
    readonly property var loyalty: pos && pos.hasCheck ? (pos.customerPrompt.loyalty ?? ({})) : ({})
    readonly property string step: loyalty.step ?? ""
    readonly property bool asked: (loyalty.ask ?? false) && controller !== null && controller.selling
    // One question to the next takes a moment: not down and up again.
    property bool up: false
    onAskedChanged: if (asked) { lower.stop(); up = true } else lower.restart()
    Timer { id: lower; interval: 300; onTriggered: ov.up = ov.asked }
    visible: up
    MouseArea { anchors.fill: parent }   // nothing under it takes the touch

    component Key: Rectangle {
        id: key
        property string label
        signal tapped()
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.preferredHeight: 76
        radius: 12
        color: "#334155"
        Text { anchors.fill: parent; anchors.margins: 8; text: key.label; color: "white"; font.pixelSize: 21; font.bold: true
            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; wrapMode: Text.WordWrap }
        MouseArea { anchors.fill: parent; onClicked: key.tapped() }
    }

    Rectangle {
        objectName: "phoneAsk"
        width: Math.min(parent.width * 0.92, 640)
        height: col.implicitHeight + 52
        anchors.centerIn: parent
        radius: 16
        color: "#1e2430"
        border.color: ov.step === "" ? "#3b82f6" : "#22c55e"
        border.width: 4
        ColumnLayout {
            id: col
            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
            anchors.margins: 26
            spacing: 16
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: "white"; font.pixelSize: 30; font.bold: true
                text: ov.step === "" ? qsTr("Ask the customer for their phone number") : qsTr("The customer is typing…")
            }
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: "#cbd5e1"; font.pixelSize: 21
                text: ov.step === "" ? qsTr("They touch Earn rewards on their screen and type it.")
                    : ov.step === "privacy" ? qsTr("Reading the privacy notice") : ov.step === "phone" ? qsTr("Phone number")
                    : ov.step === "email" ? qsTr("New customer: email") : qsTr("New customer: first and last name")
            }
            Text {
                Layout.fillWidth: true
                visible: ov.loyalty.cigarettes ?? false
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                color: "#f5b940"; font.pixelSize: 19
                text: qsTr("Cigarettes don't earn points. Everything else they buy does.")
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: 6
                spacing: 16
                Key {
                    objectName: "phoneTypeHere"
                    visible: ov.step === ""
                    label: qsTr("Look Up / Type It Here…")
                    onTapped: ov.controller.jumpTo("customers")
                }
                Key {
                    objectName: "phoneDeclined"
                    color: "#b45309"
                    label: (ov.loyalty.member ?? "") === "" ? qsTr("Customer Declined") : qsTr("Go On with the Sale")
                    onTapped: ov.pos.declinePhone()
                }
            }
        }
    }
}
