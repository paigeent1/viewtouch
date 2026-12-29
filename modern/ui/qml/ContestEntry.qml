import QtQuick
import QtQuick.Layouts

// The guest screen's contest (Store Settings > Contests; app/pos_contest.cpp): asked beside the order when
// something on the sale brings it up, or when the cashier offers it. A guest enters step by step: the question,
// their guess, phone or email, name (not asked when that's a customer on file), and whether they want offers. Once they start, it stays up while the sale
// is paid and closed; the next guest's sale, No Thanks or a minute untouched takes it away.
Rectangle {
    id: c
    objectName: "contestCard"
    property PosService pos
    property var contest: ({})      // customerPrompt.contest: {} when there's none to ask
    property var result: ({})       // customerPrompt.contestResult: {at, key, ok, text}, or a lookup: {at, lookup, ok, text, first, hasEmail}
    property var checkId: 0         // the sale on this screen now (0: none)
    property bool ready: true       // may be asked now (not over the tip choices, or a receipt not answered yet)
    property real unit: 20
    property color accent: "#2f6fd6"
    property var picture: ref => ref
    property var privacyFirst: next => next()   // the privacy notice, then next()
    property bool privacyAccepted: false
    property bool agreed: false     // they accepted it while entering (kept when the sale closes)

    property var card: null         // the one being entered (kept when the sale closes)
    property string step: ""        // "": asked; "guess", "name", "phone", "email", "offers", "done"
    property string dismissed: ""   // the key of the one they said No Thanks to
    property string guess: ""
    property string name: ""
    property string phone: ""
    property string email: ""
    property bool offers: false
    property string first: ""       // on file: their first name (the name isn't asked)
    property bool hasEmail: false   // ...and their email is on file too
    property bool waiting: false
    property string problem: ""
    property var answeredAt: 0
    property var answeredLookup: 0
    readonly property bool asking: card === null && (contest.key ?? "") !== "" && contest.key !== dismissed
    readonly property var shown: card ?? contest
    readonly property bool busy: card !== null
    readonly property var steps: {
        const s = []
        if (shown.kind !== "drawing" && shown.kind !== "tickets") s.push("guess")
        if (shown.contact !== "email") s.push("phone")
        if (shown.contact === "email" || (shown.contact === "both" && !hasEmail)) s.push("email")
        if (first === "") s.push("name")
        s.push("offers")
        return s
    }

    visible: ready && (busy || asking)
    color: "#f50f1318"

    function reset() {
        card = null; step = ""; guess = ""; name = ""; phone = ""; email = ""
        offers = false; first = ""; hasEmail = false; agreed = false; waiting = false; problem = ""
    }
    function dismiss() { dismissed = shown.key ?? ""; reset() }
    function start() { const k = contest; reset(); card = k; step = steps[0]; idle.restart() }
    function go(by) {
        problem = ""
        const i = steps.indexOf(step) + by
        if (i < 0) { dismiss(); return }
        const to = steps[Math.min(i, steps.length - 1)]
        if (by > 0 && (to === "phone" || to === "email"))
            privacyFirst(() => { if (c.busy) { c.agreed = c.agreed || c.privacyAccepted; c.step = to } })
        else
            step = to
    }
    readonly property bool stepOk: step === "guess" ? guess !== ""
        : step === "name" ? name.trim().length > 1
        : step === "phone" ? phone.length >= 10
        : step === "email" ? /^[^@\s]+@[^@\s]+\.[^@\s]+$/.test(email) : true
    function next() {
        if (!stepOk || waiting) return
        if (step === "phone" || step === "email") {   // a customer on file?
            waiting = true
            problem = ""
            answeredAt = result.at ?? 0
            answeredLookup = result.lookup ?? 0
            pos.contestLookup(card.id, card.checkId, phone, step === "email" ? email : "")
            return
        }
        if (step !== "offers") { go(1); return }
        waiting = true
        problem = ""
        answeredAt = result.at ?? 0
        pos.contestEnter(card.id, card.checkId, { key: card.key, guess: guess, name: first === "" ? name.trim() : "", phone: phone, email: email,
                                                  offers: offers, privacy: agreed })
        idle.restart()
    }
    onResultChanged: {
        if (!waiting || !result.at) return
        if (step === "phone" || step === "email") {
            if (!result.lookup || result.lookup === answeredLookup) return
            waiting = false
            if (!result.ok) { problem = result.text ?? ""; return }
            // (Email after a phone that wasn't theirs on file: found by it now, maybe.)
            hasEmail = step === "phone" && (result.hasEmail ?? false)
            first = result.first ?? ""
            go(1)
            return
        }
        if (result.lookup || result.at === answeredAt) return
        waiting = false
        if (result.ok) { step = "done"; finished.restart() }
        else problem = result.text ?? ""
    }
    // The next guest's sale: what the last one was typing goes away.
    onCheckIdChanged: if (busy && step !== "done" && checkId > 0 && card.checkId > 0 && card.checkId !== checkId) dismiss()
    Timer { id: idle; interval: 60000; onTriggered: if (c.busy) c.dismiss() }
    Timer { id: finished; interval: 7000; onTriggered: if (c.step === "done") c.dismiss() }

    function key(k) {
        idle.restart()
        let v = step === "guess" ? guess : step === "name" ? name : step === "phone" ? phone : email
        if (k === "⌫") v = v.slice(0, -1)
        else if (v.length < (step === "guess" ? 9 : step === "name" ? 40 : step === "phone" ? 11 : 80)) v += k
        if (step === "guess") guess = v
        else if (step === "name") name = v
        else if (step === "phone") phone = v
        else email = v
    }

    MouseArea { anchors.fill: parent }   // touches stop here

    component Big: Rectangle {
        id: big
        property string label
        property bool main: false
        property bool on: true
        signal picked()
        Layout.fillWidth: true
        Layout.preferredWidth: 1
        Layout.preferredHeight: c.unit * 2.8
        radius: c.unit * 0.4
        color: !main ? "#2a313d" : on ? (bigTap.pressed ? Qt.lighter(c.accent, 1.3) : c.accent) : "#3a4150"
        Text {
            anchors { fill: parent; margins: c.unit * 0.3 }
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            text: big.label
            color: big.main ? "white" : "#c7cedb"
            font.bold: big.main
            font.pixelSize: c.unit * 1.2
            fontSizeMode: Text.Fit
            minimumPixelSize: c.unit * 0.7
        }
        TapHandler { id: bigTap; onTapped: if (big.on) big.picked() }
    }

    // --- asked ---
    ColumnLayout {
        anchors { fill: parent; margins: c.unit }
        visible: c.step === ""
        spacing: c.unit * 0.6
        Text {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: c.shown.name ?? ""
            color: Qt.lighter(c.accent, 1.5)
            font.pixelSize: c.unit * 1.3
        }
        Image {
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: (c.shown.image ?? "") !== ""
            fillMode: Image.PreserveAspectFit
            sourceSize.height: 900
            source: visible ? (c.picture(c.shown.image) ?? "") : ""
        }
        Item { Layout.fillHeight: true; visible: (c.shown.image ?? "") === "" }
        Text {
            objectName: "contestQuestion"
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: c.shown.question || qsTr("Enter our drawing!")
            color: "white"
            font.pixelSize: c.unit * 1.9
            font.bold: true
        }
        Text {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            visible: (c.shown.prize ?? "") !== ""
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: qsTr("Win %1").arg(c.shown.prize ?? "")
            color: "#f5b940"
            font.pixelSize: c.unit * 1.5
        }
        Item { Layout.fillHeight: true; visible: (c.shown.image ?? "") === "" }
        RowLayout {
            Layout.fillWidth: true
            spacing: c.unit * 0.6
            Big { objectName: "contestNoThanks"; label: qsTr("No Thanks"); onPicked: c.dismiss() }
            Big { objectName: "contestStart"; label: c.shown.kind === "tickets" ? qsTr("Yes, enter me!") : qsTr("Enter the contest"); main: true; onPicked: c.start() }
        }
        Text {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: c.shown.rules ?? ""
            color: "#9aa4b5"
            font.pixelSize: c.unit * 0.7
        }
    }

    // --- typed ---
    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - c.unit * 1.6, c.unit * (c.step === "guess" || c.step === "phone" ? 22 : 40))
        visible: c.step !== "" && c.step !== "done"
        spacing: c.unit * 0.4
        Text {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: c.step === "guess" ? (c.shown.question || qsTr("Your guess")) : c.step === "name" ? qsTr("Your name")
                : c.step === "phone" ? qsTr("Your phone number") : c.step === "email" ? qsTr("Your email address")
                : c.first !== "" ? qsTr("Welcome back, %1!").arg(c.first) : qsTr("Almost done!")
            color: "white"
            font.pixelSize: c.unit * 1.5
            font.bold: true
        }
        Rectangle {
            visible: c.step !== "offers"
            Layout.fillWidth: true
            Layout.preferredHeight: c.unit * 2.8
            radius: c.unit * 0.4
            color: "#1b222c"
            Text {
                objectName: "contestTyped"
                anchors { fill: parent; margins: c.unit * 0.4 }
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                text: c.step === "guess" ? c.guess : c.step === "name" ? c.name : c.step === "phone" ? c.phone : c.email
                color: "white"
                elide: Text.ElideLeft
                font.pixelSize: c.unit * 1.6
            }
        }
        Repeater {
            model: c.step === "guess" || c.step === "phone" ? [["1", "2", "3"], ["4", "5", "6"], ["7", "8", "9"], ["", "0", "⌫"]]
                 : c.step === "name" ? [["q", "w", "e", "r", "t", "y", "u", "i", "o", "p"], ["a", "s", "d", "f", "g", "h", "j", "k", "l", "ñ"],
                                        ["z", "x", "c", "v", "b", "n", "m", "'", "-", "."], [" ", "⌫"]]
                 : c.step === "email" ? [["1", "2", "3", "4", "5", "6", "7", "8", "9", "0"], ["q", "w", "e", "r", "t", "y", "u", "i", "o", "p"],
                                         ["a", "s", "d", "f", "g", "h", "j", "k", "l", "@"], ["z", "x", "c", "v", "b", "n", "m", ".", "_", "-"],
                                         ["@gmail.com", ".com", "⌫"]] : []
            delegate: RowLayout {
                id: row
                required property var modelData
                Layout.fillWidth: true
                spacing: c.unit * 0.3
                Repeater {
                    model: row.modelData
                    delegate: Rectangle {
                        id: k
                        required property string modelData
                        // A name's first letters: capitals.
                        readonly property string typed: c.step === "name" && (c.name === "" || c.name.endsWith(" ") || c.name.endsWith("-"))
                                                        ? modelData.toUpperCase() : modelData
                        objectName: "contestKey-" + modelData
                        opacity: modelData === "" ? 0 : 1
                        Layout.fillWidth: true
                        Layout.preferredWidth: modelData === " " ? 5 : modelData.length > 2 ? 3 : 1
                        Layout.preferredHeight: c.unit * 2.5
                        radius: c.unit * 0.35
                        color: kTap.pressed ? Qt.lighter(c.accent, 1.3) : "#2a313d"
                        Text { anchors.centerIn: parent; text: k.modelData === " " ? qsTr("space") : k.typed; color: "white"; font.pixelSize: c.unit * 1.2 }
                        TapHandler { id: kTap; onTapped: if (k.modelData !== "") c.key(k.typed) }
                    }
                }
            }
        }
        // Offers: only when they say so.
        Rectangle {
            objectName: "contestOffers"
            visible: c.step === "offers"
            Layout.fillWidth: true
            Layout.topMargin: c.unit
            Layout.preferredHeight: offersText.implicitHeight + c.unit * 1.6
            radius: c.unit * 0.4
            color: "#1b222c"
            border { width: c.offers ? 3 : 1; color: c.offers ? c.accent : "#3a4150" }
            Rectangle {
                id: box
                anchors { left: parent.left; leftMargin: c.unit * 0.8; verticalCenter: parent.verticalCenter }
                width: c.unit * 1.6; height: width
                radius: c.unit * 0.25
                color: c.offers ? c.accent : "transparent"
                border { width: 2; color: c.offers ? c.accent : "#9aa4b5" }
                Text { anchors.centerIn: parent; visible: c.offers; text: "✓"; color: "white"; font.pixelSize: c.unit * 1.2; font.bold: true }
            }
            Text {
                id: offersText
                anchors { left: box.right; right: parent.right; margins: c.unit * 0.8; verticalCenter: parent.verticalCenter }
                wrapMode: Text.WordWrap
                text: qsTr("Yes, send me offers and news from %1. (Not needed to enter.)").arg(c.pos ? c.pos.storeName : "")
                color: "white"
                font.pixelSize: c.unit * 1.1
            }
            TapHandler { onTapped: { c.offers = !c.offers; idle.restart() } }
        }
        Text {
            objectName: "contestProblem"
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            visible: c.problem !== ""
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: c.problem
            color: "#ffb4a8"
            font.pixelSize: c.unit * 1.1
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.topMargin: c.unit * 0.3
            spacing: c.unit * 0.6
            Big { objectName: "contestBack"; label: c.step === c.steps[0] ? qsTr("Cancel") : qsTr("Back"); onPicked: { idle.restart(); c.go(-1) } }
            Big {
                objectName: "contestNext"
                label: c.step !== "offers" ? qsTr("Next") : c.shown.kind === "tickets" ? qsTr("Get my ticket") : qsTr("Enter the contest")
                main: true
                on: c.stepOk && !c.waiting
                onPicked: { idle.restart(); c.next() }
            }
        }
    }

    // --- in ---
    ColumnLayout {
        anchors.centerIn: parent
        width: parent.width - c.unit * 2
        visible: c.step === "done"
        spacing: c.unit * 0.8
        Text {
            objectName: "contestIn"
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            text: c.result.text ?? ""
            color: "#7ee2a8"
            font.pixelSize: c.unit * 2.4
            font.bold: true
        }
        Text {
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            visible: c.guess !== ""
            horizontalAlignment: Text.AlignHCenter
            text: qsTr("Your guess: %1").arg(c.guess)
            color: "white"
            font.pixelSize: c.unit * 1.5
        }
    }
    TapHandler { enabled: c.step === "done"; onTapped: c.dismiss() }
}
