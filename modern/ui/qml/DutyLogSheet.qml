import QtQuick
import QtQuick.Controls.Fusion
import QtQuick.Layouts

// Cashier Duty's LOG DELIVERY and SEPARATE DEPOSITS (owner 2026-12-22: "they should be logged when done"), for
// the End of Day cover sheet; End of Day's Separate Deposit… opens it too. controller.dutySheet says which
// ("delivery" | "deposit"; "" closed). A delivery paid in cash is also a pay out of this drawer. Today's list
// is under the form. Saved: the form empties for the next one.
Rectangle {
    id: sheet
    objectName: "dutyLogSheet"
    property PosService pos
    property var controller
    readonly property string which: controller ? controller.dutySheet : ""
    readonly property bool delivery: which === "delivery"
    readonly property var day: pos && which !== "" ? pos.day : ({})
    readonly property var list: (delivery ? day.deliveries : day.separateDeposits) ?? []
    readonly property real u: Math.max(14, Math.min(width, height) / 30)
    property string paid: ""        // a delivery: "" | "cash" | "check"
    property string type: "house"   // a deposit: "house" | "promo"
    visible: which !== "" && pos !== null && pos.loggedIn
    color: Qt.rgba(0.04, 0.05, 0.07, 0.96)

    function empty() {
        who.text = ""; number.text = ""; amount.text = ""
        paid = ""
        type = "house"
        Qt.callLater(() => { if (sheet.visible) who.forceActiveFocus() })
    }
    function close() { if (controller) controller.openDutySheet("") }
    function save() {
        before = count
        if (delivery) pos.logDelivery(who.text, number.text, amount.text, paid)
        else pos.addSeparateDeposit(type, who.text, number.text, amount.text)
    }
    onWhichChanged: { before = -1; if (which !== "") empty() }
    onVisibleChanged: if (!visible && which !== "") close()   // logged out
    // One more on the list than when Save was touched: it was saved (a tablet hears it a moment later, or after
    // a manager's PIN), and the form empties. Someone else's, while this one is being typed, leaves it alone.
    property int before: -1
    readonly property int count: list.length
    onCountChanged: if (before >= 0 && count > before) { before = -1; empty() }

    // Touches stay on the sheet.
    MouseArea { anchors.fill: parent; hoverEnabled: true }

    component Field: TextField {
        Layout.fillWidth: true
        implicitHeight: sheet.u * 2.6
        font.pixelSize: sheet.u * 1.15
        Keys.onEscapePressed: sheet.close()
        onTextEdited: sheet.before = -1   // typing again: the last Save was refused
    }
    component Choice: Rectangle {
        id: c
        property string label
        property bool on: false
        property color fill: "#1d4ed8"
        signal touched()
        Layout.fillWidth: true
        implicitHeight: sheet.u * 2.8
        radius: 10
        color: on ? fill : "#334155"
        border.width: on ? 3 : 0
        border.color: "#e2e8f0"
        Text {
            anchors.fill: parent
            anchors.margins: 6
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: c.label
            color: "white"
            font.pixelSize: sheet.u
            font.bold: true
            fontSizeMode: Text.Fit
            minimumPixelSize: 9
            wrapMode: Text.WordWrap
        }
        MouseArea { anchors.fill: parent; onClicked: c.touched() }
    }

    Flickable {
        anchors.fill: parent
        anchors.margins: sheet.u * 0.8
        contentHeight: column.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds

        ColumnLayout {
            id: column
            width: Math.min(parent.width, sheet.u * 44)
            anchors.horizontalCenter: parent.horizontalCenter
            spacing: sheet.u * 0.55

            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    text: sheet.delivery ? qsTr("Log a delivery") : qsTr("Separate deposits")
                    color: "#fbbf24"
                    font.pixelSize: sheet.u * 1.5
                    font.bold: true
                }
                Choice { objectName: "dutyLogClose"; Layout.fillWidth: false; implicitWidth: sheet.u * 7; label: qsTr("Close"); onTouched: sheet.close() }
            }

            RowLayout {
                visible: !sheet.delivery
                Layout.fillWidth: true
                spacing: sheet.u * 0.5
                Choice { objectName: "depositHouse"; label: qsTr("House Payment"); on: sheet.type === "house"; onTouched: sheet.type = "house" }
                Choice { objectName: "depositPromo"; label: qsTr("Cig Promo"); on: sheet.type === "promo"; onTouched: sheet.type = "promo" }
            }

            Field {
                id: who
                objectName: "dutyLogWho"
                placeholderText: sheet.delivery ? qsTr("Vendor") : qsTr("From (name)")
                KeyNavigation.tab: number
                onAccepted: number.forceActiveFocus()
            }
            // The vendors on file with what's typed in their names: touch one.
            Flow {
                visible: sheet.delivery && names.length > 0
                Layout.fillWidth: true
                spacing: sheet.u * 0.35
                readonly property var names: {
                    const t = who.text.trim().toLowerCase(), all = sheet.day.vendorNames ?? []
                    if (all.some(n => n.toLowerCase() === t)) return []
                    return all.filter(n => t === "" || n.toLowerCase().includes(t)).slice(0, 8)
                }
                Repeater {
                    model: parent.names
                    delegate: Rectangle {
                        required property string modelData
                        objectName: "dutyLogVendor-" + modelData
                        width: vendorName.implicitWidth + sheet.u * 1.4
                        height: sheet.u * 2.2
                        radius: height / 2
                        color: "#0f766e"
                        Text { id: vendorName; anchors.centerIn: parent; text: parent.modelData; color: "white"; font.pixelSize: sheet.u * 0.9 }
                        MouseArea { anchors.fill: parent; onClicked: { who.text = parent.modelData; number.forceActiveFocus() } }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: sheet.u * 0.5
                Field {
                    id: number
                    objectName: "dutyLogNumber"
                    placeholderText: sheet.delivery ? qsTr("Invoice #") : qsTr("Check #")
                    KeyNavigation.tab: amount
                    onAccepted: amount.forceActiveFocus()
                }
                Field {
                    id: amount
                    objectName: "dutyLogAmount"
                    placeholderText: sheet.delivery && sheet.paid !== "cash" ? qsTr("Total, if it's on the slip") : qsTr("Amount, such as 120.00")
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    KeyNavigation.tab: who
                    onAccepted: sheet.save()
                }
            }
            RowLayout {
                visible: sheet.delivery
                Layout.fillWidth: true
                spacing: sheet.u * 0.5
                Choice { objectName: "deliveryNotPaid"; label: qsTr("Not paid now"); on: sheet.paid === ""; onTouched: sheet.paid = "" }
                Choice { objectName: "deliveryCash"; label: qsTr("Paid cash from drawer"); on: sheet.paid === "cash"; fill: "#15803d"; onTouched: sheet.paid = "cash" }
                Choice { objectName: "deliveryCheck"; label: qsTr("Paid by check"); on: sheet.paid === "check"; onTouched: sheet.paid = "check" }
            }
            Choice {
                objectName: "dutyLogSave"
                label: !sheet.delivery ? qsTr("Save Deposit") : sheet.paid === "cash" ? qsTr("Pay out and save") : qsTr("Save delivery")
                on: true
                fill: "#15803d"
                onTouched: sheet.save()
            }
            Text {
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
                color: "#cbd5e1"
                font.pixelSize: sheet.u * 0.8
                text: !sheet.delivery ? qsTr("Kept apart from the day's cash; on tonight's cover sheet with their own total.")
                    : sheet.paid === "cash" && sheet.day.payoutNeedsManager === false ? qsTr("The money comes out of this drawer now, so don't do a Pay Out too.")
                    : sheet.paid === "cash" ? qsTr("The money comes out of this drawer now (needs a manager), so don't do a Pay Out too.")
                    : qsTr("For tonight's cover sheet. It doesn't change what's on hand.")
            }

            Text {
                Layout.topMargin: sheet.u * 0.4
                text: qsTr("Today (%1)").arg(sheet.count)
                color: "white"
                font.pixelSize: sheet.u * 1.1
                font.bold: true
            }
            Repeater {
                model: sheet.list
                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: sheet.u * 0.5
                    Text {
                        Layout.fillWidth: true
                        text: (sheet.delivery ? (modelData.vendor ?? "") + (modelData.invoice ? "  #" + modelData.invoice : "")
                                              : (modelData.typeText ?? "") + " · " + (modelData.from ?? "") + (modelData.checkNumber ? "  #" + modelData.checkNumber : ""))
                              + "   " + modelData.amount + (sheet.delivery ? "   " + (modelData.paidText ?? "") : "") + "   (" + modelData.by + " " + modelData.at + ")"
                        color: "#e2e8f0"
                        font.pixelSize: sheet.u
                        wrapMode: Text.WordWrap
                    }
                    Choice {
                        objectName: "dutyLogRemove-" + modelData.id
                        Layout.fillWidth: false
                        implicitWidth: sheet.u * 6
                        implicitHeight: sheet.u * 2.3
                        label: qsTr("Remove")
                        onTouched: sheet.delivery ? sheet.pos.removeDelivery(modelData.id) : sheet.pos.removeSeparateDeposit(modelData.id)
                    }
                }
            }
        }
    }
}
