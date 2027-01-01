import QtQuick
import QtQuick.Layouts

// What the guest sees at the counter:
// - between guests: the store's logo and its messages / pictures in turn;
// - while ordering: each item with its choices, the total, their rewards
//   (or a way to join with their phone number);
// - when the cashier asks: tip choices, or a custom amount;
// - after paying: thank you, their change and points, and a receipt by
//   print or text.
Rectangle {
    id: d
    property PosService pos
    // The screen's controller: with a Customer Display page (Edit Pages), the guest sees that page;
    // without one (or no controller), the built-in layout below.
    property LayoutController controller: null
    readonly property bool usePage: controller !== null && controller.hasGuestPage
    // For the page's widgets: they find the customer display (the phone keypad) through this.
    readonly property bool guestHost: true
    // Adding their phone or email: the store's privacy notice first, accepted once per check.
    function askPhone(title, done) { privacyPad.first(() => keypad.ask(title, false, done)) }
    // A new customer, asked in turn (owner 2027-01-01): phone, email (when the page asks for it), first name, last
    // name. Each but the phone can be skipped; someone already on file with a name is asked nothing more.
    property bool joining: false
    // The register shows its cashier where the guest is (RegisterPhoneAsk.qml) until they're done.
    property bool rewarding: false
    readonly property string step: !rewarding || !hasCheck ? "" : privacyPad.visible ? "privacy" : keypad.visible ? "phone"
                                   : emailPad.visible ? (emailPad.name ? "name" : "email") : joining ? "phone" : ""
    onStepChanged: Qt.callLater(sendStep)   // once things settle: one question to the next isn't "done"
    function sendStep() {
        if (step === "") rewarding = false
        if (d.pos) d.pos.guestStep(step)
    }
    Component.onCompleted: if (d.pos) d.pos.guestScreen(true)
    Component.onDestruction: if (d.pos) d.pos.guestScreen(false)
    onPosChanged: if (d.pos) d.pos.guestScreen(true)
    // Said before the server was there, or the server started again since: say it again.
    readonly property bool unknown: hasCheck && loyalty.guestHere === false
    onUnknownChanged: if (unknown) d.pos.guestScreen(true)
    // Customer Declined on the register: whatever is up closes.
    readonly property int stops: loyalty.stops ?? 0
    onStopsChanged: if (rewarding) { rewarding = false; joining = false; keypad.close(); emailPad.close(); privacyPad.close() }
    property bool joinEmail: true
    function joinRewards(withEmail) {
        d.rewarding = true
        d.askPhone(qsTr("Your phone number"), phone => {
            d.joinEmail = withEmail
            d.joining = true
            joinWait.restart()
            d.pos.customerJoin(phone, d.privacyAccepted)
        })
    }
    Timer { id: joinWait; interval: 5000; onTriggered: d.joining = false }   // it didn't go through
    function joined() {
        d.joining = false
        if (!d.hasCheck || (d.loyalty.named ?? false) || (d.loyalty.member ?? "") === "") return
        if (d.joinEmail && !(d.loyalty.hasEmail ?? true)) d.addEmail()
        else d.addName()
    }
    function addEmail() {
        d.rewarding = true
        privacyPad.first(() => emailPad.ask(qsTr("Your email (for offers)"), email => {
            d.pos.customerEmail(email, d.privacyAccepted)
            d.addName()
        }, false, () => d.addName()))
    }
    function addName() {
        if (d.loyalty.named ?? false) return
        emailPad.ask(qsTr("Your first name"), first =>
            emailPad.ask(qsTr("Your last name"), last => d.pos.customerName(first, last), true,
                         () => d.pos.customerName(first, "")), true, null)
    }
    property bool privacyAccepted: false
    // The check, while the cashier works it: not over the tables or Manager with one still open.
    readonly property bool hasCheck: pos !== null && pos.hasCheck && (controller === null || controller.selling)
    readonly property var lines: hasCheck ? pos.lines : []
    readonly property var totals: hasCheck ? pos.totals : ({})
    readonly property var prompt: pos ? pos.customerPrompt : ({})
    readonly property var loyalty: prompt.loyalty ?? ({})
    readonly property color accent: prompt.accent || "#2f6fd6"
    readonly property real unit: Math.max(14, Math.min(width, height * 1.6) / 40)
    // Pictures by ref ("store:logo.png", a path...): this screen's copy.
    function img(ref) { return pos ? (pos.imageRevision < 0 ? undefined : pos.imageUrl(ref)) : ref }
    readonly property string logo: !prompt.logo ? "" : img(prompt.logo)
    // Between guests: the store's picture or animated GIF in the left third (Store Settings).
    readonly property string panelRef: prompt.panel ?? ""
    // Or a video there (an MP4 on the Pi), where this screen can play one (VideoPanel.qml is built in).
    readonly property string videoPath: prompt.video ?? ""
    property bool videoFailed: false
    onVideoPathChanged: videoFailed = false
    readonly property bool panelShown: !hasCheck && !thanking && (panelRef !== "" || videoPath !== "")

    color: "#0f1318"

    // What was showing, for the thank-you once the check is closed.
    property var lastTotals: ({})
    property var lastLoyalty: ({})
    // (Only while they belong to a check: closing empties them, maybe
    // before hasCheck itself changes.)
    onTotalsChanged: if (totals.total !== undefined) lastTotals = totals
    onLoyaltyChanged: {
        if (loyalty.earning !== undefined) lastLoyalty = loyalty
        if (joining && (loyalty.member ?? "") !== "") Qt.callLater(joined)
    }
    property bool thanking: false
    property bool receiptDone: false
    Timer { id: thanks; interval: 20000; onTriggered: d.thanking = false }
    Connections {
        target: d.pos
        function onCheckClosed() { d.thanking = true; d.receiptDone = false; thanks.restart() }
    }
    // A new check, or none: what the last guest was typing goes away (not onto the next guest).
    onHasCheckChanged: { joining = false; rewarding = false; emailPad.close(); privacyPad.close(); privacyAccepted = false; if (hasCheck) { thanking = false; keypad.close() } }
    // The cashier asks for a tip: the tip choices come first.
    readonly property bool askingTip: prompt.askingTip ?? false
    onAskingTipChanged: if (askingTip) { emailPad.close(); privacyPad.close() }
    // For the page's widgets: a keypad or keyboard is up (touches are its own).
    readonly property bool overlayOpen: idCard.visible || contestCard.visible || keypad.visible || emailPad.visible || privacyPad.visible

    // --- the Customer Display page, when the store has one ---
    Loader {
        anchors.fill: parent
        active: d.usePage
        sourceComponent: GuestPageView { controller: d.controller }
    }

    // --- header: logo or name, and the check ---
    Rectangle {
        id: header
        visible: !d.usePage
        anchors { left: parent.left; right: parent.right; top: parent.top }
        height: d.unit * 3.4
        color: d.accent
        Image {
            visible: d.logo !== ""
            anchors { left: parent.left; leftMargin: d.unit; verticalCenter: parent.verticalCenter }
            height: parent.height * 0.75
            fillMode: Image.PreserveAspectFit
            source: d.logo
        }
        Text {
            visible: d.logo === ""
            anchors { left: parent.left; leftMargin: d.unit; verticalCenter: parent.verticalCenter }
            text: d.pos ? d.pos.storeName : ""
            color: "white"
            font.pixelSize: d.unit * 1.6
            font.bold: true
        }
        Text {
            anchors { right: parent.right; rightMargin: d.unit; verticalCenter: parent.verticalCenter }
            visible: d.hasCheck
            text: (d.prompt.label ?? "") + (d.prompt.checkId ? "  ·  #" + d.prompt.checkId : "")
            color: "white"
            font.pixelSize: d.unit * 1.2
        }
    }

    Item {
        id: body
        anchors { left: parent.left; right: parent.right; top: d.usePage ? parent.top : header.bottom; bottom: parent.bottom }

        // --- between guests: messages and pictures in turn ---
        Item {
            id: idle
            // Between guests: the whole screen; during a sale: the two thirds beside the order.
            anchors { left: d.hasCheck || d.panelShown ? orderPanel.right : parent.left; right: parent.right; top: parent.top; bottom: parent.bottom }
            visible: (!d.thanking || d.hasCheck) && !d.usePage
            // The slides (guestslides.hh): a message; "image:<ref>" a picture; "video:<path>" a video
            // played once to its end, muted; "video:<path>#sound" the same with its sound.
            readonly property var slides: d.prompt.slides ?? []
            property int index: 0
            // A video plays on while a check is open (and while the thank-you covers this), only
            // without its sound: the turn never stops for a sale.
            readonly property bool quiet: d.hasCheck || !idle.visible
            // Videos this screen can't play (no Qt Multimedia: all; else the ones that failed, tried
            // again every 10 minutes) are skipped, so the turn never sticks on one.
            property bool videoOff: false
            property var badVideos: ({})
            function usable(s) { return !s.startsWith("video:") || (!videoOff && !badVideos[s]) }
            // The next slide that can show (the same one when it's the only one).
            function next() {
                const n = slides.length
                for (let k = 1; k <= n; ++k) {
                    const j = (index + k) % n
                    if (usable(slides[j])) { index = j; return }
                }
            }
            function videoFailed() {
                const bad = Object.assign({}, badVideos)
                bad[slide.current] = true
                badVideos = bad
                fade.restart()
            }
            // Each message 7 seconds, each picture 10; a video until it ends.
            Timer {
                interval: slide.picture ? 10000 : 7000
                running: !d.usePage && idle.slides.length > 1 && !slide.video
                repeat: true
                onTriggered: { fade.restart() }
            }
            // A video that never says it ended: on after 10 minutes anyway.
            Timer {
                id: videoCap
                interval: 10 * 60 * 1000
                running: !d.usePage && slide.video
                onTriggered: fade.restart()
            }
            Timer {
                interval: 10 * 60 * 1000
                running: Object.keys(idle.badVideos).length > 0
                repeat: true
                onTriggered: idle.badVideos = ({})
            }
            SequentialAnimation {
                id: fade
                NumberAnimation { target: slide; property: "opacity"; to: 0; duration: 350 }
                ScriptAction {
                    script: {
                        idle.next()
                        videoCap.restart()
                        // A video: played in the one player kept for the whole time (from the start); a picture or
                        // a message: the player paused, not thrown away (owner 2026-12-01: a new player for each
                        // video start stalled the store's server ~10 s and dropped tablets).
                        if (videoSlide.item) {
                            if (slide.video)
                                videoSlide.item.play(slide.videoUrl)
                            else
                                videoSlide.item.rest()
                        }
                    }
                }
                NumberAnimation { target: slide; property: "opacity"; to: 1; duration: 350 }
            }
            Item {
                id: slide
                anchors.fill: parent
                anchors.margins: d.unit * 2
                readonly property string shown: idle.slides.length ? idle.slides[idle.index % idle.slides.length] : ""
                // One that can't show (a video this screen can't play): the store's name instead.
                readonly property string current: idle.usable(shown) ? shown : ""
                readonly property bool picture: current.startsWith("image:")
                readonly property bool video: current.startsWith("video:")
                readonly property bool sound: video && current.endsWith("#sound")
                // "file://" and the path, each part spelled for a link (a name with a space or a "?").
                readonly property string videoUrl: !video ? "" : "file://" + current.slice(6, sound ? -6 : undefined).split("/").map(encodeURIComponent).join("/")
                Image {
                    anchors.fill: parent
                    visible: slide.picture
                    fillMode: Image.PreserveAspectFit
                    source: !slide.picture ? "" : d.img(slide.current.slice(6))
                }
                // A video: GuestVideoSlide.qml, where this screen has Qt Multimedia.
                Loader {
                    id: videoSlide
                    anchors.fill: parent
                    active: !idle.videoOff && !d.usePage
                    visible: slide.video
                    source: active ? "GuestVideoSlide.qml" : ""
                    onStatusChanged: if (status === Loader.Error) { idle.videoOff = true; fade.restart() }
                    onLoaded: {
                        item.sound = Qt.binding(() => slide.sound)
                        item.muted = Qt.binding(() => idle.quiet)
                        item.finished.connect(() => fade.restart())
                        item.failed.connect(() => idle.videoFailed())
                        if (slide.video)
                            item.play(slide.videoUrl)
                    }
                }
                ColumnLayout {
                    anchors.centerIn: parent
                    width: parent.width
                    visible: !slide.picture && !slide.video
                    spacing: d.unit
                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        text: qsTr("Welcome!")
                        color: Qt.lighter(d.accent, 1.5)
                        font.pixelSize: d.unit * 1.6
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1   // wrapped text: its width from the layout, not its own (no recursive rearrange)
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        text: slide.current !== "" ? slide.current : (d.pos ? d.pos.storeName : "")
                        color: "white"
                        font.pixelSize: d.unit * 2.4
                        font.bold: true
                    }
                }
            }
        }

        // On the page: the thank-you covers it.
        Rectangle {
            anchors.fill: parent
            visible: d.usePage && d.thanking && !d.hasCheck
            color: "#0f1318"
        }
        // --- thank you ---
        ColumnLayout {
            anchors.centerIn: parent
            width: parent.width * 0.8
            visible: d.thanking && !d.hasCheck
            spacing: d.unit * 0.8
            Text {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Thank you!")
                color: "#7ee2a8"
                font.pixelSize: d.unit * 3.4
                font.bold: true
            }
            Text {
                Layout.alignment: Qt.AlignHCenter
                visible: d.lastTotals.hasChange ?? false
                text: qsTr("Your change: %1").arg(d.lastTotals.change ?? "")
                color: "white"
                font.pixelSize: d.unit * 2
            }
            Text {
                Layout.alignment: Qt.AlignHCenter
                visible: (d.lastLoyalty.member ?? "") !== "" && (d.lastLoyalty.earning ?? 0) > 0
                text: qsTr("You earned %1 points").arg(d.lastLoyalty.earning ?? 0)
                color: "#f5b940"
                font.pixelSize: d.unit * 1.4
            }
            // A receipt?
            RowLayout {
                Layout.alignment: Qt.AlignHCenter
                Layout.topMargin: d.unit
                visible: !d.receiptDone && (d.prompt.askReceipt ?? true)
                spacing: d.unit * 0.6
                component Choice: Rectangle {
                    id: choice
                    property string label
                    signal picked()
                    implicitWidth: d.unit * 9
                    implicitHeight: d.unit * 3.4
                    radius: d.unit * 0.5
                    color: tap.pressed ? Qt.lighter(d.accent, 1.3) : "#2a313d"
                    Text { anchors.centerIn: parent; text: choice.label; color: "white"; font.pixelSize: d.unit * 1.2 }
                    TapHandler { id: tap; onTapped: choice.picked() }
                }
                Choice { label: qsTr("Print receipt"); onPicked: { d.pos.sendReceipt("print"); d.receiptDone = true } }
                Choice {
                    visible: d.prompt.canText ?? false
                    label: qsTr("Text me")
                    onPicked: keypad.ask(qsTr("Your phone number"), false, phone => { d.pos.sendReceipt("text", phone); d.receiptDone = true })
                }
                Choice { label: qsTr("No receipt"); onPicked: d.receiptDone = true }
            }
        }

        // --- the order: the left third (the Order summary panel's layout), the messages go on beside it ---
        Rectangle {
            id: orderPanel
            anchors { left: parent.left; top: parent.top; bottom: parent.bottom }
            width: d.hasCheck || d.panelShown ? parent.width / 3 : 0
            visible: (d.hasCheck || d.panelShown) && !d.usePage
            color: "#151a22"
            border.color: "#2c3442"
            border.width: 1

            // No sale: the store's video, picture, or an animated GIF playing.
            Loader {
                id: video
                anchors.fill: parent
                anchors.margins: 1
                active: d.panelShown && d.videoPath !== "" && !d.videoFailed
                source: active ? "VideoPanel.qml" : ""
                onStatusChanged: if (status === Loader.Error) d.videoFailed = true   // no video here: the picture
                onLoaded: {
                    item.source = d.videoPath.startsWith("/") ? "file://" + d.videoPath : d.videoPath
                    item.failed.connect(() => d.videoFailed = true)
                }
            }
            AnimatedImage {
                anchors.fill: parent
                anchors.margins: 1
                visible: d.panelShown && video.status !== Loader.Ready && d.panelRef !== ""
                fillMode: Image.PreserveAspectCrop
                playing: visible
                source: visible ? d.img(d.panelRef) : ""
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: d.unit * 0.8
                spacing: d.unit * 0.3
                visible: d.hasCheck

                // Rewards: their points, or join.
                Rectangle {
                    objectName: "guestRewards"
                    visible: d.loyalty.enabled ?? false
                    Layout.fillWidth: true
                    Layout.preferredHeight: d.unit * 4.4
                    radius: d.unit * 0.5
                    color: "#1b222c"
                    border.color: (d.loyalty.member ?? "") !== "" ? "#f5b940" : d.accent
                    border.width: 2
                    Column {
                        anchors.centerIn: parent
                        width: parent.width - d.unit
                        visible: (d.loyalty.member ?? "") !== ""
                        Text {
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            text: (d.loyalty.named ?? false) ? qsTr("Hi %1!").arg(d.loyalty.member ?? "")
                                                             : qsTr("Welcome! (%1)").arg(d.loyalty.member ?? "")
                            color: "white"
                            font.pixelSize: d.unit * 1.2
                            fontSizeMode: Text.HorizontalFit
                            minimumPixelSize: d.unit * 0.7
                            font.bold: true
                        }
                        Text {
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            text: qsTr("%1 points · +%2 today").arg(d.loyalty.points ?? 0).arg(d.loyalty.earning ?? 0)
                            color: "#f5b940"
                            font.pixelSize: d.unit
                        }
                        Text {
                            width: parent.width
                            horizontalAlignment: Text.AlignHCenter
                            visible: d.loyalty.cigarettes ?? false
                            text: qsTr("Cigarettes don't earn points")
                            color: "#cbd5e1"
                            font.pixelSize: d.unit * 0.65
                            fontSizeMode: Text.HorizontalFit
                            minimumPixelSize: Math.round(d.unit * 0.4)
                        }
                    }
                    Text {
                        anchors.fill: parent
                        anchors.margins: d.unit * 0.4
                        visible: (d.loyalty.member ?? "") === ""
                        text: qsTr("Earn rewards: touch to add your phone")
                              + (d.loyalty.cigarettes ? "\n(" + qsTr("Cigarettes don't earn points") + ")" : "")
                        color: "white"
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        wrapMode: Text.WordWrap
                        fontSizeMode: Text.Fit   // the left third is narrow: smaller rather than past the box
                        minimumPixelSize: Math.round(d.unit * 0.5)
                        font.pixelSize: d.unit
                    }
                    TapHandler {
                        enabled: (d.loyalty.member ?? "") === ""
                        onTapped: d.joinRewards(true)
                    }
                }


                ListView {
                    id: list
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: d.lines
                    spacing: d.unit * 0.3
                    onCountChanged: positionViewAtEnd()   // the newest item stays in view
                    delegate: Column {
                        id: row
                        required property var modelData
                        width: ListView.view.width
                        visible: !modelData.comment
                        RowLayout {
                            width: parent.width
                            Text {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 1   // wrapped text: its width from the layout, not its own (no recursive rearrange)
                                text: (row.modelData.quantity > 1 ? row.modelData.quantity + " × " : "") + row.modelData.name
                                color: row.modelData.voided ? "#e06c75" : "white"
                                font.strikeout: row.modelData.voided ?? false
                                font.pixelSize: d.unit * 0.85
                                wrapMode: Text.Wrap
                                maximumLineCount: 2
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.alignment: Qt.AlignTop
                                text: row.modelData.voided ? qsTr("void") : row.modelData.price
                                color: row.modelData.voided ? "#e06c75" : "white"
                                font.pixelSize: d.unit * 0.85
                            }
                        }
                        Repeater {
                            model: row.modelData.modifiers ?? []
                            delegate: RowLayout {
                                required property var modelData
                                width: row.width
                                Text {
                                    Layout.fillWidth: true
                                    leftPadding: d.unit
                                    text: "+ " + (modelData.name ?? modelData)
                                    color: "#9aa4b5"
                                    font.pixelSize: d.unit * 0.7
                                    elide: Text.ElideRight
                                }
                                // Included in the item's price above.
                                Text { text: modelData.price ? "+" + modelData.price : ""; color: "#9aa4b5"; font.pixelSize: d.unit * 0.7 }
                            }
                        }
                        // A manufacturer buydown / promotion under its item.
                        RowLayout {
                            visible: (row.modelData.buydown ?? "") !== ""
                            width: row.width
                            Text {
                                Layout.fillWidth: true
                                leftPadding: d.unit
                                text: row.modelData.buydown ?? ""
                                color: "#7ee2a8"
                                font.pixelSize: d.unit * 0.7
                                elide: Text.ElideRight
                            }
                            Text { text: row.modelData.buydownPrice ?? ""; color: "#7ee2a8"; font.pixelSize: d.unit * 0.7 }
                        }
                    }
                }

                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 2; color: "#2c3442" }
                component Line: RowLayout {
                    property alias label: l.text
                    property alias value: v.text
                    property real size: 0.85
                    property color ink: "white"
                    Layout.fillWidth: true
                    Text { id: l; Layout.fillWidth: true; color: "#c7cedb"; font.pixelSize: d.unit * parent.size; elide: Text.ElideRight }
                    Text { id: v; color: parent.ink; font.pixelSize: d.unit * parent.size }
                }
                Line { label: (d.totals.taxIncluded ?? false) ? qsTr("Items") : qsTr("Subtotal"); value: d.totals.items ?? "" }
                Line {
                    label: qsTr("Discounts & promotions")
                    value: d.totals.discounts ?? ""
                    visible: d.totals.hasDiscount ?? false
                    ink: "#7ee2a8"
                }
                Line {
                    label: qsTr("Savings")
                    value: d.totals.buydowns ?? ""
                    visible: d.totals.hasBuydowns ?? false
                    ink: "#7ee2a8"
                }
                // Each tax on its own (food and beverage, merchandise...), as the Order summary panel shows them.
                // Prices include tax: the subtotal without tax, then the tax in it.
                Line { label: qsTr("Subtotal"); value: d.totals.subtotal ?? ""; visible: d.totals.taxIncluded ?? false }
                Line { label: qsTr("Tax"); value: d.totals.tax ?? ""; visible: (d.totals.taxLines ?? []).length === 0 }
                Repeater {
                    model: d.totals.taxLines ?? []
                    delegate: Line {
                        required property var modelData
                        label: modelData.name
                        value: modelData.amount
                    }
                }
                Line { label: qsTr("Gratuity"); value: d.totals.gratuity ?? ""; visible: d.totals.hasGratuity ?? false }
                Line { label: qsTr("Tip"); value: d.prompt.tip || d.totals.tips || ""; visible: (d.prompt.tipChosen ?? false) || (d.totals.hasTips ?? false) }
                Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 2; color: "#2c3442" }
                Line { label: qsTr("Total"); value: d.totals.total ?? ""; size: 1.6 }
                Line { label: qsTr("Paid"); value: d.totals.paid ?? ""; visible: d.hasCheck && d.pos.payments.length > 0 }
                Line { label: qsTr("Change"); value: d.totals.change ?? ""; visible: d.totals.hasChange ?? false; size: 1.2 }
            }
        }
    }

    // --- tip choices, when the cashier asks ---
    Rectangle {
        anchors.fill: parent
        visible: (d.prompt.askingTip ?? false) && !keypad.visible && !emailPad.visible
        color: "#ee0f1318"
        ColumnLayout {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.88, d.unit * 52)
            spacing: d.unit
            Text {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Add a tip?")
                color: "white"
                font.pixelSize: d.unit * 2.6
                font.bold: true
            }
            Text {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Total %1").arg(d.totals.total ?? "")
                color: "#9aa4b5"
                font.pixelSize: d.unit * 1.3
            }
            GridLayout {
                Layout.fillWidth: true
                columns: Math.min(4, Math.max(1, (d.prompt.choices ?? []).length))
                rowSpacing: d.unit * 0.6
                columnSpacing: d.unit * 0.6
                Repeater {
                    model: d.prompt.choices ?? []
                    delegate: Rectangle {
                        id: choice
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.preferredHeight: d.unit * 6
                        radius: d.unit * 0.6
                        color: hit.pressed ? Qt.lighter(d.accent, 1.3) : d.accent
                        Column {
                            anchors.centerIn: parent
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: choice.modelData.percent + "%"
                                color: "white"
                                font.pixelSize: d.unit * 2.2
                                font.bold: true
                            }
                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: choice.modelData.amount
                                color: "#e6ecff"
                                font.pixelSize: d.unit * 1.1
                            }
                        }
                        TapHandler { id: hit; onTapped: d.pos.customerTip("percent", choice.modelData.percent * 100) }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: d.unit * 0.6
                Repeater {
                    model: [{ label: qsTr("Custom amount"), custom: true }, { label: qsTr("No tip"), custom: false }]
                    delegate: Rectangle {
                        id: other
                        required property var modelData
                        Layout.fillWidth: true
                        Layout.preferredHeight: d.unit * 3.4
                        radius: d.unit * 0.6
                        color: otherTap.pressed ? "#3a414f" : "#2a313d"
                        Text { anchors.centerIn: parent; text: other.modelData.label; color: "white"; font.pixelSize: d.unit * 1.3 }
                        TapHandler {
                            id: otherTap
                            onTapped: other.modelData.custom
                                       ? keypad.ask(qsTr("Tip amount"), true, cents => d.pos.customerTip("amount", cents))
                                       : d.pos.customerTip("none", 0)
                        }
                    }
                }
            }
        }
    }

    // --- a contest: beside the order during a sale, else the whole screen ---
    ContestEntry {
        id: contestCard
        // A drawing with tickets asks on the whole screen, with a chime (owner 2026-12-29); not answered for a while
        // during a sale, it moves beside the order, so the total shows.
        readonly property bool tickets: (shown.kind ?? "") === "tickets"
        readonly property bool ticketAsk: visible && asking && tickets
        property bool waited: false
        onTicketAskChanged: {
            waited = false
            if (ticketAsk && d.controller) d.controller.guestChime()
        }
        Timer { interval: 30000; running: contestCard.ticketAsk; onTriggered: contestCard.waited = true }
        readonly property bool beside: d.hasCheck && d.width > d.height && (!tickets || (waited && asking))
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
        width: beside ? parent.width * 2 / 3 : parent.width
        pos: d.pos
        contest: d.prompt.contest ?? ({})
        result: d.prompt.contestResult ?? ({})
        checkId: d.prompt.checkId ?? 0
        // The tip and the receipt questions come first; asked only during a sale, its thank-you, or when the cashier offers it.
        ready: !d.askingTip && (busy || d.hasCheck || (contestCard.contest.checkId ?? 0) === 0
                                || (d.thanking && (d.receiptDone || !(d.prompt.askReceipt ?? true))))
        unit: d.unit
        accent: d.accent
        picture: d.img
        privacyFirst: next => privacyPad.first(next)
        privacyAccepted: d.privacyAccepted
    }

    // --- a keypad for the guest: a phone number, or an amount ---
    Rectangle {
        id: keypad
        objectName: "guestKeypad"
        anchors.fill: parent
        visible: false
        // Touches stop here: nothing under the keypad (the page's widgets) takes them too.
        MouseArea { anchors.fill: parent }
        color: "#f00f1318"
        property string title
        property bool money: false
        property string entry: ""
        property var done: null
        function ask(t, isMoney, then) { title = t; money = isMoney; entry = ""; done = then; visible = true }
        function close() { visible = false; done = null }
        readonly property string shown: !money ? entry
            : "$" + (Number(entry || "0") / 100).toFixed(2)
        ColumnLayout {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.6, d.unit * 26)
            spacing: d.unit * 0.5
            Text { Layout.alignment: Qt.AlignHCenter; text: keypad.title; color: "white"; font.pixelSize: d.unit * 1.6; font.bold: true }
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: d.unit * 3
                radius: d.unit * 0.4
                color: "#1b222c"
                Text { anchors.centerIn: parent; text: keypad.shown || " "; color: "white"; font.pixelSize: d.unit * 1.8 }
            }
            GridLayout {
                Layout.fillWidth: true
                columns: 3
                rowSpacing: d.unit * 0.4
                columnSpacing: d.unit * 0.4
                Repeater {
                    model: ["1", "2", "3", "4", "5", "6", "7", "8", "9", "⌫", "0", "OK"]
                    delegate: Rectangle {
                        id: key
                        required property string modelData
                        objectName: "guestKey-" + modelData
                        Layout.fillWidth: true
                        Layout.preferredHeight: d.unit * 3.2
                        radius: d.unit * 0.4
                        color: keyTap.pressed ? Qt.lighter(d.accent, 1.3) : modelData === "OK" ? d.accent : "#2a313d"
                        Text { anchors.centerIn: parent; text: key.modelData; color: "white"; font.pixelSize: d.unit * 1.5 }
                        // TapHandler: every tap counts ("555" is not a double-click).
                        TapHandler {
                            id: keyTap
                            onTapped: {
                                if (key.modelData === "⌫")
                                    keypad.entry = keypad.entry.slice(0, -1)
                                else if (key.modelData === "OK") {
                                    const then = keypad.done
                                    const value = keypad.entry
                                    keypad.close()
                                    if (then && value !== "")
                                        then(keypad.money ? Number(value) : value)
                                } else if (keypad.entry.length < 12)
                                    keypad.entry += key.modelData
                            }
                        }
                    }
                }
            }
            Text {
                Layout.alignment: Qt.AlignHCenter
                text: qsTr("Cancel")
                color: "#9aa4b5"
                font.pixelSize: d.unit * 1.1
                TapHandler { onTapped: keypad.close() }
            }
        }
    }

    // --- a keyboard for the guest: their email address, or their name ---
    Rectangle {
        id: emailPad
        objectName: "guestTyping"
        anchors.fill: parent
        visible: false
        MouseArea { anchors.fill: parent }   // touches stop here (see the keypad)
        color: "#f00f1318"
        property string title
        property string entry: ""
        property var done: null
        property bool name: false      // a name: letters only, each part starting with a capital
        property var skip: null        // what Skip does (the next question)
        property bool skips: false
        function ask(t, then, isName, skipped) {
            title = t; entry = ""; done = then; name = isName ?? false
            skips = skipped !== undefined; skip = skipped ?? null
            visible = true
        }
        function close() { visible = false; done = null; skip = null }
        onVisibleChanged: if (visible) keypad.close()
        readonly property bool capital: name && (entry === "" || /[ '-]$/.test(entry))
        readonly property var rows: name ? [["q", "w", "e", "r", "t", "y", "u", "i", "o", "p"],
                                            ["a", "s", "d", "f", "g", "h", "j", "k", "l", "'"],
                                            ["z", "x", "c", "v", "b", "n", "m", "-"],
                                            ["␣", "⌫"]]
                                   : [["1", "2", "3", "4", "5", "6", "7", "8", "9", "0"],
                                     ["q", "w", "e", "r", "t", "y", "u", "i", "o", "p"],
                                     ["a", "s", "d", "f", "g", "h", "j", "k", "l", "@"],
                                     ["z", "x", "c", "v", "b", "n", "m", ".", "_", "-"],
                                     ["@gmail.com", ".com", "⌫"]]
        ColumnLayout {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.92, d.unit * 44)
            spacing: d.unit * 0.4
            Text { Layout.alignment: Qt.AlignHCenter; text: emailPad.title; color: "white"; font.pixelSize: d.unit * 1.5; font.bold: true }
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: d.unit * 2.8
                radius: d.unit * 0.4
                color: "#1b222c"
                Text {
                    anchors.fill: parent
                    anchors.margins: d.unit * 0.5
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    text: emailPad.entry || " "
                    color: "white"
                    elide: Text.ElideLeft
                    font.pixelSize: d.unit * 1.5
                }
            }
            Repeater {
                model: emailPad.rows
                delegate: RowLayout {
                    id: keyRow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: d.unit * 0.3
                    Repeater {
                        model: keyRow.modelData
                        delegate: Rectangle {
                            id: ekey
                            required property string modelData
                            Layout.fillWidth: true
                            Layout.preferredWidth: modelData.length > 2 ? 3 : 1
                            Layout.preferredHeight: d.unit * 2.6
                            radius: d.unit * 0.35
                            color: etap.pressed ? Qt.lighter(d.accent, 1.3) : "#2a313d"
                            objectName: "guestType-" + modelData
                            readonly property string typed: modelData === "␣" ? " " : emailPad.capital ? modelData.toUpperCase() : modelData
                            Text { anchors.centerIn: parent; text: ekey.modelData === "␣" ? qsTr("Space") : ekey.typed; color: "white"; font.pixelSize: d.unit * 1.2 }
                            TapHandler {
                                id: etap
                                onTapped: {
                                    if (ekey.modelData === "⌫")
                                        emailPad.entry = emailPad.entry.slice(0, -1)
                                    else if (emailPad.entry.length < (emailPad.name ? 40 : 80))
                                        emailPad.entry += ekey.typed
                                }
                            }
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: d.unit * 0.3
                spacing: d.unit * 0.6
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: d.unit * 2.8
                    radius: d.unit * 0.4
                    color: "#2a313d"
                    objectName: "guestTypingSkip"
                    Text { anchors.centerIn: parent; text: emailPad.skips ? qsTr("Skip") : qsTr("Cancel"); color: "#c7cedb"; font.pixelSize: d.unit * 1.2 }
                    TapHandler {
                        onTapped: {
                            const next = emailPad.skip
                            emailPad.close()
                            if (next) next()
                        }
                    }
                }
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: d.unit * 2.8
                    radius: d.unit * 0.4
                    objectName: "guestTypingDone"
                    readonly property bool ok: emailPad.name ? emailPad.entry.trim() !== "" : /^[^@\s]+@[^@\s]+\.[^@\s]+$/.test(emailPad.entry)
                    color: ok ? d.accent : "#3a4150"
                    Text { anchors.centerIn: parent; text: qsTr("Done"); color: "white"; font.pixelSize: d.unit * 1.2; font.bold: true }
                    TapHandler {
                        onTapped: {
                            if (!parent.ok) return
                            const then = emailPad.done
                            const value = emailPad.entry
                            emailPad.close()
                            if (then) then(value)
                        }
                    }
                }
            }
        }
    }

    // A price check at the counter: the guest sees the item and its price too.
    PriceCheckOverlay {
        anchors.fill: parent
        z: 100
        pos: d.pos
        guest: true
    }

    // --- the privacy notice, before a guest gives their phone or email ---
    Rectangle {
        id: privacyPad
        objectName: "guestPrivacy"
        anchors.fill: parent
        visible: false
        MouseArea { anchors.fill: parent }   // touches stop here (see the keypad)
        color: "#f00f1318"
        property var then: null
        readonly property string text: d.prompt.privacy ?? ""
        // Accepted already on this check, or no notice set: straight on.
        function first(next) {
            if (d.privacyAccepted || text === "") { next(); return }
            then = next
            visible = true
        }
        function close() { visible = false; then = null }
        ColumnLayout {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.9, d.unit * 40)
            spacing: d.unit * 0.8
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Your privacy")
                color: "white"; font.bold: true; font.pixelSize: d.unit * 1.6
            }
            Text {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                text: privacyPad.text
                color: "#d9dee7"
                wrapMode: Text.WordWrap
                font.pixelSize: d.unit * 0.95
                lineHeight: 1.15
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.topMargin: d.unit * 0.4
                spacing: d.unit * 0.6
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: d.unit * 2.8
                    radius: d.unit * 0.4
                    color: "#2a313d"
                    Text { anchors.centerIn: parent; text: qsTr("No Thanks"); color: "#c7cedb"; font.pixelSize: d.unit * 1.2 }
                    TapHandler { onTapped: privacyPad.close() }
                }
                Rectangle {
                    objectName: "guestPrivacyAccept"
                    Layout.fillWidth: true
                    Layout.preferredHeight: d.unit * 2.8
                    radius: d.unit * 0.4
                    color: d.accent
                    Text { anchors.centerIn: parent; text: qsTr("Accept"); color: "white"; font.bold: true; font.pixelSize: d.unit * 1.2 }
                    TapHandler {
                        onTapped: {
                            const next = privacyPad.then
                            d.privacyAccepted = true
                            privacyPad.close()
                            if (next) next()
                        }
                    }
                }
            }
        }
    }

    // --- the cashier's ID check is waiting (owner 2026-12-28): ask the guest for their ID ---
    // Over everything else here, and gone once the ID is scanned, typed, refused or the check is cancelled.
    // Why it ended is the cashier's to say. What the guest was typing is still under it.
    Rectangle {
        id: idCard
        objectName: "guestIdCard"
        readonly property int age: d.pos ? (d.pos.ageAsk.age ?? 0) : 0
        anchors.fill: parent
        z: 110   // over a price check too
        visible: age > 0
        onVisibleChanged: if (visible && d.controller) d.controller.guestChime()
        color: "#0f1318"   // solid: no amount shows until the ID passes (owner 2026-12-28)
        MouseArea { anchors.fill: parent }   // touches stop here
        ColumnLayout {
            anchors.centerIn: parent
            width: parent.width * 0.86
            spacing: d.unit * 1.2
            // An ID card, drawn.
            Rectangle {
                Layout.alignment: Qt.AlignHCenter
                Layout.preferredWidth: d.unit * 11
                Layout.preferredHeight: d.unit * 7
                radius: d.unit * 0.7
                color: "#f0b429"
                Rectangle {
                    x: d.unit; y: d.unit * 1.2
                    width: d.unit * 3.4; height: d.unit * 4.6
                    radius: d.unit * 0.3
                    color: "#0f1318"
                    clip: true
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: d.unit * 0.7
                        width: d.unit * 1.5; height: width; radius: width / 2
                        color: "#f0b429"
                    }
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: d.unit * 2.6
                        width: d.unit * 2.6; height: d.unit * 3; radius: width / 2
                        color: "#f0b429"
                    }
                }
                Column {
                    x: d.unit * 5.2; y: d.unit * 1.6
                    spacing: d.unit * 0.8
                    Repeater {
                        model: [4.6, 3.6, 4.6]
                        delegate: Rectangle {
                            required property real modelData
                            width: d.unit * modelData; height: d.unit * 0.6; radius: height / 2
                            color: "#0f1318"
                        }
                    }
                }
            }
            Text {
                objectName: "guestIdText"
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: qsTr("Please Present a Valid Form of Identification")
                color: "white"
                font.pixelSize: d.unit * 2.8
                font.bold: true
            }
            Text {
                Layout.fillWidth: true
                Layout.preferredWidth: 1
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: qsTr("You must be %1 or older to buy this item.").arg(idCard.age)
                color: "#d9dee7"
                font.pixelSize: d.unit * 1.5
            }
        }
    }
}
