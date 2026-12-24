import QtQuick
import QtQuick.Layouts

// Counting a drawer or bank bill by bill: how many of each of the store's
// bills and coins (Store Settings -> Cash), typed on the keypad, adding up
// as you go. Blind counts (Store Settings or the person) never show what
// should be there. Covers the whole window while open.
//
// With a change fund under the drawer (owner 2026-11-28/29), a second list counts the change fund
// bill by bill too, on its own. Opening (Open the store): the till and the change fund counted
// before the first sale, then Start the day; Not now (a manager) and Sign out instead of Cancel.
Rectangle {
    id: sheet
    property PosService pos
    property var controller
    property var denominations: []
    property real drawerId: 0       // 0: mine
    property string title: ""
    property bool bank: false
    property var counts: []
    property int row: 0
    property bool opening: false
    property bool canSkip: false     // opening: a manager's Not now
    property int tillExpectedCents: 0
    property int changeFundCents: 0  // what the change fund should be (0: none, unless opening)
    // Opening: Done with the till (or the change fund) not counted goes to it instead of opening at $0
    // (owner 2026-12-18: on 12-17 Done with nothing typed opened the drawer at $0). Typing 0 counts.
    property string openingNeeded: ""
    // Opening: filled in with what the last count left here (owner 2026-12-24): {by, when, till, change, otherCents}.
    // Checked against the drawer and its slip; the first key typed on a line replaces what was filled in.
    property var last: null
    property var filled: []          // the counts as filled in; empty: counted new
    property bool replaceNext: false
    readonly property bool matchesLast: opening && filled.length > 0 && filled.length === counts.length
                                        && filled.every((v, i) => (parseFloat(v || "0") || 0) === (parseFloat(counts[i] || "0") || 0))
    onRowChanged: replaceNext = filled.length > 0
    readonly property bool hasChange: opening || changeFundCents > 0
    readonly property int n: denominations.length
    // Rows: the drawer's bills and coins, then Other (a check taken but not rung as its own payment,
    // owner 2026-11-29: an amount, part of the drawer's count), then the change fund's bills and coins.
    readonly property int otherRow: n
    readonly property int changeStart: n + 1
    // Then the deposit (owner 2026-12-02: at close the cash beyond the till goes to the bank; the till
    // left for tomorrow is counted above, the deposit's amount typed here). Part of the drawer's count.
    readonly property bool hasDeposit: !opening && !bank
    property int depositExpectedCents: -1   // what the deposit should be (-1: not shown, a blind count)
    property bool depositAsked: false
    readonly property int depositRow: n + 1 + (hasChange ? n : 0)
    // Last (askCardTerminalTotal, owner 2026-11-29): the card terminal's total for the day so far.
    property bool askCard: false
    readonly property bool hasCard: askCard && !opening && !bank
    readonly property int cardRow: depositRow + (hasDeposit ? 1 : 0)
    readonly property int rowCount: cardRow + (hasCard ? 1 : 0)
    signal counted(bool keepGoing)
    function amountRow(r) { return r === otherRow || (hasDeposit && r === depositRow) || (hasCard && r === cardRow) }
    readonly property var rowsModel: {
        const out = []
        for (let i = 0; i < n; ++i) out.push({ cents: denominations[i].cents, text: denominations[i].text, section: 0, other: false })
        out.push({ cents: 0, text: qsTr("Other"), section: 0, other: true })
        if (hasChange)
            for (let i = 0; i < n; ++i) out.push({ cents: denominations[i].cents, text: denominations[i].text, section: 1, other: false })
        if (hasDeposit)
            out.push({ cents: 0, text: qsTr("Deposit"), section: 3, other: true, deposit: true })
        if (hasCard)
            out.push({ cents: 0, text: qsTr("Cards"), section: 2, other: true, card: true })
        return out
    }

    function start(id, name, pieces, isBank, changeCents, cardTotal, depositCents) {
        opening = false
        last = null
        filled = []
        replaceNext = false
        askCard = cardTotal ?? false
        depositExpectedCents = depositCents ?? -1
        depositAsked = false
        drawerId = id
        title = name
        bank = isBank
        denominations = pieces
        changeFundCents = changeCents ?? 0
        counts = rowsModel.map(() => "")
        row = 0
        visible = true
    }
    function countNew() {
        filled = []
        counts = rowsModel.map(() => "")
        row = 0
        replaceNext = false
    }
    function fillFromLast() {
        if (!last || (last.till ?? []).length !== n || (last.change ?? []).length !== n) return
        const some = v => v > 0 ? String(v) : ""
        const c = last.till.map(some)
        c.push(last.otherCents > 0 ? (last.otherCents / 100).toFixed(2) : "")
        filled = c.concat(last.change.map(some))
        counts = filled.slice()
        replaceNext = true
    }
    function startOpening(name, pieces, tillCents, changeCents, manager, lastCount) {
        opening = true
        last = lastCount ?? null
        filled = []
        replaceNext = false
        drawerId = 0
        title = name
        bank = false
        canSkip = manager
        denominations = pieces
        tillExpectedCents = tillCents ?? 0
        changeFundCents = changeCents ?? 0
        openingNeeded = ""
        counts = rowsModel.map(() => "")
        row = 0
        fillFromLast()
        visible = true
    }
    function start0(section) { return section === 0 ? 0 : changeStart }
    function sectionCounts(section) {
        const out = []
        for (let i = 0; i < n; ++i) out.push(parseInt(counts[start0(section) + i] || "0") || 0)
        return out
    }
    function otherCents() { return Math.round((parseFloat(counts[otherRow] || "0") || 0) * 100) }
    function cardCents() { return Math.round((parseFloat(counts[cardRow] || "0") || 0) * 100) }
    function depositCents() { return hasDeposit ? Math.round((parseFloat(counts[depositRow] || "0") || 0) * 100) : 0 }
    function sectionCents(section) {
        let total = section === 0 ? otherCents() : 0
        for (let i = 0; i < n; ++i)
            total += denominations[i].cents * (parseInt(counts[start0(section) + i] || "0") || 0)
        return total
    }
    function cents() { return sectionCents(0) }
    function tillTouched() {
        for (let i = 0; i <= otherRow; ++i) if ((counts[i] ?? "") !== "") return true
        return false
    }
    function changeTouched() {
        for (let i = changeStart; i < changeStart + n; ++i) if ((counts[i] ?? "") !== "") return true
        return false
    }
    function money(c) {
        return (pos ? pos.currencySymbol : "$") + (c / 100).toFixed(2)
    }
    function key(k) {
        if (k === "next") { row = (row + 1) % Math.max(1, rowCount); return }
        const c = counts.slice()
        if (replaceNext) {
            replaceNext = false
            c[row] = ""
            if (k === "⌫") { counts = c; return }
        }
        if (k === "⌫") c[row] = c[row].slice(0, -1)
        else if (amountRow(row)) {   // an amount, like 45.50
            if (k === "." && c[row].includes(".")) return
            if (c[row].includes(".") && c[row].split(".")[1].length >= 2) return
            if (c[row].length < 8) c[row] += k
        } else if (k === ".") return
        else if (c[row].length < 5) c[row] = (c[row] === "0" ? "" : c[row]) + k
        counts = c
    }
    function done(keepGoing) {
        if (opening) {
            if (tillExpectedCents > 0 && !tillTouched()) {
                row = 0
                openingNeeded = qsTr("Nothing counted in the till yet. This store starts with %1: count it, then Start the day (type 0 if it's empty).").arg(money(tillExpectedCents))
                return
            }
            if (changeFundCents > 0 && !changeTouched()) {
                row = changeStart
                openingNeeded = qsTr("Now the change fund under the drawer (it should be %1): count it, then Start the day (type 0 if there's none).").arg(money(changeFundCents))
                return
            }
            openingNeeded = ""
            pos.startDay(sectionCounts(0), sectionCounts(1), otherCents(), filled.length > 0)
            return   // the sheet goes away once the drawer is open
        }
        if (hasChange && !changeTouched()) {   // the change fund is counted too
            row = changeStart
            return
        }
        // Closing: the deposit taken out. When one is expected (a count that isn't blind) it must be typed,
        // 0 if none: left empty, the drawer closed hundreds short and the deposit was counted on a new drawer
        // (owner 2026-12-14). Otherwise asked once; left empty it's none.
        if (hasDeposit && keepGoing !== true && (counts[depositRow] ?? "") === ""
            && (!depositAsked || depositExpectedCents > 0)) {
            depositAsked = true
            row = depositRow
            return
        }
        if (hasCard && (counts[cardRow] ?? "") === "") {   // and the card terminal's total
            row = cardRow
            return
        }
        pos.countDrawerPieces(drawerId, sectionCounts(0), hasChange ? sectionCounts(1) : undefined, otherCents(), keepGoing === true,
                               hasCard ? cardCents() : -1, keepGoing === true ? 0 : depositCents())
        visible = false
        counted(keepGoing === true)
    }

    visible: false
    color: "#e60f1318"
    // The page behind is off while counting (its keypad would take the touches too).
    onVisibleChanged: TouchGuard.sheetOpen = visible
    Component.onDestruction: if (visible) TouchGuard.sheetOpen = false
    readonly property bool wide: width > height

    // Touches stop here, not on the page behind.
    MouseArea { anchors.fill: parent; hoverEnabled: true }

    Rectangle {
        anchors.centerIn: parent
        width: Math.min(parent.width - 24, sheet.wide ? 900 : 520)
        height: Math.min(parent.height - 24, sheet.wide ? 640 : 1100)
        radius: 14
        color: "#232933"
        border.color: "#1f8a4c"
        border.width: 2

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 16
            spacing: 10

            Text {
                Layout.fillWidth: true
                text: sheet.opening ? qsTr("Open the store: %1").arg(sheet.title) : qsTr("Count %1").arg(sheet.title)
                color: "white"
                font.pixelSize: 24
                font.bold: true
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                text: sheet.opening && sheet.filled.length > 0
                      ? qsTr("Filled in from the last count, by %1, %2. Open the drawer and check each line against it and the slip. If a line is off, touch it and type what's there.")
                            .arg(sheet.last ? sheet.last.by : "").arg(sheet.last ? sheet.last.when : "")
                      : sheet.opening ? qsTr("Count the till, then the change fund under the drawer, bill by bill: touch a row, type how many, then Next. Sales ring after Start the day.")
                      : sheet.hasChange ? qsTr("Touch a row, type how many, then Next. Then the change fund under the drawer, bill by bill, counted on its own.")
                      : qsTr("Touch a row, type how many, then Next.")
                color: "#8a94a6"
                font.pixelSize: 15
                wrapMode: Text.WordWrap
            }

            GridLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                columns: sheet.wide ? 2 : 1
                columnSpacing: 16
                rowSpacing: 10

                // The bills and coins.
                Flickable {
                    id: list
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 160
                    contentHeight: rows.implicitHeight
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ColumnLayout {
                        id: rows
                        width: list.width
                        spacing: 4
                        Repeater {
                            model: sheet.rowsModel
                            delegate: ColumnLayout {
                                id: entry
                                required property var modelData
                                required property int index
                                Layout.fillWidth: true
                                spacing: 4
                                // A heading over each list: the till (or drawer), then the change fund.
                                Text {
                                    visible: (sheet.hasChange && (entry.index === 0 || entry.index === sheet.changeStart)) || (sheet.hasCard && entry.index === sheet.cardRow)
                                             || (sheet.hasDeposit && entry.index === sheet.depositRow)
                                    Layout.fillWidth: true
                                    Layout.topMargin: entry.index === 0 ? 0 : 10
                                    text: {
                                        const sec = entry.modelData.section
                                        if (sec === 2)
                                            return qsTr("Card terminal: its total for the day so far (batch report)")
                                        if (sec === 3)
                                            return qsTr("Deposit: the cash taken out for the bank")
                                                 + (sheet.depositExpectedCents >= 0 ? "   " + qsTr("(should be %1)").arg(sheet.money(sheet.depositExpectedCents)) : "")
                                        const label = sec === 0 ? (sheet.opening ? qsTr("Till (in the drawer)") : sheet.hasDeposit ? qsTr("Till left in the drawer") : qsTr("In the drawer"))
                                                                : qsTr("Change fund (under the drawer)")
                                        const should = sec === 0 ? (sheet.opening ? sheet.tillExpectedCents : 0) : sheet.changeFundCents
                                        return label + ": " + sheet.money(sheet.sectionCents(sec))
                                             + (should > 0 ? "   " + qsTr("(should be %1)").arg(sheet.money(should)) : "")
                                    }
                                    color: entry.modelData.section === 0 ? "#9cc0ff" : entry.modelData.section === 2 ? "#7ee2a8"
                                         : entry.modelData.section === 3 ? "#e0a3ff" : "#f5b940"
                                    font.pixelSize: 17
                                    font.bold: true
                                    wrapMode: Text.WordWrap   // "(should be $x)" was cut to "(should..."
                                }
                            Rectangle {
                                id: line
                                readonly property var modelData: entry.modelData
                                readonly property int index: entry.index
                                readonly property bool current: sheet.row === index
                                readonly property int n: parseInt(sheet.counts[index] || "0") || 0
                                objectName: modelData.card ? "countCards" : modelData.deposit ? "countDeposit" : modelData.other ? "countOther" : (modelData.section === 1 ? "countChange-" : "countRow-") + modelData.cents
                                Layout.fillWidth: true
                                Layout.preferredHeight: 52
                                radius: 8
                                // Filled in and since changed: amber.
                                readonly property bool off: sheet.filled.length > index
                                    && (parseFloat(sheet.filled[index] || "0") || 0) !== (parseFloat(sheet.counts[index] || "0") || 0)
                                color: current ? "#2f6fd6" : off ? "#5c4310" : "#14171c"
                                border.color: current ? "#9cc0ff" : "transparent"
                                onCurrentChanged: if (current) list.contentY = Math.max(0, Math.min(entry.y + y - list.height / 2 + height / 2, list.contentHeight - list.height))
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 14
                                    anchors.rightMargin: 14
                                    Text {
                                        Layout.preferredWidth: 110
                                        text: line.modelData.text
                                        color: "white"
                                        font.pixelSize: 22
                                        font.bold: true
                                    }
                                    Text {
                                        Layout.fillWidth: true
                                        text: line.modelData.other
                                              ? (line.modelData.card ? qsTr("total: ") : line.modelData.deposit ? qsTr("amount: ") : qsTr("checks, etc.: ")) + (sheet.pos ? sheet.pos.currencySymbol : "$") + (sheet.counts[line.index] || (line.current ? "_" : "0"))
                                              : "× " + (sheet.counts[line.index] || (line.current ? "_" : "0"))
                                        color: "white"
                                        font.pixelSize: 22
                                    }
                                    Text {
                                        readonly property int amount: line.modelData.card ? sheet.cardCents() : line.modelData.deposit ? sheet.depositCents() : line.modelData.other ? sheet.otherCents() : line.n * line.modelData.cents
                                        text: sheet.money(amount)
                                        color: amount > 0 ? "white" : "#5d6676"
                                        font.pixelSize: 20
                                    }
                                }
                                TapHandler { onTapped: sheet.row = line.index }
                            }
                            }
                        }
                    }
                }

                // The keypad.
                GridLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: sheet.wide
                    Layout.preferredHeight: sheet.wide ? -1 : 300
                    Layout.maximumWidth: sheet.wide ? 340 : 100000
                    columns: 3
                    rowSpacing: 6
                    columnSpacing: 6
                    Repeater {
                        model: sheet.amountRow(sheet.row)
                               ? ["7", "8", "9", "4", "5", "6", "1", "2", "3", ".", "0", "⌫", "next"]
                               : ["7", "8", "9", "4", "5", "6", "1", "2", "3", "⌫", "0", "next"]
                        delegate: WidgetKey {
                            required property string modelData
                            objectName: "countKey-" + modelData
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.minimumHeight: 48
                            text: modelData === "next" ? qsTr("Next ↓") : modelData
                            fontScale: modelData === "next" ? 0.3 : 0.42
                            accent: modelData === "next"
                            onClicked: sheet.key(modelData)
                        }
                    }
                }
            }

            Text {
                objectName: "countOpeningNeeded"
                Layout.fillWidth: true
                visible: sheet.opening && sheet.openingNeeded !== ""
                text: sheet.openingNeeded
                color: "#ffcc66"
                font.pixelSize: 20
                font.bold: true
                wrapMode: Text.WordWrap
            }
            Text {
                objectName: "countDepositNeeded"
                Layout.fillWidth: true
                visible: sheet.hasDeposit && sheet.depositAsked && sheet.depositExpectedCents > 0
                         && (sheet.counts[sheet.depositRow] ?? "") === ""
                text: qsTr("Type the deposit you took out for the bank (should be %1), then Done. Type 0 if none.")
                          .arg(sheet.money(Math.max(0, sheet.depositExpectedCents)))
                color: "#ffcc66"
                font.pixelSize: 20
                font.bold: true
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    // With a change fund, both totals side by side (owner 2026-12-02: "$100.00" alone, by the
                    // keypad, read like the change fund's total).
                    text: sheet.opening ? qsTr("Till + change fund")
                          : sheet.hasDeposit ? (sheet.hasChange ? qsTr("Till + deposit + change fund") : qsTr("Till + deposit"))
                          : sheet.hasChange ? qsTr("In the drawer + change fund") : qsTr("Counted")
                    color: "white"
                    font.pixelSize: 22
                }
                Text {
                    objectName: "countTotal"
                    text: sheet.money(sheet.sectionCents(0))
                          + (sheet.hasDeposit ? " + " + sheet.money(sheet.depositCents()) : "")
                          + (sheet.hasChange ? " + " + sheet.money(sheet.sectionCents(1)) : "")
                    color: "white"
                    font.pixelSize: 28
                    font.bold: true
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                WidgetKey {
                    objectName: "countCancel"
                    visible: !sheet.opening
                    Layout.fillWidth: true
                    Layout.preferredHeight: 60
                    text: qsTr("Cancel")
                    fontScale: 0.3
                    onClicked: sheet.visible = false
                }
                WidgetKey {
                    objectName: "openingCountNew"
                    visible: sheet.opening && sheet.filled.length > 0
                    Layout.fillWidth: true
                    Layout.preferredWidth: sheet.matchesLast ? 110 : -1   // room for the long green one
                    Layout.preferredHeight: 60
                    text: qsTr("Count new")
                    fontScale: 0.3
                    onClicked: sheet.countNew()
                }
                WidgetKey {
                    objectName: "openingSkip"
                    visible: sheet.opening && sheet.canSkip
                    Layout.fillWidth: true
                    Layout.preferredWidth: sheet.matchesLast ? 110 : -1   // room for the long green one
                    Layout.preferredHeight: 60
                    text: qsTr("Not now")
                    fontScale: 0.3
                    onClicked: sheet.pos.skipOpening()
                }
                // Pops the register's drawer to count it (owner 2026-12-04), opening or closing.
                WidgetKey {
                    objectName: "countOpenDrawer"
                    visible: !sheet.bank
                    Layout.fillWidth: true
                    Layout.preferredWidth: sheet.matchesLast ? 110 : -1   // room for the long green one
                    Layout.preferredHeight: 60
                    text: qsTr("Open Drawer")
                    fontScale: 0.3
                    onClicked: sheet.pos.openDrawerToCount()
                }
                WidgetKey {
                    objectName: "openingSignOut"
                    visible: sheet.opening
                    Layout.fillWidth: true
                    Layout.preferredWidth: sheet.matchesLast ? 110 : -1   // room for the long green one
                    Layout.preferredHeight: 60
                    text: qsTr("Sign out")
                    fontScale: 0.3
                    onClicked: if (sheet.controller) sheet.controller.command("logout")
                }
                // A shift count (owner 2026-11-29): counted and printed, the drawer carries on with it.
                WidgetKey {
                    objectName: "countShift"
                    visible: !sheet.opening && !sheet.bank
                    Layout.fillWidth: true
                    Layout.preferredHeight: 60
                    text: qsTr("Shift count")
                    fontScale: 0.3
                    accent: true
                    onClicked: sheet.done(true)
                }
                WidgetKey {
                    objectName: "countDone"
                    Layout.fillWidth: true
                    Layout.preferredWidth: sheet.matchesLast ? 330 : -1
                    Layout.preferredHeight: 60
                    text: sheet.matchesLast ? qsTr("I checked it. It matches.") : sheet.opening ? qsTr("Start the day") : sheet.bank ? qsTr("Check Out") : qsTr("Close drawer")
                    fontScale: 0.3
                    baseColor: "#1f6b40"
                    onClicked: sheet.done()
                }
            }
        }
    }
}
