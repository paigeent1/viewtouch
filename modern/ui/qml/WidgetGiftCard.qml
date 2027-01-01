import QtQuick
import QtQuick.Controls.Fusion
import QtQuick.Layouts

// Gift cards: type or swipe the number to see the balance and history,
// sell or reload one on the check (live once the check is paid), or pay
// the check from it. A card never sold yet: "Card Not Active: activate
// card?", then who buys it (kept as a customer) and who it's for.
Item {
    id: w
    property ZoneItem zone
    readonly property PosService pos: zone ? zone.pos : null
    readonly property var card: pos ? pos.giftCard : ({})
    readonly property bool found: card.found ?? false
    property bool askingCustomer: false
    readonly property bool closed: card.closed ?? false
    property bool transferring: false
    // A customer on the open check: Purchased By for a card sold on it.
    readonly property bool checkHasCustomer: pos !== null && pos.hasCheck
        && ((pos.check.customerId ?? "") !== "" || ((pos.check.customer ?? {}).name ?? "") !== "")
    readonly property bool active: card.active ?? false      // sold at some time
    property bool activating: false                          // the form is up
    property string activateNumber: ""                       // its card; "": a number is made up
    property int soldBefore: 0

    // Reload the card shown (its names stay); a card never sold needs its names first.
    function sell() {
        if (w.found && w.active) {
            w.pos.sellGiftCard(w.card.number, w.amountCents)
            w.clearAmount()
        } else {
            w.startActivating(w.found ? w.card.number : number.text)
        }
    }
    function clearAmount() { w.amountCents = 0; other.text = "" }
    function startActivating(cardNumber) {
        buyerFirst.text = ""; buyerLast.text = ""; buyerPhone.text = ""; forFirst.text = ""; forLast.text = ""
        w.activateNumber = cardNumber
        w.soldBefore = w.card.sold ?? 0
        w.activating = true
        if (w.checkHasCustomer) forFirst.forceActiveFocus()
        else buyerFirst.forceActiveFocus()
    }
    function stopActivating() {
        w.activating = false
        number.text = ""
        w.pos.lookupGiftCard("")   // not asked again
        number.forceActiveFocus()
    }
    function activate(buyerId) {
        w.pos.activateGiftCard({ number: w.activateNumber, amountCents: w.amountCents, buyerId: buyerId,
            buyerFirst: buyerFirst.text, buyerLast: buyerLast.text, buyerPhone: buyerPhone.text,
            forFirst: forFirst.text, forLast: forLast.text })
    }
    onCardChanged: if (w.activating && (w.card.sold ?? 0) > w.soldBefore) {   // it's on the check
        w.activating = false
        w.clearAmount()
    }
    property int amountCents: 0

    function lookUp() {
        if (number.text.length > 0)
            pos.lookupGiftCard(number.text, true)   // never sold: asks to activate it
    }

    // Upright (a phone): the card's controls, then its history below.
    readonly property bool narrow: zone ? zone.narrow : false
    readonly property real zoom: zone ? zone.formZoom(narrow ? 380 : 1100) : 1
    Item {
        width: w.width / w.zoom
        height: w.height / w.zoom
        scale: w.zoom
        transformOrigin: Item.TopLeft

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 12
            spacing: 12

        GridLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            columns: w.narrow ? 1 : 3   // the controls | a separator | the history
            rowSpacing: 18
            columnSpacing: 18

            ColumnLayout {
                Layout.preferredWidth: w.width / w.zoom * (w.narrow ? 1 : 0.5)   // (not of the layout it is in: that rearranged it again)
                Layout.fillWidth: w.narrow
                Layout.fillHeight: !w.narrow
                spacing: 10

                Label { text: qsTr("Search Card #, Purchased By, or Purchased For…"); opacity: 0.8 }
                RowLayout {
                    Layout.fillWidth: true
                    TextField {
                        implicitHeight: 48
                        id: number
                        Layout.fillWidth: true
                        font.pixelSize: 22
                        placeholderText: qsTr("Type or swipe…")
                        onTextEdited: w.pos.lookupGiftCard(text.trim())
                        focus: true
                        // A card reader types the number and Enter.
                        onAccepted: w.lookUp()
                    }
                    Button { text: qsTr("Look Up")
                        font.pixelSize: 17; implicitHeight: 48; onClicked: w.lookUp() }
                }

                Label { text: qsTr("Amount"); opacity: 0.8; Layout.topMargin: 8 }
                GridLayout {
                    Layout.fillWidth: true
                    columns: 4
                    Repeater {
                        model: [2500, 5000, 7500, 10000]
                        delegate: Button {
                            required property int modelData
                            Layout.fillWidth: true
                            implicitHeight: 56
                            font.pixelSize: 20
                            text: "$" + modelData / 100
                            checkable: true
                            checked: w.amountCents === modelData && other.text === ""
                            onClicked: { other.text = ""; w.amountCents = modelData }
                        }
                    }
                }
                RowLayout {
                    Label { text: qsTr("Other $") }
                    TextField {
                        implicitHeight: 48
                        id: other
                        Layout.fillWidth: true
                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                        onTextEdited: {
                            const v = Number(text.replace(/[^0-9.]/g, ""))
                            w.amountCents = isNaN(v) ? 0 : Math.round(v * 100)
                        }
                    }
                }

                Item { Layout.fillHeight: true }

                Button {
                    Layout.fillWidth: true
                    implicitHeight: 64
                    font.pixelSize: 18
                    enabled: w.amountCents > 0 && !w.closed
                    text: w.amountCents <= 0 ? qsTr("Choose an amount to sell or reload")
                          : (w.active ? qsTr("Reload %1 on the Check") : qsTr("Sell %1 Card on the Check"))
                            .arg("$" + (w.amountCents / 100).toFixed(2))
                    onClicked: w.sell()
                }
                Label {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1   // wrapped text: its width from the layout, not its own (no recursive rearrange)
                    wrapMode: Text.WordWrap
                    opacity: 0.6
                    text: qsTr("No number? A new one is made and printed on the receipt. A card works once its check is paid.")
                }
                ColumnLayout {
                    visible: w.transferring
                    Layout.fillWidth: true
                    spacing: 6
                    Label {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1   // wrapped text: its width from the layout, not its own (no recursive rearrange)
                        wrapMode: Text.WordWrap
                        text: qsTr("Move all %1 from card %2 to:").arg(w.card.balance ?? "").arg(w.card.display ?? "")
                    }
                    TextField {
                        id: newCard
                        Layout.fillWidth: true
                        implicitHeight: 48
                        font.pixelSize: 20
                        placeholderText: qsTr("New card: swipe or type its number")
                        inputMethodHints: Qt.ImhDigitsOnly
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Button {
                            Layout.fillWidth: true; implicitHeight: 56; font.pixelSize: 17; highlighted: true
                            enabled: newCard.text.replace(/[^0-9]/g, "").length >= 4
                            text: qsTr("Move Balance (Manager)")
                            onClicked: {
                                const to = newCard.text
                                w.pos.transferGiftCard(w.card.number, to)
                                w.transferring = false
                                number.text = to
                            }
                        }
                        Button {
                            Layout.fillWidth: true; implicitHeight: 56; font.pixelSize: 17
                            text: qsTr("Cancel")
                            onClicked: w.transferring = false
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1   // wrapped text: its width from the layout, not its own (no recursive rearrange)
                        wrapMode: Text.WordWrap
                        opacity: 0.6
                        text: qsTr("The old card is closed for good and both cards' history shows the move.")
                    }
                }
            }

            ToolSeparator { Layout.fillHeight: true; visible: !w.narrow }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 6
                Label {
                    text: !w.card.number ? qsTr("Look up a card to see its balance.")
                         : !w.active ? qsTr("Card %1 isn't active yet").arg(w.card.display)
                         : w.closed ? qsTr("Card %1: closed, moved to %2").arg(w.card.display).arg(w.card.replacedBy ?? "")
                         : qsTr("Card %1").arg(w.card.display)
                    font.pixelSize: 20
                    font.bold: true
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1   // wrapped text: its width from the layout, not its own (no recursive rearrange)
                }
                Label {
                    visible: w.found
                    text: w.card.balance ?? ""
                    font.pixelSize: 44
                    font.bold: true
                    color: "#7ee2a8"
                }
                Label { visible: w.found; text: qsTr("Since %1  |  PIN: %2  |  For: %3  |  By: %4").arg(w.card.issued ?? "").arg(w.card.pin ?? "----").arg(w.card.issuedTo || "—").arg(w.card.purchasedBy || "—"); opacity: 0.6 }
                Label { visible: w.found && (w.card.location ?? "") !== ""; text: qsTr("Issued at: %1").arg(w.card.location ?? ""); opacity: 0.6 }
                // The card's other actions, next to its balance.
                RowLayout {
                    visible: w.found && !w.closed
                    Layout.fillWidth: true
                    Layout.topMargin: 4
                    spacing: 8
                    // Managers: a lost card replaced, or two cards combined. The old card closes for good.
                    Button {
                        objectName: "giftTransfer"
                        implicitHeight: 52
                        font.pixelSize: 16
                        enabled: (w.card.balanceCents ?? 0) > 0 && !w.transferring
                        text: qsTr("Transfer / Replace Card…")
                        onClicked: { newCard.text = ""; w.transferring = true }
                    }
                    // State law (California: under $10): a small balance in cash, when the guest asks.
                    Button {
                        objectName: "giftCashOut"
                        visible: w.card.cashOut ?? false
                        implicitHeight: 52
                        font.pixelSize: 16
                        text: qsTr("Cash Out %1 (under %2)").arg(w.card.balance ?? "").arg(w.card.cashOutBelow ?? "")
                        onClicked: w.pos.cashOutGiftCard()
                    }
                }
                Label { visible: (w.card.matches ?? []).length > 1 || (!w.found && (w.card.matches ?? []).length > 0); text: qsTr("Matching Gift Cards (%1) — Tap a card:").arg((w.card.matches ?? []).length); font.bold: true; color: "#90cdf4" }
                ListView { visible: (w.card.matches ?? []).length > 1 || (!w.found && (w.card.matches ?? []).length > 0); Layout.fillWidth: true; Layout.fillHeight: true; clip: true; spacing: 6; model: w.card.matches ?? []
                    delegate: WidgetKey { required property var modelData; width: ListView.view.width - 12; height: 58; fontScale: 0.32; baseColor: "#2b3340"; text: modelData.number + "   |   PIN: " + (modelData.pin || "----") + "   |   " + modelData.balance + "\n    For: " + (modelData.issuedTo || "—") + "   |   By: " + (modelData.purchasedBy || "—"); onClicked: { number.text = modelData.number; w.pos.lookupGiftCard(modelData.number) } }
                }
                ListView { visible: w.found && (w.card.matches ?? []).length <= 1
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: w.card.history ?? []
                    ScrollBar.vertical: TouchScrollBar { id: historyBar }
                    delegate: RowLayout {
                        required property var modelData
                        width: ListView.view.width - historyBar.room
                        height: 34
                        Label { text: modelData.at; opacity: 0.6; Layout.preferredWidth: 150 }
                        Label { text: modelData.what; Layout.fillWidth: true; elide: Text.ElideRight }
                        Label { text: modelData.amount; font.bold: true }
                    }
                }
            }
        }

        // Pay along the bottom, centered and half as wide, so the page's own buttons in the corners
        // (‹ Back / ‹ Manager on the left, Pay › on the right) never cover it.
        RowLayout {
            Layout.alignment: Qt.AlignHCenter
            // Half of the screen's width (taken from the widget, not the layout, so the layout doesn't loop).
            Layout.preferredWidth: w.width / w.zoom * 0.5
            Layout.maximumWidth: w.width / w.zoom * 0.5
            spacing: 12
            visible: w.found && !w.closed
            Button {
                objectName: "giftPay"
                visible: !w.askingCustomer
                Layout.fillWidth: true
                implicitHeight: 64
                font.pixelSize: 19
                highlighted: true
                enabled: (w.card.balanceCents ?? 0) > 0 && w.pos !== null && w.pos.hasCheck
                text: qsTr("Pay the Check from This Card")
                onClicked: { if (w.checkHasCustomer) w.pos.payWithGiftCard(w.card.number, 0); else w.askingCustomer = true }
            }
            Button { visible: w.askingCustomer; Layout.fillWidth: true; implicitHeight: 64; font.pixelSize: 17; highlighted: true; text: qsTr("Add Customer…"); onClicked: { w.askingCustomer = false; if (w.zone && w.zone.controller) w.zone.controller.jumpTo("customers") } }
            Button { visible: w.askingCustomer; Layout.fillWidth: true; implicitHeight: 64; font.pixelSize: 17; text: qsTr("Bypass & Pay Now"); onClicked: { w.askingCustomer = false; w.pos.payWithGiftCard(w.card.number, 0) } }
        }
        }
    }

    // Over the whole widget: nothing else to touch until it's answered.
    Rectangle {
        objectName: "giftActivate"
        anchors.fill: parent
        z: 20
        visible: w.activating || (w.card.ask ?? false)
        color: w.activating ? "#1e2430" : "#d80b0f17"
        MouseArea { anchors.fill: parent; hoverEnabled: true }

        Item {
            width: parent.width / w.zoom
            height: parent.height / w.zoom
            scale: w.zoom
            transformOrigin: Item.TopLeft

            // 1. The card was swiped or entered, and it was never sold.
            Rectangle {
                objectName: "giftNotActive"
                visible: !w.activating
                anchors.centerIn: parent
                width: Math.min(parent.width * 0.92, 620)
                height: askColumn.implicitHeight + 56
                radius: 16
                color: "#1e2430"
                border.color: "#f59e0b"
                border.width: 4
                ColumnLayout {
                    id: askColumn
                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top
                    anchors.margins: 28
                    spacing: 18
                    Label { Layout.fillWidth: true; Layout.preferredWidth: 1; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                        font.pixelSize: 36; font.bold: true; color: "#fbbf24"
                        text: (w.card.valid ?? true) ? qsTr("Card Not Active") : qsTr("Not a Valid Card Number") }
                    Label { Layout.fillWidth: true; Layout.preferredWidth: 1; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                        font.pixelSize: 24
                        text: (w.card.valid ?? true) ? qsTr("Activate card %1?").arg(w.card.display ?? "")
                                                     : qsTr("%1: check the digits, or swipe it again.").arg(w.card.number ?? "") }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 16
                        Button { objectName: "giftActivateYes"; visible: w.card.valid ?? true
                            Layout.fillWidth: true; implicitHeight: 72; font.pixelSize: 22; highlighted: true
                            text: qsTr("Activate Card"); onClicked: w.startActivating(w.card.number) }
                        Button { Layout.fillWidth: true; implicitHeight: 72; font.pixelSize: 22
                            text: (w.card.valid ?? true) ? qsTr("Cancel") : qsTr("OK"); onClicked: w.stopActivating() }
                    }
                }
            }

            // 2. Who buys it, who it's for, how much: the names on top, clear of the keyboard.
            Flickable {
                visible: w.activating
                anchors.fill: parent
                anchors.margins: 14
                contentHeight: form.implicitHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ColumnLayout {
                    id: form
                    width: parent.width
                    spacing: 8
                    Label { text: w.activateNumber === "" ? qsTr("Activate a New Card") : qsTr("Activate Card %1").arg("••" + w.activateNumber.slice(-4))
                        font.pixelSize: 24; font.bold: true }
                    Label { Layout.fillWidth: true; elide: Text.ElideRight; font.pixelSize: 17
                        text: w.checkHasCustomer ? qsTr("Purchased By: %1").arg((w.pos.check.customer ?? {}).name || qsTr("the customer on the check"))
                                                 : qsTr("Purchased By (added as a customer)") }
                    GridLayout {
                        visible: !w.checkHasCustomer
                        Layout.fillWidth: true
                        columns: w.narrow ? 1 : 3
                        TextField { id: buyerFirst; objectName: "giftBuyerFirst"; Layout.fillWidth: true; implicitHeight: 48; font.pixelSize: 18
                            placeholderText: qsTr("First name"); onAccepted: buyerLast.forceActiveFocus() }
                        TextField { id: buyerLast; objectName: "giftBuyerLast"; Layout.fillWidth: true; implicitHeight: 48; font.pixelSize: 18
                            placeholderText: qsTr("Last name"); onAccepted: buyerPhone.forceActiveFocus() }
                        TextField { id: buyerPhone; objectName: "giftBuyerPhone"; Layout.fillWidth: true; implicitHeight: 48; font.pixelSize: 18
                            placeholderText: qsTr("Phone number"); inputMethodHints: Qt.ImhDialableCharactersOnly; onAccepted: forFirst.forceActiveFocus() }
                    }
                    Rectangle {
                        id: matchBox
                        readonly property var match: w.card.buyerMatch ?? ({})
                        visible: (match.id ?? "") !== "" && !w.checkHasCustomer
                        Layout.fillWidth: true
                        implicitHeight: matchColumn.implicitHeight + 20
                        radius: 8; color: "#3b2f14"; border.color: "#f59e0b"
                        ColumnLayout {
                            id: matchColumn
                            anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 10
                            Label { Layout.fillWidth: true; Layout.preferredWidth: 1; wrapMode: Text.WordWrap; font.pixelSize: 17
                                text: qsTr("That phone number is %1's. Is this the purchaser? If not, correct the number.").arg(matchBox.match.name ?? "") }
                            Button { implicitHeight: 52; font.pixelSize: 17; highlighted: true
                                text: qsTr("Yes, Use %1").arg(matchBox.match.name ?? ""); onClicked: w.activate(matchBox.match.id) }
                        }
                    }
                    Label { text: qsTr("Purchased For"); font.pixelSize: 17 }
                    GridLayout {
                        Layout.fillWidth: true
                        columns: w.narrow ? 1 : 3
                        TextField { id: forFirst; objectName: "giftForFirst"; Layout.fillWidth: true; implicitHeight: 48; font.pixelSize: 18
                            placeholderText: qsTr("First name"); onAccepted: forLast.forceActiveFocus() }
                        TextField { id: forLast; objectName: "giftForLast"; Layout.fillWidth: true; implicitHeight: 48; font.pixelSize: 18
                            placeholderText: qsTr("Last name") }
                        Button { Layout.fillWidth: true; implicitHeight: 48; font.pixelSize: 17; visible: !w.checkHasCustomer
                            enabled: buyerFirst.text.trim() !== "" && buyerLast.text.trim() !== ""
                            text: qsTr("Same as Purchaser"); onClicked: { forFirst.text = buyerFirst.text; forLast.text = buyerLast.text } }
                    }
                    Label { text: qsTr("Amount"); font.pixelSize: 17 }
                    RowLayout {
                        Layout.fillWidth: true
                        Repeater {
                            model: [2500, 5000, 7500, 10000]
                            delegate: Button {
                                required property int modelData
                                Layout.fillWidth: true; Layout.preferredWidth: 1
                                implicitHeight: 54; font.pixelSize: 19
                                text: "$" + modelData / 100
                                checkable: true
                                checked: w.amountCents === modelData
                                onClicked: { other.text = ""; formOther.text = ""; w.amountCents = modelData }
                            }
                        }
                        TextField { id: formOther; objectName: "giftFormOther"; Layout.fillWidth: true; Layout.preferredWidth: 1; implicitHeight: 54; font.pixelSize: 18
                            placeholderText: qsTr("Other $"); inputMethodHints: Qt.ImhFormattedNumbersOnly
                            onTextEdited: {
                                const v = Number(text.replace(/[^0-9.]/g, ""))
                                w.amountCents = isNaN(v) ? 0 : Math.round(v * 100)
                            } }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12
                        Button {
                            objectName: "giftActivateSell"
                            readonly property bool named: forFirst.text.trim() !== "" && forLast.text.trim() !== ""
                                && (w.checkHasCustomer || (buyerFirst.text.trim() !== "" && buyerLast.text.trim() !== ""))
                            Layout.fillWidth: true; Layout.preferredWidth: 2; implicitHeight: 64; font.pixelSize: 19; highlighted: true
                            enabled: named && w.amountCents > 0
                            text: !named ? qsTr("Enter the first and last names") : w.amountCents <= 0 ? qsTr("Choose an amount")
                                  : qsTr("Sell %1 Card on the Check").arg("$" + (w.amountCents / 100).toFixed(2))
                            onClicked: w.activate("")
                        }
                        Button { Layout.fillWidth: true; Layout.preferredWidth: 1; implicitHeight: 64; font.pixelSize: 19
                            text: qsTr("Cancel"); onClicked: w.stopActivating() }
                    }
                }
            }
        }
    }
}
