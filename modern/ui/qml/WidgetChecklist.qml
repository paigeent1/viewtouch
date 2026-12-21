import QtQuick
import QtQuick.Controls.Fusion
import QtQuick.Layouts

// One of the day's checklists (props.list: "opening" or "closing"): touch a
// task when it's done (again to undo); each says who did it and when.
Item {
    id: w
    property ZoneItem zone
    readonly property PosService pos: zone ? zone.pos : null
    readonly property string list: zone && zone.props && zone.props.list ? zone.props.list : "closing"
    readonly property var tasks: pos ? (pos.checklists[list] ?? []) : []
    readonly property int done: pos ? (pos.checklists[list + "Done"] ?? 0) : 0
    readonly property string face: zone.st.font ?? "DejaVu Sans"
    readonly property color ink: zone.st.textColor ?? "white"
    readonly property real unit: Math.max(14, Math.min(w.width / 26, w.height / 20))

    Rectangle {
        anchors.fill: parent
        radius: 12
        color: "#1d2128"
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: w.unit
        spacing: w.unit * 0.4
        RowLayout {
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                text: w.list === "opening" ? qsTr("Opening") : qsTr("Closing")
                color: w.ink
                font.family: w.face
                font.pixelSize: w.unit * 1.4
                font.bold: true
            }
            Text {
                text: qsTr("%1 of %2 done").arg(w.done).arg(w.tasks.length)
                color: w.done === w.tasks.length && w.tasks.length > 0 ? "#5fd08a" : "#8a94a6"
                font.family: w.face
                font.pixelSize: w.unit * 0.9
            }
        }
        Text {
            visible: w.tasks.length === 0
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            text: qsTr("No tasks yet: Manager → Settings, Opening / Closing checklist.")
            color: "#8a94a6"
            font.family: w.face
            font.pixelSize: w.unit * 0.9
        }
        Repeater {
            model: w.tasks
            delegate: Rectangle {
                id: row
                required property var modelData
                required property int index
                objectName: "task-" + w.list + "-" + index
                Layout.fillWidth: true
                Layout.preferredHeight: w.unit * 2.4
                radius: 8
                color: tap.pressed ? "#2b3340" : modelData.done ? "#1f3a2b" : "#262c36"
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: w.unit * 0.5
                    anchors.rightMargin: w.unit * 0.5
                    spacing: w.unit * 0.5
                    Rectangle {
                        Layout.preferredWidth: w.unit * 1.3
                        Layout.preferredHeight: w.unit * 1.3
                        radius: 6
                        color: row.modelData.done ? "#1f8a4c" : "transparent"
                        border.color: row.modelData.done ? "#1f8a4c" : "#8a94a6"
                        border.width: 2
                        Text {
                            anchors.centerIn: parent
                            visible: row.modelData.done
                            text: "✓"
                            color: "white"
                            font.pixelSize: w.unit
                            font.bold: true
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        // A task that records something shows what was typed (owner 2026-12-21).
                        text: row.modelData.task + (!row.modelData.done || (row.modelData.kind ?? "") === "" ? ""
                              : row.modelData.kind === "humidor" ? ":  " + row.modelData.humidity + "% / " + row.modelData.tds
                              : ":  " + row.modelData.value)
                        color: row.modelData.done ? "#b8c0cc" : w.ink
                        font.family: w.face
                        font.pixelSize: w.unit
                        font.strikeout: row.modelData.done && (row.modelData.kind ?? "") === ""
                        elide: Text.ElideRight
                    }
                    Text {
                        visible: row.modelData.done
                        text: row.modelData.by + "  ·  " + row.modelData.at
                        color: "#8a94a6"
                        font.family: w.face
                        font.pixelSize: w.unit * 0.75
                    }
                }
                TapHandler { id: tap; onTapped: {
                    if (TouchGuard.covered(point.scenePressPosition, parent)) return
                    if ((row.modelData.kind ?? "") !== "") editor.open(row.index, row.modelData)
                    else w.pos.tickChecklist(w.list, row.index)
                } }
            }
        }
        Item { Layout.fillHeight: true }
    }

    // Typing in a task's value: the weather (filled in from the internet, to confirm or change) or a humidor's
    // humidity and TDS. Clear it to make the task not done.
    Rectangle {
        id: editor
        objectName: "checklistEditor"
        anchors.fill: parent
        visible: false
        radius: 12
        color: "#f0181c22"
        property int index: -1
        property string kind: ""
        property string title: ""
        function open(i, t) {
            index = i
            kind = t.kind
            title = t.task
            first.text = t.kind === "humidor" ? (t.humidity ?? "") : (t.done ? t.value : (t.suggest ?? ""))
            second.text = t.kind === "humidor" ? (t.tds ?? "") : ""
            visible = true
            first.forceActiveFocus()
        }
        MouseArea { anchors.fill: parent }
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: w.unit
            spacing: w.unit * 0.5
            Text {
                Layout.fillWidth: true
                text: editor.title
                color: "white"
                font.pixelSize: w.unit * 1.1
                font.bold: true
                wrapMode: Text.WordWrap
            }
            TextField {
                id: first
                objectName: "checklistEditorFirst"
                Layout.fillWidth: true
                placeholderText: editor.kind === "humidor" ? qsTr("Humidity %") : qsTr("Weather")
                inputMethodHints: editor.kind === "humidor" ? Qt.ImhFormattedNumbersOnly : Qt.ImhNone
                font.pixelSize: w.unit
            }
            TextField {
                id: second
                objectName: "checklistEditorSecond"
                visible: editor.kind === "humidor"
                Layout.fillWidth: true
                placeholderText: qsTr("TDS (3 digits)")
                maximumLength: 3
                inputMethodHints: Qt.ImhDigitsOnly
                font.pixelSize: w.unit
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: w.unit * 0.4
                WidgetKey {
                    objectName: "checklistEditorSave"
                    Layout.fillWidth: true
                    Layout.preferredHeight: w.unit * 2.4
                    text: qsTr("Save")
                    fontScale: 0.3
                    onClicked: {
                        const v = editor.kind === "humidor"
                            ? (first.text.trim() === "" && second.text.trim() === "" ? "" : first.text.trim() + "|" + second.text.trim())
                            : first.text.trim()
                        w.pos.tickChecklistValue(w.list, editor.index, v)
                        editor.visible = false
                    }
                }
                WidgetKey {
                    objectName: "checklistEditorCancel"
                    Layout.fillWidth: true
                    Layout.preferredHeight: w.unit * 2.4
                    text: qsTr("Cancel")
                    fontScale: 0.3
                    onClicked: editor.visible = false
                }
            }
            Item { Layout.fillHeight: true }
        }
    }
}
