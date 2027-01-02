import QtQuick
import QtQuick.Layouts

// The time clock where nobody can miss it (owner 2027-01-02; Store Settings > Staff hours): whoever signs in and isn't
// clocked in gets one big Clock In before anything else; after End of Day, whoever is still on the clock is asked to
// clock out, or is Still Working, and a reminder stays on the sign-in screen.
Item {
    id: ov
    anchors.fill: parent
    z: 94
    property var controller: null
    property bool editing: false
    readonly property var pos: controller ? controller.pos : null
    readonly property var ask: pos && !editing ? (pos.clockAsk ?? ({})) : ({})
    // Not over the manager pages: whoever turns this on can still reach Employees to say who isn't asked. (Nothing
    // sells meanwhile: the server refuses.)
    readonly property var who: controller && controller.pageKind === "manager" ? null : (ask.in ?? null)
    readonly property var onClock: ask.left ?? []
    readonly property bool closing: who === null && onClock.length > 0 && (ask.closing ?? false)

    component Key: Rectangle {
        id: key
        property string label
        signal tapped()
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.preferredHeight: 84
        radius: 12
        color: "#334155"
        Text { anchors.fill: parent; anchors.margins: 8; text: key.label; color: "white"; font.pixelSize: 24; font.bold: true
            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; wrapMode: Text.WordWrap }
        MouseArea { anchors.fill: parent; onClicked: key.tapped() }
    }

    Rectangle {
        anchors.fill: parent
        visible: ov.who !== null || ov.closing
        color: "#cc0b0f17"
        MouseArea { anchors.fill: parent }   // nothing under it takes the touch
        Rectangle {
            objectName: "clockAsk"
            width: Math.min(parent.width * 0.92, 680)
            height: col.implicitHeight + 56
            anchors.centerIn: parent
            radius: 16
            color: "#1e2430"
            border.color: "#f5b940"
            border.width: 4
            ColumnLayout {
                id: col
                anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                anchors.margins: 28
                spacing: 16
                Text {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    color: "white"; font.pixelSize: 34; font.bold: true
                    text: ov.who !== null ? qsTr("%1, you're not clocked in").arg(ov.who.name) : qsTr("The day is closed. Still on the clock:")
                }
                // Opening: one touch (one for each job, for someone with several).
                Repeater {
                    model: ov.who !== null ? ov.who.jobs : []
                    delegate: Key {
                        required property var modelData
                        objectName: "clockAskIn-" + modelData.role
                        Layout.preferredHeight: 110
                        color: "#1f7a45"
                        label: ov.who !== null && ov.who.jobs.length > 1 ? qsTr("Clock In: %1").arg(modelData.name) : qsTr("Clock In")
                        onTapped: ov.pos.clockInHere(modelData.role)
                    }
                }
                RowLayout {
                    visible: ov.who !== null
                    Layout.fillWidth: true
                    spacing: 16
                    Key { objectName: "clockAskSignOut"; Layout.preferredHeight: 60; label: qsTr("Sign Out"); onTapped: ov.controller.command("logout") }
                }
                // Closing.
                Repeater {
                    model: ov.closing ? ov.onClock : []
                    delegate: RowLayout {
                        id: one
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 16
                        Text {
                            Layout.fillWidth: true
                            Layout.preferredWidth: 1
                            wrapMode: Text.WordWrap
                            color: "white"; font.pixelSize: 24
                            text: one.modelData.name + "\n" + qsTr("since %1").arg(one.modelData.since)
                        }
                        Key {
                            objectName: "clockAskOut-" + one.modelData.id
                            visible: one.modelData.can
                            color: "#1f7a45"
                            label: qsTr("Clock Out")
                            onTapped: ov.pos.clockOutAfterClose(one.modelData.id)
                        }
                    }
                }
                Key {
                    objectName: "clockAskStill"
                    visible: ov.closing
                    label: qsTr("Still Working")
                    onTapped: ov.pos.stillWorking()
                }
                Text {
                    visible: ov.closing
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    color: "#cbd5e1"; font.pixelSize: 18
                    text: qsTr("Something to reconcile? Touch Still Working, and clock out on the Time Clock when you're done.")
                }
            }
        }
    }

    // Still working: on the sign-in screen until they're out. Touch it for the Time Clock.
    Rectangle {
        objectName: "clockReminder"
        visible: ov.onClock.length > 0 && !ov.closing && ov.controller !== null && ov.controller.pageKind === "login"
        anchors.top: parent.top
        anchors.topMargin: 8
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(reminder.implicitWidth + 40, parent.width - 24)
        height: Math.max(reminder.implicitHeight + 20, 48)
        radius: 12
        color: "#f0b45309"
        Text {
            id: reminder
            anchors.centerIn: parent
            width: Math.min(implicitWidth, ov.width - 64)
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            color: "white"; font.pixelSize: 19; font.bold: true
            text: qsTr("Still on the clock: %1. Touch here to clock out.").arg(ov.onClock.map(p => p.name + " (" + qsTr("since %1").arg(p.since) + ")").join(", "))
        }
        MouseArea { anchors.fill: parent; onClicked: ov.controller.jumpTo("time-clock") }
    }
}
