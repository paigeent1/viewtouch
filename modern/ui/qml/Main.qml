import QtQuick
import QtQuick.Controls.Fusion
import QtQuick.Layouts

ApplicationWindow {
    id: root

    required property LayoutController controller
    readonly property bool editing: controller.editing
    readonly property EditorController editor: controller.editor
    // Kiosk screens stay full screen; elsewhere F11 switches to a window.
    property bool kiosk: false
    // A stress test running (vtmodern --stress): its numbers over the screen.
    property QtObject stress: null
    // The customer display in the second monitor's part of this window (a
    // kiosk's one window spans both monitors). With one screen (trying it
    // out), the right third.
    property bool customerDisplay: false
    // Where the first monitor ends (set from the screens; 0: one screen).
    property real customerDisplayAt: 0
    readonly property real posWidth: !customerDisplay ? width
                                     : customerDisplayAt > 0 ? Math.min(width, customerDisplayAt)
                                     : Math.round(width * 0.66)
    // An on-screen keyboard for text fields: most touch screens have no
    // keyboard. --touch-keyboard yes|no, else the terminal's setting (Manager
    // -> Terminals), else on (Android: the device's own keyboard instead).
    property string keyboardFlag: ""
    readonly property string keyboardSetting: controller.pos ? ((controller.pos as PosService).terminalKeyboard ?? "") : ""
    property bool touchKeyboard: keyboardFlag !== "" ? keyboardFlag === "on"
                               : keyboardSetting !== "" ? keyboardSetting === "on"
                               : Qt.platform.os !== "android"
    // What a barcode scanner is typing (see the page's Keys).
    property string scanBuffer: ""
    // A license barcode typed by a keyboard-mode scanner (a Bluetooth one on a tablet): done when it stops.
    Timer {
        id: idScanEnd
        interval: 400
        onTriggered: {
            if (!root.scanBuffer.startsWith("@")) return
            const code = root.scanBuffer
            root.scanBuffer = ""
            root.controller.scanned(code)
        }
    }
    property double scanLast: 0
    // The text field being typed in, if any.
    readonly property Item typingIn: {
        const line = activeFocusItem as TextInput
        if (line && !line.readOnly)
            return line
        const area = activeFocusItem as TextEdit
        return area && !area.readOnly ? area : null
    }
    // The keyboard pops up over the screen (the page keeps its size). When it
    // would cover the field being typed in, the page (or the setup guide)
    // slides up just enough to keep the field in view, and back down after.
    // The device's own keyboard (Android): it pops up over the window (the
    // manifest's adjustNothing), and its top is where ours would be.
    readonly property rect deviceKeys: Qt.inputMethod.keyboardRectangle
    readonly property bool deviceKeysUp: !touchKeys.visible && Qt.inputMethod.visible && deviceKeys.height > 0
    readonly property bool keyboardUp: touchKeys.visible || deviceKeysUp
    readonly property real keysHeight: touchKeys.visible ? touchKeys.height
                                     : deviceKeysUp ? Math.min(root.height, deviceKeys.height) : 0
    readonly property real keysTop: touchKeys.visible ? root.height - touchKeys.height
                                  : deviceKeysUp ? (deviceKeys.y > 0 ? Math.min(root.height, deviceKeys.y)
                                                                     : root.height - keysHeight)
                                  : root.height
    property real lift: 0
    Behavior on lift { NumberAnimation { duration: 140; easing.type: Easing.OutCubic } }
    function inside(item, container) {
        for (let p = item; p; p = p.parent)
            if (p === container) return true
        return false
    }
    function updateLift() {
        const field = typingIn
        if (!keyboardUp || !field || !(inside(field, pageColumn) || inside(field, setupLoader))) {
            lift = 0
            return
        }
        // Where the field's bottom is with the page where it belongs.
        const bottom = field.mapToItem(null, 0, field.height).y + lift
        lift = Math.max(0, Math.min(bottom + 16 - keysTop, keysHeight))
    }
    onTypingInChanged: Qt.callLater(updateLift)
    onKeysTopChanged: Qt.callLater(updateLift)

    // Phones get phone pages (the controller decides; see formFactor).
    onWidthChanged: controller.windowResized(width, height)
    onHeightChanged: controller.windowResized(width, height)
    Component.onCompleted: controller.windowResized(width, height)

    width: 1280
    height: 720
    visible: true
    title: (editing ? qsTr("Editing — ") : "") + qsTr("ViewTouch — %1").arg(controller.pageName)
    color: editing ? EditorStyle.chrome : "black"

    palette {
        window: EditorStyle.panel
        windowText: EditorStyle.text
        base: EditorStyle.chrome
        alternateBase: EditorStyle.panelRaised
        text: EditorStyle.text
        button: EditorStyle.panelRaised
        buttonText: EditorStyle.text
        highlight: EditorStyle.accent
        highlightedText: "white"
        placeholderText: EditorStyle.muted
        toolTipBase: EditorStyle.panelRaised
        toolTipText: EditorStyle.text
        mid: EditorStyle.border
        dark: EditorStyle.chrome
        light: EditorStyle.panelRaised
    }

    function toast(text) {
        toastText.text = text
        toastBox.opacity = 1
        toastTimer.restart()
    }

    // Leave edit mode, asking first when there are unsaved changes.
    function requestLeaveEdit() {
        if (!editing)
            return
        if (editor.dirty)
            leaveDialog.open()
        else
            controller.leaveEditMode(false)
    }

    onEditingChanged: if (!editing) pageView.forceActiveFocus()
    // The page is switched off while something covers it, and that takes its keyboard focus: give it back
    // when the cover goes, or a keyboard-mode scanner types into nothing (BHDAN 2026-11-13: no UPC rang
    // after the receipt sheet / an ID check until ViewTouch restarted). Also when focus is left nowhere.
    onPageCoveredChanged: if (!pageCovered && !editing) Qt.callLater(() => pageView.forceActiveFocus())
    onActiveFocusItemChanged: if (!activeFocusItem && !editing && !pageCovered)
                                  Qt.callLater(() => { if (!root.activeFocusItem) pageView.forceActiveFocus() })
    // Focus left somewhere else the scanner can't reach (BHDAN 2026-11-28: the scanner stopped for a sale
    // until ViewTouch restarted): on a button, a list, a hidden or switched-off box, or something outside the
    // page with nothing covering it. Checked every 2 s: unless a box being typed in has it (visible, switched
    // on) or the page (or something on it) has it, the page takes the keyboard back. The log says what had it.
    function underPage(item) {
        for (let it = item; it; it = it.parent)
            if (it === pageView) return true
        return false
    }
    function underOverlay(item) {
        const o = root.Overlay.overlay
        for (let it = item; it; it = it.parent)
            if (it === o) return true
        return false
    }
    function reallyShown(item) {
        for (let it = item; it; it = it.parent)
            if (!it.visible || !it.enabled) return false
        return true
    }
    Timer {
        id: focusWatch
        interval: 2000
        repeat: true
        running: !root.editing && !root.pageCovered
        onTriggered: {
            // The register's window lost the keyboard (to the guest screen's window, say): the scanner
            // types into whichever window has it (BHDAN 2026-11-30, after Open the store).
            // Not from the Label Utility (owner 2026-12-01: it kept vanishing behind the register, "crashed").
            if (root.visible && !root.active && Qt.platform.os !== "android"
                    && !(Qt.application.state !== Qt.ApplicationActive && root.controller.labelUtilityOpen())) {
                console.info("Keyboard focus: the register's window took it back from",
                             Qt.application.state === Qt.ApplicationActive ? "another ViewTouch window" : "outside ViewTouch")
                root.requestActivate()
                Qt.callLater(() => pageView.forceActiveFocus())
                return   // (an inactive window has no focus item: nothing more to check)
            }
            const f = root.activeFocusItem
            if (f === pageView) return
            if (root.typingIn && root.reallyShown(root.typingIn)) return   // someone typing in a box
            const isText = f && (!!(f as TextInput) || !!(f as TextEdit))
            if (f && root.underPage(f) && root.reallyShown(f) && !isText)
                return   // a button or list on the page: keys it doesn't use still reach the page's scan catcher
            if (f && root.underOverlay(f) && root.reallyShown(f))
                return   // an open pop-up (a dialog, a picker): its own keys

            console.info("Keyboard focus: the page took it back from", f ? (f.objectName || String(f)) : "nothing")
            pageView.forceActiveFocus()
        }
    }

    // Something over the whole screen (see the page's `enabled`).
    readonly property bool pageCovered: selfOrder.visible || root.controller.asleep || cardWait.visible
                                        || receiptSheet.visible || setupLoader.active || jobChooser.visible || cashTipsPrompt.visible || openingSheet.visible
                                        || approvalPad.visible || allergySheet.visible || couponSheet.visible || holdSheet.visible
                                        || TouchGuard.sheetOpen || reasonSheet.visible || handoffSheet.visible
                                        || itemReturnSheet.visible || floorPlanChooser.visible || quickLabelSheet.visible
                                        || tvChannelPad.visible || dutyLogSheet.visible

    Loader {
        active: root.customerDisplay
        x: root.posWidth
        width: root.width - root.posWidth
        height: root.height
        sourceComponent: CustomerDisplay { pos: root.controller.pos as PosService; controller: root.controller }
    }

    ColumnLayout {
        id: pageColumn
        anchors.left: parent.left
        anchors.top: topStatusRibbon.visible ? topStatusRibbon.bottom : parent.top
        anchors.bottom: parent.bottom
        width: root.posWidth
        spacing: 0
        transform: Translate { y: -root.lift }

        Loader {
            Layout.fillWidth: true
            active: root.editing
            visible: active
            sourceComponent: EditorToolbar {
                controller: root.controller
                editor: root.editor
                pageSurface: pageView.surfaceItem
                onExitRequested: root.requestLeaveEdit()
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            Loader {
                Layout.fillHeight: true
                Layout.preferredWidth: EditorStyle.pagesWidth
                active: root.editing
                visible: active
                sourceComponent: PagePanel {
                    controller: root.controller
                    editor: root.editor
                }
            }

            PageView {
                id: pageView
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: root.editing ? 12 : 0
                // Off while something covers the whole screen: Qt still offers a
                // touch to the tap handlers underneath whatever took it, so the
                // page's buttons were pressed through the kiosk, a sheet or the
                // PIN pad, and the touch that woke the screen saver pressed one
                // (the kiosk's space bar put the order away by touching a table
                // behind it). Under the pop-up keyboard: see TouchGuard.
                enabled: !root.pageCovered
                controller: root.controller
                editor: root.editing ? root.editor : null
                focus: true

                Keys.onPressed: event => {
                    if (root.editing)
                        return
                    // A barcode scanner types its code faster than anyone,
                    // then Enter.
                    const now = Date.now()
                    const burst = now - root.scanLast < 60
                    // A license (it starts with @) is collected whole until the scanner goes quiet
                    // (idScanEnd): its spaces, line breaks (Enter or Ctrl+J / Ctrl+M / Ctrl+^) and the
                    // scanner's pauses around them are part of it (BHDAN's Symbol, 2026-11-13: the space
                    // in "ANSI " and the Ctrl keys used to empty it).
                    const inLicense = root.scanBuffer.startsWith("@") && now - root.scanLast < 400
                    // Shift (capital letters in a license barcode) is part of the burst, not its end.
                    if (event.key === Qt.Key_Shift || event.key === Qt.Key_Control || event.key === Qt.Key_Alt) {
                        if (inLicense) root.scanLast = now
                        return
                    }
                    root.scanLast = now
                    if (inLicense) {
                        const ctrl = (event.modifiers & Qt.ControlModifier) !== 0
                        if (event.text.length === 1 && event.text >= " " && !ctrl)
                            root.scanBuffer += event.text
                        else if (ctrl || event.text.length === 1 || event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                            root.scanBuffer += "\n"
                        idScanEnd.restart()
                        event.accepted = true
                        return
                    }
                    if (event.text.length === 1 && event.text > " ") {
                        root.scanBuffer = burst ? root.scanBuffer + event.text : event.text
                        if (root.scanBuffer.startsWith("@")) idScanEnd.restart()
                    } else if (burst && root.scanBuffer.startsWith("@")
                               && ((event.text.length === 1 && event.text.charCodeAt(0) < 32)
                                   || (event.modifiers & Qt.ControlModifier))) {
                        // A license's line breaks typed as control keys (Ctrl+J, Ctrl+M, Ctrl+^: some
                        // keyboard-mode scanners, BHDAN's Symbol 2026-11-13): a line break, not the end.
                        root.scanBuffer += "\n"
                        idScanEnd.restart()
                        event.accepted = true
                        return
                    } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && burst
                               && root.scanBuffer.startsWith("@")) {
                        // The back of a license: many lines; it's sent whole when the scanner stops.
                        root.scanBuffer += "\n"
                        idScanEnd.restart()
                        event.accepted = true
                        return
                    } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && burst
                               && root.scanBuffer.length >= 4
                               // Item Look Up and Find: quick typing ("padron 1964", Enter) isn't a scan; codes are 8+.
                               && !((root.controller.pageId === "item-lookup" || root.controller.pageId === "find-item")
                                    && root.scanBuffer.length < 8)) {
                        const code = root.scanBuffer
                        root.scanBuffer = ""
                        // Find: a scan's keys went into the search line as they came; take them out again.
                        if (root.controller.pageId === "find-item" && root.controller.pos
                            && String(root.controller.pos.textEntry).endsWith(code))
                            for (let i = 0; i < code.length; ++i)
                                root.controller.pos.textKey("back")
                        if (root.controller.pageId === "admin-menu" || root.controller.pageId === "menu-builder") {
                            root.controller.keep("adminScan", code)
                        } else {
                            root.controller.scanned(code)
                        }
                        event.accepted = true
                        return
                    } else {
                        root.scanBuffer = ""
                    }
                    // Find: letters, digits, a space and Backspace typed on a keyboard go into its search line,
                    // as its on-screen keys do (no touch on the line first), however quickly they're typed
                    // ("padron 1964": its digits went to ring-by-number, owner 2026-11-25). A scan still rings its
                    // item on Enter (8+ keys at scanner speed), and its keys come out of the line again.
                    if (root.controller.pageId === "find-item" && root.controller.pos) {
                        const t = event.text
                        if (t.length === 1 && (t === " " || t.toLowerCase() !== t.toUpperCase() || (t >= "0" && t <= "9"))) {
                            root.controller.pos.textKey(t === " " ? "space" : t)
                            event.accepted = true
                            return
                        }
                        if (event.key === Qt.Key_Backspace && root.controller.pos.textEntry !== "") {
                            root.controller.pos.textKey("back")
                            event.accepted = true
                            return
                        }
                    }
                    // Menu Builder: letters typed on a keyboard (nothing to type into) go to the category whose
                    // name starts with them (owner 2026-11-24). Letters only, so a UPC scan never moves the list;
                    // quick typing counts too (a fast typist's keys can be under the scanner's 60 ms), and a scan
                    // with letters still arrives whole: it was added to scanBuffer above.
                    if (root.controller.pageId === "menu-builder") {
                        const t = event.text
                        if (t.length === 1 && t.toLowerCase() !== t.toUpperCase()) {
                            const before = root.controller.take("builderType")
                            root.controller.keep("builderType", (before ? String(before) : "") + t)
                            event.accepted = true
                            return
                        }
                    }
                    // Item Look Up (Retail: ALPHA LOOK UP, PRICE CHECK): what's typed on a keyboard goes into
                    // its search line without touching the line first: letters, digits, space, Backspace, and
                    // Enter to look it up now (BHDAN 2026-11-15). A scan still arrives whole (lookupScan), and
                    // replaces what its keys typed. However quickly it's typed: a fast typist's digits are
                    // under the scanner's 60 ms ("padron 1964" lost its 1964, owner 2026-11-25).
                    if (root.controller.pageId === "item-lookup") {
                        const t = event.text
                        const key = t.length === 1 && t >= " " && t !== "@" ? t
                                  : event.key === Qt.Key_Backspace ? "\b"
                                  : (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) ? "\n" : ""
                        if (key !== "") {
                            const before = root.controller.take("lookupType")
                            root.controller.keep("lookupType", (before ? String(before) : "") + key)
                            event.accepted = true
                            return
                        }
                    }
                    if (event.key === Qt.Key_Escape && root.controller.numberKey("escape")) {
                        event.accepted = true
                    } else if (event.key === Qt.Key_Escape) {
                        root.controller.goBack()
                        event.accepted = true
                    } else if (event.key === Qt.Key_Home) {
                        root.controller.goHome()
                        event.accepted = true
                    } else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                               && root.controller.numberKey("enter")) {
                        event.accepted = true      // the item with the number typed
                    } else if (event.key === Qt.Key_Backspace && root.controller.numberKey("back")) {
                        event.accepted = true
                    } else if (event.text.length === 1 && event.text >= "0" && event.text <= "9"
                               && root.controller.numberKey(event.text)) {
                        event.accepted = true
                    } else if (event.text !== "" && !burst && root.controller.triggerHotkey(event.text)) {
                        event.accepted = true
                    }
                }
            }

            Loader {
                Layout.fillHeight: true
                Layout.preferredWidth: EditorStyle.panelWidth
                active: root.editing
                visible: active
                sourceComponent: Inspector {
                    controller: root.controller
                    editor: root.editor
                }
            }
        }
    }

    // The page's tap handlers ignore presses on the keyboard (TouchGuard).
    Binding {
        target: TouchGuard
        property: "keyboardTop"
        value: touchKeys.visible ? root.height - touchKeys.height : -1
    }
    Binding {
        target: TouchGuard
        property: "keyboardWindowItem"
        value: root.contentItem
    }

    // The on-screen keyboard: over the screen, above every dialog, and it
    // never takes the focus from the field.
    Popup {
        id: touchKeys
        objectName: "touchKeys"
        parent: Overlay.overlay
        visible: root.touchKeyboard && root.typingIn !== null && !selfOrder.visible
        modal: false
        focus: false
        closePolicy: Popup.NoAutoClose
        z: 1000
        padding: 0
        x: 0
        width: root.posWidth
        height: Math.min(root.height * 0.42, 420)
        y: root.height - height
        background: null
        contentItem: TouchKeyboard {
            id: keyboard
            target: touchKeys.visible ? root.typingIn : null
            onDismissed: pageView.forceActiveFocus()
        }
    }

    // Floating Keyboard Collapse Button at top-right in banner below topStatusRibbon (double-tap hits underlying button)
    Rectangle {
        id: kbTopCollapseBtn
        parent: Overlay.overlay
        visible: touchKeys.visible || kbForwardTimer.running
        z: 1002; width: 78; height: 42; radius: 8
        x: root.posWidth - width - 10
        y: (topStatusRibbon.visible ? topStatusRibbon.height : 0) + 6
        color: kbCollapseTap.pressed ? "#4a7bd8" : "#2a313d"
        border.color: "#90cdf4"; border.width: 1
        opacity: touchKeys.visible ? 0.95 : 0.0
        Text { anchors.centerIn: parent; text: "⌨▾"; color: "white"; font.pixelSize: 22; font.bold: true }
        Timer { id: kbForwardTimer; interval: 260; repeat: false }
        function clickUnderlying(scenePt) {
            for (let it = pageColumn.childAt(scenePt.x, scenePt.y - pageColumn.y); it; it = it.childAt ? it.childAt(it.mapFromScene(scenePt).x, it.mapFromScene(scenePt).y) : null) {
                if (typeof it.clicked === "function") { it.clicked(); return }
            }
        }
        TapHandler {
            id: kbCollapseTap
            onTapped: (eventPoint, button) => {
                if (touchKeys.visible) { keyboard.dismissed(); kbForwardTimer.restart() }
                else { kbForwardTimer.stop(); kbTopCollapseBtn.clickUnderlying(eventPoint.scenePressPosition) }
            }
        }
    }

    // --- keyboard --------------------------------------------------------------
    // Text fields take their own editing keys first (Qt shortcut override), so
    // Delete/arrows in the inspector edit text instead of zones.

    Shortcut {
        // Ctrl+E works on keyboards whose F-keys need Fn (Macs, many laptops).
        sequences: ["F1", "Ctrl+E"]
        // Entering checks the layout.edit permission (a manager must be logged in).
        onActivated: root.editing ? root.requestLeaveEdit() : root.controller.requestEditMode()
    }
    // Android's Back button goes back a page instead of closing the app.
    Shortcut {
        enabled: !root.editing
        sequence: "Back"
        onActivated: root.controller.goBack()
    }
    Shortcut {
        enabled: !root.kiosk
        sequences: [StandardKey.FullScreen, "F11", "Ctrl+Shift+F"]
        onActivated: root.visibility === Window.FullScreen ? root.showNormal() : root.showFullScreen()
    }
    Shortcut { enabled: root.editing; sequences: [StandardKey.Save]; onActivated: root.controller.saveEdits() }
    Shortcut { enabled: root.editing; sequences: [StandardKey.Undo]; onActivated: root.editor.undo() }
    Shortcut { enabled: root.editing; sequences: [StandardKey.Redo, "Ctrl+Y"]; onActivated: root.editor.redo() }
    Shortcut { enabled: root.editing; sequences: [StandardKey.Copy]; onActivated: root.editor.copy() }
    Shortcut { enabled: root.editing; sequences: [StandardKey.Cut]; onActivated: root.editor.cut() }
    Shortcut { enabled: root.editing; sequences: [StandardKey.Paste]; onActivated: root.editor.paste() }
    Shortcut { enabled: root.editing; sequences: [StandardKey.SelectAll]; onActivated: root.editor.selectAll() }
    Shortcut { enabled: root.editing; sequence: "Ctrl+D"; onActivated: root.editor.duplicateSelection() }
    Shortcut { enabled: root.editing; sequences: [StandardKey.Delete, "Backspace"]; onActivated: root.editor.deleteSelection() }
    Shortcut { enabled: root.editing; sequence: "Esc"; onActivated: root.editor.clearSelection() }
    Shortcut { enabled: root.editing; sequence: "Ctrl+]"; onActivated: root.editor.bringToFront() }
    Shortcut { enabled: root.editing; sequence: "Ctrl+["; onActivated: root.editor.sendToBack() }

    // Arrows move by one grid step; Shift+arrows by one unit.
    Shortcut { enabled: root.editing; sequence: "Left"; onActivated: root.editor.nudge(-root.controller.pageGrid, 0) }
    Shortcut { enabled: root.editing; sequence: "Right"; onActivated: root.editor.nudge(root.controller.pageGrid, 0) }
    Shortcut { enabled: root.editing; sequence: "Up"; onActivated: root.editor.nudge(0, -root.controller.pageGrid) }
    Shortcut { enabled: root.editing; sequence: "Down"; onActivated: root.editor.nudge(0, root.controller.pageGrid) }
    Shortcut { enabled: root.editing; sequence: "Shift+Left"; onActivated: root.editor.nudge(-1, 0) }
    Shortcut { enabled: root.editing; sequence: "Shift+Right"; onActivated: root.editor.nudge(1, 0) }
    Shortcut { enabled: root.editing; sequence: "Shift+Up"; onActivated: root.editor.nudge(0, -1) }
    Shortcut { enabled: root.editing; sequence: "Shift+Down"; onActivated: root.editor.nudge(0, 1) }

    // Page Up / Page Down walk through the page list.
    function stepPage(delta) {
        const pages = editor.pages
        const i = pages.findIndex(p => p.id === editor.pageId)
        const next = pages[(i + delta + pages.length) % pages.length]
        if (next) controller.showPage(next.id)
    }
    Shortcut { enabled: root.editing; sequence: "PgUp"; onActivated: root.stepPage(-1) }
    Shortcut { enabled: root.editing; sequence: "PgDown"; onActivated: root.stepPage(1) }

    // --- dialogs and feedback ------------------------------------------------------

    Dialog {
        id: leaveDialog
        title: qsTr("Save your changes?")
        anchors.centerIn: parent
        modal: true
        width: 420
        standardButtons: Dialog.Save | Dialog.Discard | Dialog.Cancel
        onAboutToShow: DialogWords.apply(this)

        Label {
            width: parent.width
            wrapMode: Text.WordWrap
            text: qsTr("You changed pages in this session. Save them before leaving edit mode?")
        }
        onAccepted: root.controller.leaveEditMode(true)
        onDiscarded: {
            root.controller.leaveEditMode(false)
            close()
        }
    }

    // A terminal that lost its server says so until it is back.
    // With the store's standby ready, it takes over by itself shortly; a
    // manager can make it take over now.
    Rectangle {
        id: offline
        readonly property bool standby: !!root.controller.pos && (root.controller.pos as PosService).standbyReady
        visible: !!root.controller.pos && !root.controller.pos.online
        // How long the server has been gone: after a minute, Reboot needs no manager PIN (nothing can check
        // one, and the tablet itself may be what's stuck). Owner 2026-12-14: the store's Pi was off the Wi-Fi.
        property double lostAt: 0
        property bool longGone: false
        onVisibleChanged: { lostAt = visible ? Date.now() : 0; longGone = false }
        Timer {
            interval: 5000; repeat: true; running: offline.visible
            onTriggered: offline.longGone = Date.now() - offline.lostAt >= 60000
        }
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: 12
        width: offlineRow.implicitWidth + 40
        height: offlineRow.implicitHeight + 20
        radius: Math.min(height / 2, 30)
        color: "#e0b83232"
        z: 10
        RowLayout {
            id: offlineRow
            anchors.centerIn: parent
            spacing: 16
            Text {
                color: "white"
                font.pixelSize: 18
                font.bold: true
                text: offline.standby ? qsTr("The main server isn't answering.\nThe standby computer takes over in a few seconds.")
                                      : qsTr("Reconnecting to the server…")
            }
            WidgetKey {
                objectName: "takeOverNow"
                visible: offline.standby
                Layout.preferredWidth: 190
                Layout.preferredHeight: 56
                text: qsTr("Take Over Now")
                fontScale: 0.3
                baseColor: "#343c49"
                onClicked: approvalPad.takingOver = true
            }
        }
    }

    // This screen behind the store (or ahead of it): said, with the update
    // for a manager to get. Not on the kiosk; Later hides it till the next connection.
    Rectangle {
        id: updateStrip
        objectName: "updateStrip"
        readonly property var info: root.controller.pos ? root.controller.pos.updateInfo : ({})
        readonly property bool manager: !!root.controller.pos && root.controller.pos.loggedIn && root.controller.pos.can("manager")
        property bool later: false
        // A new update on the store's computer brings the strip back even after Later (HCA 2026-11-14:
        // ViewTouch restarted too quickly for the tablets to count it as a new connection).
        readonly property string offered: (info.update ? info.update.name ?? "" : "") + "/" + (info.storeBuild ?? "")
        onOfferedChanged: later = false
        Connections {
            target: root.controller.pos
            function onOnlineChanged() { updateStrip.later = false }
        }
        // A tablet set up for ViewTouch (info.silent: it installs asking no one, Updater.kt): the
        // update comes by itself, and goes in once nobody has been signed in for two looks in a row
        // (and no guest is ordering), so no order is ever cut off. ViewTouch closes, Android puts the
        // new one in and opens it again. Tried once per file: still here after that, it didn't take,
        // and a manager's Install is back. (docs/TABLET_AUTO_UPDATE.md)
        property string installTried: ""
        readonly property bool installing: !!info.ready && installTried === info.ready
        Timer {
            objectName: "autoUpdate"
            interval: 15000
            repeat: true
            // Runs on every Android screen so it can say what it's doing (Manager > Network shows it);
            // it only fetches and installs where it may (info.silent) and there is one (info.update).
            running: Qt.platform.os === "android" && !!root.controller.pos && root.controller.pos.online
            triggeredOnStart: true
            property int idle: 0
            onTriggered: {
                const pos = root.controller.pos
                const i = updateStrip.info
                idle = (!pos.loggedIn && !selfOrder.visible) ? idle + 1 : 0
                let state = ""
                if (!i.silent)
                    state = qsTr("updates only by a manager (not set up to install by itself)")
                else if (!i.behind || !i.update)
                    state = qsTr("up to date")
                else if (i.autoWhy)
                    state = qsTr("can't get the update by itself: %1").arg(i.autoWhy)
                else if (!i.ready) {
                    if (i.downloading === undefined)
                        pos.autoUpdate()
                    state = i.downloading !== undefined ? qsTr("getting the update, %1%").arg(i.downloading)
                                                        : qsTr("asking for the update")
                } else if (updateStrip.installTried === i.ready)
                    state = qsTr("tried to install %1; still running the old one").arg(i.ready.split("/").pop())
                else if (idle >= 2) {
                    updateStrip.installTried = i.ready
                    state = qsTr("installing the update")
                    pos.reportUpdateState(state)
                    pos.getUpdate()   // here already: installs it
                    return
                } else
                    state = pos.loggedIn ? qsTr("update here; waiting for nobody signed in (%1 is)").arg(pos.userName || qsTr("someone"))
                                         : selfOrder.visible ? qsTr("update here; waiting (guest ordering)")
                                                             : qsTr("update here; installing in a moment")
                pos.reportUpdateState(state)
            }
        }
        visible: !later && (info.behind === true || info.ahead === true) && !selfOrder.visible && !root.pageCovered
        anchors.bottom: parent.bottom
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottomMargin: 12
        width: Math.min(parent.width - 24, updateRow.implicitWidth + 32)
        height: updateRow.implicitHeight + 16
        radius: 10
        color: "#e0302a14"
        border.color: "#f5b940"
        border.width: 2
        z: 9
        RowLayout {
            id: updateRow
            anchors.centerIn: parent
            spacing: 12
            Text {
                Layout.maximumWidth: root.width * 0.55
                wrapMode: Text.WordWrap
                color: "white"
                font.pixelSize: 16
                text: {
                    const i = updateStrip.info
                    if (i.ahead)
                        return qsTr("This screen is newer than the store's computer (%1). Update the store's computer.").arg(i.storeText ?? "")
                    if (updateStrip.installing)
                        return qsTr("Putting in the update: ViewTouch starts again in a moment.")
                    if (i.ready && i.silent)
                        return qsTr("The update is here. It goes in by itself once nobody is signed in.")
                    if (i.ready)
                        return qsTr("The update is here: %1").arg(i.ready)
                    if (i.downloading !== undefined && i.waiting)
                        return qsTr("Getting the update… %1% (cut off: going on by itself in a moment)").arg(i.downloading)
                    if (i.downloading !== undefined)
                        return qsTr("Getting the update… %1%").arg(i.downloading)
                    return qsTr("This screen runs an older ViewTouch (%1) than the store (%2).").arg(i.text ?? "").arg(i.storeText ?? "")
                         + (i.update ? (i.silent ? " " + qsTr("It updates itself once nobody is signed in.")
                                                 : updateStrip.manager ? "" : " " + qsTr("A manager can update it here."))
                                     : " " + qsTr("Put the new version on the store's computer (Manager → Network)."))
                }
            }
            WidgetKey {
                objectName: "updateNow"
                visible: !!updateStrip.info.behind && !!updateStrip.info.update && updateStrip.manager
                         && updateStrip.info.downloading === undefined && (!updateStrip.info.ready || Qt.platform.os === "android")
                Layout.preferredWidth: 170
                Layout.preferredHeight: 48
                text: updateStrip.info.ready ? qsTr("Install") : qsTr("Update Now")
                fontScale: 0.3
                baseColor: "#1f6f3a"
                onClicked: root.controller.pos.getUpdate()
            }
            WidgetKey {
                Layout.preferredWidth: 110
                Layout.preferredHeight: 48
                text: qsTr("Later")
                fontScale: 0.3
                baseColor: "#343c49"
                onClicked: updateStrip.later = true
            }
        }
    }

    // The guest's allergies (Check Options -> Allergy...): touch each one.
    Rectangle {
        id: allergySheet
        objectName: "allergySheet"
        property bool open: false
        readonly property var chosen: root.controller.pos && root.controller.pos.hasCheck
                                      ? (root.controller.pos.check.allergies ?? []) : []
        readonly property real u: Math.max(14, Math.min(root.width, root.height) / 30)
        anchors.fill: parent
        z: 74
        visible: open && !!root.controller.pos && root.controller.pos.hasCheck
        color: Qt.rgba(0.04, 0.05, 0.07, 0.92)
        Connections {
            target: root.controller
            function onWidgetCommand(name, args) { if (name === "allergies") allergySheet.open = true }
        }
        MouseArea { anchors.fill: parent }
        Column {
            anchors.centerIn: parent
            width: Math.min(parent.width - 2 * allergySheet.u, 46 * allergySheet.u)
            spacing: allergySheet.u
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: qsTr("What is the guest allergic to?")
                color: "white"
                font.pixelSize: 1.6 * allergySheet.u
                font.bold: true
            }
            Grid {
                anchors.horizontalCenter: parent.horizontalCenter
                columns: 3
                spacing: allergySheet.u / 2
                Repeater {
                    model: root.controller.pos ? root.controller.pos.allergenList() : []
                    delegate: WidgetKey {
                        required property var modelData
                        readonly property bool on: allergySheet.chosen.includes(modelData.id)
                        objectName: "allergy-" + modelData.id
                        width: 14 * allergySheet.u
                        height: 4 * allergySheet.u
                        text: (on ? "✓ " : "") + modelData.name
                        fontScale: 0.3
                        baseColor: on ? "#c62828" : "#343c49"
                        onClicked: {
                            const list = allergySheet.chosen.slice()
                            const at = list.indexOf(modelData.id)
                            if (at >= 0) list.splice(at, 1); else list.push(modelData.id)
                            root.controller.pos.setAllergies(list)
                        }
                    }
                }
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: qsTr("The kitchen sees it on the ticket and the kitchen screen, and items with it are marked in red. For anything else, add a note.")
                color: "#c8ced8"
                font.pixelSize: 0.9 * allergySheet.u
            }
            WidgetKey {
                objectName: "allergyDone"
                anchors.horizontalCenter: parent.horizontalCenter
                width: 16 * allergySheet.u
                height: 4 * allergySheet.u
                text: qsTr("Done")
                fontScale: 0.3
                baseColor: "#1f6f3a"
                onClicked: allergySheet.open = false
            }
        }
    }

    // A coupon's code (Pay -> Coupon…): typed, or scanned (a scanner types
    // it and presses Enter). The ones on the check, to take off.
    Rectangle {
        id: couponSheet
        objectName: "couponSheet"
        property bool open: false
        readonly property var coupons: root.controller.pos && root.controller.pos.hasCheck
                                       ? (root.controller.pos.check.coupons ?? []) : []
        readonly property real u: Math.max(14, Math.min(root.width, root.height) / 30)
        function apply() {
            if (couponCode.text.trim() === "")
                return
            root.controller.pos.applyCoupon(couponCode.text)
            couponCode.text = ""
        }
        anchors.fill: parent
        z: 74
        visible: open && !!root.controller.pos && root.controller.pos.hasCheck
        color: Qt.rgba(0.04, 0.05, 0.07, 0.92)
        onVisibleChanged: if (visible) couponCode.forceActiveFocus()
        Connections {
            target: root.controller
            function onWidgetCommand(name, args) { if (name === "coupon") couponSheet.open = true }
        }
        MouseArea { anchors.fill: parent }
        Column {
            anchors.horizontalCenter: parent.horizontalCenter
            y: Math.max(couponSheet.u, parent.height * 0.06)
            width: Math.min(parent.width - 2 * couponSheet.u, 34 * couponSheet.u)
            spacing: couponSheet.u * 0.8
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: qsTr("Type or scan the coupon")
                color: "white"
                font.pixelSize: 1.6 * couponSheet.u
                font.bold: true
            }
            RowLayout {
                width: parent.width
                spacing: couponSheet.u / 2
                TextField {
                    id: couponCode
                    objectName: "couponCode"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 3.4 * couponSheet.u
                    font.pixelSize: 1.4 * couponSheet.u
                    font.capitalization: Font.AllUppercase
                    inputMethodHints: Qt.ImhUppercaseOnly | Qt.ImhNoPredictiveText
                    placeholderText: qsTr("Code")
                    onAccepted: couponSheet.apply()
                }
                WidgetKey {
                    objectName: "couponApply"
                    Layout.preferredWidth: 9 * couponSheet.u
                    Layout.preferredHeight: 3.4 * couponSheet.u
                    text: qsTr("Apply")
                    fontScale: 0.3
                    baseColor: "#2f6fd6"
                    onClicked: couponSheet.apply()
                }
            }
            Repeater {
                model: couponSheet.coupons
                delegate: RowLayout {
                    required property var modelData
                    width: parent.width
                    spacing: couponSheet.u / 2
                    Text {
                        Layout.fillWidth: true
                        text: modelData.name + "  ·  " + (modelData.working ? qsTr("%1 off").arg(modelData.off)
                                                                            : qsTr("takes nothing off now"))
                        color: modelData.working ? "#7ee2a8" : "#f5b940"
                        font.pixelSize: 1.1 * couponSheet.u
                        wrapMode: Text.WordWrap
                    }
                    WidgetKey {
                        objectName: "couponRemove-" + modelData.id
                        Layout.preferredWidth: 9 * couponSheet.u
                        Layout.preferredHeight: 2.8 * couponSheet.u
                        text: qsTr("Remove")
                        fontScale: 0.3
                        baseColor: "#5a2a2a"
                        onClicked: root.controller.pos.removeCoupon(modelData.id)
                    }
                }
            }
            WidgetKey {
                objectName: "couponDone"
                anchors.horizontalCenter: parent.horizontalCenter
                width: 14 * couponSheet.u
                height: 3.4 * couponSheet.u
                text: qsTr("Done")
                fontScale: 0.3
                baseColor: "#1f6f3a"
                onClicked: { couponSheet.open = false; couponCode.text = ""; pageView.forceActiveFocus() }
            }
        }
    }

    // A bar tab's card on file (Pay -> Card on File…): hold one; charge it
    // for the tab with a tip; or let it go.
    Rectangle {
        id: holdSheet
        objectName: "holdSheet"
        property bool open: false
        readonly property var check: root.controller.pos && root.controller.pos.hasCheck ? root.controller.pos.check : ({})
        readonly property var hold: check.hold ?? ({})
        readonly property bool held: !!hold.card
        readonly property var totals: root.controller.pos ? root.controller.pos.totals : ({})
        readonly property real u: Math.max(14, Math.min(root.width, root.height) / 30)
        function charge(percent, cents) {
            root.controller.pos.chargeHold(percent, cents)
            holdSheet.open = false
        }
        anchors.fill: parent
        z: 74
        visible: open && !!root.controller.pos && root.controller.pos.hasCheck
        color: Qt.rgba(0.04, 0.05, 0.07, 0.92)
        Connections {
            target: root.controller
            function onWidgetCommand(name, args) { if (name === "cardOnFile") holdSheet.open = true }
        }
        MouseArea { anchors.fill: parent }
        Column {
            anchors.horizontalCenter: parent.horizontalCenter
            y: Math.max(holdSheet.u, parent.height * 0.05)
            width: Math.min(parent.width - 2 * holdSheet.u, 36 * holdSheet.u)
            spacing: holdSheet.u * 0.7
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: holdSheet.held ? holdSheet.hold.card : qsTr("Hold the guest's card")
                color: "white"
                font.pixelSize: 1.6 * holdSheet.u
                font.bold: true
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: holdSheet.held
                      ? qsTr("%1 set aside since %2, not charged. Owed now: %3.").arg(holdSheet.hold.amount)
                            .arg(holdSheet.hold.since).arg(holdSheet.totals.balance ?? "")
                      : holdSheet.check.tabHold
                        ? qsTr("The bank sets %1 aside on the card; nothing is charged. When the tab closes, the card is charged for the tab and the tip.").arg(holdSheet.check.tabHold)
                        : qsTr("Holding cards is off (Manager -> Store Settings).")
                color: "#c8ced8"
                font.pixelSize: 1.0 * holdSheet.u
            }
            WidgetKey {
                objectName: "holdStart"
                visible: !holdSheet.held && !!holdSheet.check.tabHold
                width: parent.width
                height: 3.6 * holdSheet.u
                text: qsTr("Hold Card")
                fontScale: 0.3
                baseColor: "#2f6fd6"
                onClicked: { holdSheet.open = false; root.controller.command("holdCard") }
            }
            Text {
                visible: holdSheet.held
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Charge it, with a tip of")
                color: "white"
                font.pixelSize: 1.1 * holdSheet.u
            }
            Row {
                visible: holdSheet.held
                width: parent.width
                spacing: holdSheet.u / 2
                Repeater {
                    model: [0, 15, 18, 20]
                    delegate: WidgetKey {
                        required property int modelData
                        objectName: "holdTip-" + modelData
                        width: (parent.width - 3 * parent.spacing) / 4
                        height: 3.6 * holdSheet.u
                        text: modelData === 0 ? qsTr("No Tip") : modelData + "%"
                        fontScale: 0.3
                        baseColor: "#1f6f3a"
                        onClicked: holdSheet.charge(modelData * 100, 0)
                    }
                }
            }
            RowLayout {
                visible: holdSheet.held
                width: parent.width
                spacing: holdSheet.u / 2
                TextField {
                    id: holdTip
                    objectName: "holdTipAmount"
                    Layout.fillWidth: true
                    Layout.preferredHeight: 3.2 * holdSheet.u
                    font.pixelSize: 1.2 * holdSheet.u
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    placeholderText: qsTr("Tip amount, e.g. 8.00")
                }
                WidgetKey {
                    objectName: "holdTipCharge"
                    Layout.preferredWidth: 14 * holdSheet.u
                    Layout.preferredHeight: 3.2 * holdSheet.u
                    text: qsTr("Charge with This Tip")
                    fontScale: 0.28
                    baseColor: "#1f6f3a"
                    enabled: holdTip.text.trim() !== "" && !isNaN(Number(holdTip.text.replace(",", ".")))
                    onClicked: {
                        const cents = Math.round(Number(holdTip.text.replace(",", ".")) * 100)
                        holdTip.text = ""
                        holdSheet.charge(0, cents)
                    }
                }
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: holdSheet.u / 2
                WidgetKey {
                    objectName: "holdRelease"
                    visible: holdSheet.held
                    width: 16 * holdSheet.u
                    height: 3.2 * holdSheet.u
                    text: qsTr("Let the Card Go")
                    fontScale: 0.28
                    baseColor: "#5a2a2a"
                    onClicked: { root.controller.pos.releaseHold(); holdSheet.open = false }
                }
                WidgetKey {
                    objectName: "holdClose"
                    width: 12 * holdSheet.u
                    height: 3.2 * holdSheet.u
                    text: qsTr("Close")
                    fontScale: 0.28
                    baseColor: "#343c49"
                    onClicked: { holdSheet.open = false; holdTip.text = ""; pageView.forceActiveFocus() }
                }
            }
        }
    }

    // A card taken offline that the bank declined once sent: managers see it
    // until they've dealt with it (OK).
    Column {
        id: cardAlerts
        objectName: "cardAlerts"
        readonly property var alerts: root.controller.pos ? root.controller.pos.cardAlerts : []
        visible: alerts.length > 0 && !selfOrder.visible && !root.pageCovered
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.topMargin: 76
        spacing: 6
        z: 9
        Repeater {
            model: cardAlerts.alerts
            delegate: Rectangle {
                required property var modelData
                width: Math.min(root.width - 24, alertRow.implicitWidth + 28)
                height: alertRow.implicitHeight + 14
                radius: 10
                color: "#e0b83232"
                RowLayout {
                    id: alertRow
                    anchors.centerIn: parent
                    spacing: 12
                    Text {
                        Layout.maximumWidth: root.width * 0.6
                        wrapMode: Text.WordWrap
                        color: "white"
                        font.pixelSize: 16
                        font.bold: true
                        text: modelData.text
                    }
                    WidgetKey {
                        Layout.preferredWidth: 90
                        Layout.preferredHeight: 44
                        text: qsTr("OK")
                        fontScale: 0.3
                        baseColor: "#343c49"
                        onClicked: root.controller.pos.seeCardAlert(modelData.ref)
                    }
                }
            }
        }
    }

    // A printer that needs someone (out of paper, cover open, not answering):
    // on every staff screen until it's fixed. Not on the kiosk (guests).
    Column {
        id: printerAlerts
        objectName: "printerAlerts"
        readonly property var alerts: root.controller.pos ? (root.controller.pos as PosService).printerAlerts : []
        visible: alerts.length > 0 && !selfOrder.visible
        anchors.top: parent.top
        anchors.topMargin: offline.visible ? offline.height + 20 : 12
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: 6
        z: 11
        Repeater {
            model: printerAlerts.alerts
            delegate: Rectangle {
                required property var modelData
                anchors.horizontalCenter: parent.horizontalCenter
                // A USB printer that stopped taking tickets: Reprint sends them again once it's fixed.
                readonly property int keyRoom: modelData.reprint ? reprintKey.width + 16 : 0
                width: Math.min(alertText.implicitWidth + 64 + keyRoom, root.width - 32)
                height: Math.max(alertText.implicitHeight + 18, modelData.reprint ? 56 : 0)
                radius: Math.min(height / 2, 24)
                color: modelData.urgent ? "#e8b83232" : "#e8a86a12"
                WidgetKey {
                    id: reprintKey
                    objectName: "printerReprint-" + parent.modelData.id
                    visible: parent.modelData.reprint === true
                    anchors.right: parent.right
                    anchors.rightMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    width: 110
                    height: 42
                    text: qsTr("Reprint")
                    fontScale: 0.3
                    baseColor: "#343c49"
                    onClicked: root.controller.pos.reprintHeld(parent.modelData.id)
                }
                Text {
                    id: alertText
                    objectName: "printerAlert-" + parent.modelData.id
                    anchors.centerIn: parent
                    anchors.horizontalCenterOffset: -parent.keyRoom / 2
                    width: Math.min(implicitWidth, root.width - 80 - parent.keyRoom)
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                    text: "🖨  " + parent.modelData.text
                    color: "white"
                    font.pixelSize: 18
                    font.bold: true
                }
            }
        }
    }

    // Not now at Open the store: price book and office work go on, and every page says the day isn't started
    // until the drawer is counted (owner 2026-12-24). Touch it to count; a screen without a drawer only says so.
    Rectangle {
        id: dayNotStarted
        objectName: "dayNotStarted"
        readonly property var pos: root.controller.pos as PosService
        readonly property string what: pos && pos.drawer && pos.drawer.opening ? (pos.drawer.opening.notStarted ?? "") : ""
        visible: what !== "" && !root.editing && !selfOrder.visible
        anchors.top: printerAlerts.visible ? printerAlerts.bottom : parent.top
        anchors.topMargin: printerAlerts.visible ? 6 : offline.visible ? offline.height + 20 : 4
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(notStartedText.implicitWidth + 40, root.width - 24)
        height: notStartedText.implicitHeight + 18
        radius: 12
        color: "#f0b83232"
        z: 11
        Text {
            id: notStartedText
            anchors.centerIn: parent
            width: Math.min(implicitWidth, root.width - 64)
            wrapMode: Text.WordWrap
            horizontalAlignment: Text.AlignHCenter
            text: dayNotStarted.what === "bank" ? qsTr("DAY NOT STARTED: touch here to count the drawer")
                                                : qsTr("DAY NOT STARTED: the register's drawer isn't counted")
            color: "white"
            font.pixelSize: 17
            font.bold: true
        }
        MouseArea {
            anchors.fill: parent
            enabled: dayNotStarted.what === "bank"
            onClicked: dayNotStarted.pos.openDrawerSession()
        }
    }

    // Practice (training): everyone can see nothing here is real.
    Rectangle {
        visible: !root.editing && root.controller.pos !== null && (root.controller.pos as PosService).training
        anchors.top: parent.top
        anchors.horizontalCenter: parent.horizontalCenter
        width: practiceText.implicitWidth + 40
        height: practiceText.implicitHeight + 10
        radius: 6
        color: "#f5b940"
        z: 50
        Text {
            id: practiceText
            anchors.centerIn: parent
            text: qsTr("PRACTICE - nothing here is a real sale")
            font.bold: true
            font.pixelSize: 16
            color: "#1b1b1b"
        }
    }

    // Messages from other screens, across the top.
    MessageBanner {
        anchors.top: parent.top
        anchors.left: parent.left
        width: root.posWidth
        z: 55
        pos: root.controller.pos as PosService
        kitchenScreen: root.controller.pageKind === "kitchen"
    }

    // A manager's PIN for something this person may not do on their own.
    // A self-order kiosk: guests order on their own; nothing else shows.
    SelfOrder {
        id: selfOrder
        objectName: "selfOrder"
        anchors.fill: parent
        z: 55
        visible: !root.editing && root.controller.pos !== null && ((root.controller.pos as PosService).selfOrder.on ?? false)
        pos: root.controller.pos as PosService
        onManagerExit: approvalPad.leavingKiosk = true
    }

    // Terminal Name in top-left of Login screen (same 28pt/1080 scale as Date & Time clock, in yellow)
    Text {
        id: loginTerminalNameBadge
        objectName: "loginTerminalNameBadge"
        readonly property string termName: root.controller.pos !== null ? ((root.controller.pos as PosService).terminalName ?? "") : ""
        visible: !root.editing && root.controller.pageKind === "login" && termName !== ""
        z: 50
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.leftMargin: Math.round(root.width * 0.02)
        anchors.topMargin: Math.round(root.height * 0.035)
        text: termName
        color: "#ffd60a"
        font.pixelSize: Math.max(16, Math.round(root.height * (28 / 1080)))
        font.bold: true
    }

    // Android Tablet Only: Manager-PIN Reboot button + 10s Timeout Modal on the Login screen
    WidgetKey {
        id: androidLoginRebootBtn
        objectName: "androidLoginRebootBtn"
        visible: Qt.platform.os === "android" && !root.editing && root.controller.pageKind === "login"
        z: 50
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.rightMargin: Math.round(root.width * 0.02)
        anchors.bottomMargin: Math.round(root.height * 0.065)
        width: Math.round(root.width * 0.13)
        height: Math.round(root.height * 0.105)
        text: qsTr("Reboot")
        baseColor: "#8a2c2c"
        fontScale: 0.32
        onClicked: rebootPinModal.openPrompt()
    }

    Rectangle {
        id: rebootPinModal
        objectName: "rebootPinModal"
        anchors.fill: parent
        z: 85
        visible: false
        color: "#b805080e"
        property string enteredPin: ""
        property int secondsLeft: 10

        readonly property bool noServer: offline.visible && offline.longGone
        function openPrompt() {
            enteredPin = ""; secondsLeft = noServer ? 20 : 10; visible = true; rebootTimeoutTimer.restart()
        }
        function closePrompt() {
            rebootTimeoutTimer.stop(); enteredPin = ""; visible = false
        }
        function pressDigit(d) {
            if (enteredPin.length < 8) enteredPin += d
            secondsLeft = 10
        }

        Timer {
            id: rebootTimeoutTimer
            interval: 1000; repeat: true
            onTriggered: {
                rebootPinModal.secondsLeft -= 1
                if (rebootPinModal.secondsLeft <= 0) rebootPinModal.closePrompt()
            }
        }

        MouseArea { anchors.fill: parent; onClicked: rebootPinModal.closePrompt() }

        Rectangle {
            width: Math.min(420, Math.round(root.width * 0.42))
            height: Math.min(500, Math.round(root.height * 0.78))
            anchors.centerIn: parent
            radius: 12; color: "#18202c"; border.color: "#3a4b63"; border.width: 2
            MouseArea { anchors.fill: parent }

            Column {
                anchors.fill: parent; anchors.margins: 18; spacing: 12
                Text {
                    width: parent.width; horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    text: rebootPinModal.noServer
                          ? qsTr("No server for a minute: touch Reboot Now (no PIN needed) (%1s)").arg(rebootPinModal.secondsLeft)
                          : qsTr("Manager PIN Required to Reboot (%1s)").arg(rebootPinModal.secondsLeft)
                    color: "#f0f4f8"; font.pixelSize: 20; font.bold: true
                }
                Rectangle {
                    width: parent.width; height: 52; radius: 8; color: "#0d121a"; border.color: "#2e3d52"
                    Text {
                        anchors.centerIn: parent
                        text: rebootPinModal.enteredPin.length > 0 ? "•".repeat(rebootPinModal.enteredPin.length) : qsTr("Enter Manager PIN")
                        color: rebootPinModal.enteredPin.length > 0 ? "#ffffff" : "#6c7d93"
                        font.pixelSize: 26; font.bold: true
                    }
                }
                Grid {
                    anchors.horizontalCenter: parent.horizontalCenter; columns: 3; spacing: 10
                    Repeater {
                        model: ["1","2","3","4","5","6","7","8","9","Clear","0","⌫"]
                        WidgetKey {
                            width: 108; height: 62; text: modelData
                            baseColor: modelData === "Clear" ? "#5a3535" : "#253244"; fontScale: 0.38
                            onClicked: {
                                if (modelData === "Clear") { rebootPinModal.enteredPin = ""; rebootPinModal.secondsLeft = 10 }
                                else if (modelData === "⌫") { rebootPinModal.enteredPin = rebootPinModal.enteredPin.slice(0, -1); rebootPinModal.secondsLeft = 10 }
                                else rebootPinModal.pressDigit(modelData)
                            }
                        }
                    }
                }
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter; spacing: 14
                    WidgetKey {
                        width: 160; height: 54; text: qsTr("Cancel"); baseColor: "#374252"; fontScale: 0.36
                        onClicked: rebootPinModal.closePrompt()
                    }
                    WidgetKey {
                        width: 160; height: 54; text: qsTr("Reboot Now"); baseColor: "#8a2c2c"; fontScale: 0.36
                        onClicked: {
                            const p = rebootPinModal.enteredPin
                            const noServer = rebootPinModal.noServer
                            rebootPinModal.closePrompt()
                            root.controller.command("rebootApp", ({ pin: p, noServer: noServer }))
                        }
                    }
                }
            }
        }
    }

    Connections {
        target: root.controller
        function onAsleepChanged() {
            root.controller.command("setAutoBrightness", ({ value: root.controller.asleep ? 40 : 255 }))
        }
        Component.onCompleted: {
            root.controller.command("setAutoBrightness", ({ value: root.controller.asleep ? 40 : 255 }))
        }
    }
    // Top Status Ribbon: configurable in Manager -> Settings, hidden on Touch to Wake
    Rectangle {
        id: topStatusRibbon
        objectName: "topStatusRibbon"
        anchors.top: parent.top; anchors.left: parent.left; anchors.right: parent.right
        height: Math.max(22, Math.round(root.height * 0.026))
        z: 85
        readonly property var posObj: root.controller ? root.controller.pos : null
        readonly property bool ribbonEnabled: posObj ? Boolean(posObj.topRibbonEnabled) : true
        readonly property bool showTime: posObj ? Boolean(posObj.topRibbonShowTime) : true
        readonly property bool showBattery: (Qt.platform.os === "android") && (posObj ? Boolean(posObj.topRibbonShowBattery) : true)
        readonly property bool showWifi: posObj ? Boolean(posObj.topRibbonShowWifi) : true
        readonly property bool showCustomerCount: posObj ? Boolean(posObj.topRibbonShowCustomerCount) : true
        readonly property bool showWeather: posObj ? Boolean(posObj.topRibbonShowWeather) : true
        readonly property string zipCode: posObj && posObj.storeZip ? String(posObj.storeZip).trim() : "06810"
        property string weatherText: "⛅ --°F"
        property string lastZip: ""
        property double lastWeatherFetch: 0
        onZipCodeChanged: { lastWeatherFetch = 0; fetchWeather() }
        function fetchWeather() {
            var z = (zipCode.match(/\b\d{5}\b/) || ["06810"])[0], now = Date.now()
            if (z === lastZip && now - lastWeatherFetch < 600000 && weatherText !== "⛅ --°F") return
            lastZip = z; lastWeatherFetch = now
            var g = new XMLHttpRequest(); g.open("GET", "https://api.zippopotam.us/us/" + z)
            g.onreadystatechange = function() {
                if (g.readyState !== XMLHttpRequest.DONE) return
                var lat = "41.3948", lon = "-73.4540"
                if (g.status === 200) { try { var pl = JSON.parse(g.responseText).places[0]; lat = pl.latitude; lon = pl.longitude } catch(e) {} }
                var w = new XMLHttpRequest(); w.open("GET", "https://api.open-meteo.com/v1/forecast?latitude=" + lat + "&longitude=" + lon + "&current=temperature_2m,weather_code&temperature_unit=fahrenheit")
                w.onreadystatechange = function() {
                    if (w.readyState === XMLHttpRequest.DONE && w.status === 200) {
                        try { var c = JSON.parse(w.responseText).current, k = c.weather_code, s = k===0?"☀️ Clear":k<=2?"⛅ Partly Cloudy":k===3?"☁️ Overcast":k<=48?"🌫️ Fog":k<=57?"🌦️ Drizzle":k<=67?"🌧️ Rain":k<=77?"❄️ Snow":k<=82?"🌧️ Showers":"⛈️ Storm"; topStatusRibbon.weatherText = s.split(" ")[0] + " " + Math.round(c.temperature_2m) + "°F " + s.split(" ").slice(1).join(" ") } catch(e) {}
                    }
                }; w.send()
            }; g.send()
        }
        // Today's customers from the server (every screen, anyone signed in; closedChecks is a manager's list, and on
        // a tablet only sent while shown: BHDAN 1 showed 0, owner 2026-11-30).
        readonly property int customerCount: posObj ? (posObj.customerCount ?? 0) : 0
        visible: !root.controller.asleep && ribbonEnabled && (showTime || showWeather || showBattery || showWifi || showCustomerCount)
        color: "#e611161d"
        property string currentTimeText: Qt.formatDateTime(new Date(), "ddd MMM d  h:mm AP")
        Timer {
            interval: 10000; running: topStatusRibbon.visible; repeat: true; triggeredOnStart: true
            onTriggered: {
                topStatusRibbon.currentTimeText = Qt.formatDateTime(new Date(), "ddd MMM d  h:mm AP")
                if (root.controller) root.controller.pollSysStatus()
                topStatusRibbon.fetchWeather()
            }
        }
        Rectangle { anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; height: 1; color: "#2e3846" }
        Row {
            anchors.left: parent.left; anchors.leftMargin: Math.round(root.width * 0.012)
            anchors.verticalCenter: parent.verticalCenter; spacing: Math.round(root.width * 0.018)
            Text {
                visible: topStatusRibbon.showTime; anchors.verticalCenter: parent.verticalCenter
                text: "🕒 " + topStatusRibbon.currentTimeText; color: "#f2f4f7"
                font.pixelSize: Math.round(topStatusRibbon.height * 0.54); font.bold: true
            }
            Rectangle {
                visible: topStatusRibbon.showTime && (topStatusRibbon.showWeather || topStatusRibbon.showBattery || topStatusRibbon.showWifi || topStatusRibbon.showCustomerCount)
                width: 1; height: Math.round(topStatusRibbon.height * 0.55); anchors.verticalCenter: parent.verticalCenter; color: "#394454"
            }
            Text {
                visible: topStatusRibbon.showWeather; anchors.verticalCenter: parent.verticalCenter
                text: topStatusRibbon.weatherText; color: "#fde047"
                font.pixelSize: Math.round(topStatusRibbon.height * 0.54); font.bold: true
            }
            Rectangle {
                visible: topStatusRibbon.showWeather && (topStatusRibbon.showBattery || topStatusRibbon.showWifi || topStatusRibbon.showCustomerCount)
                width: 1; height: Math.round(topStatusRibbon.height * 0.55); anchors.verticalCenter: parent.verticalCenter; color: "#394454"
            }
            Text {
                visible: topStatusRibbon.showBattery; anchors.verticalCenter: parent.verticalCenter
                readonly property int lvl: root.controller ? root.controller.batteryLevel : -1
                readonly property bool chg: root.controller ? root.controller.batteryCharging : false
                text: (chg ? "⚡ " : "🔋 ") + (lvl >= 0 ? (lvl + "%") : "--%")
                color: chg ? "#4ade80" : (lvl <= 20 ? "#ff6b6b" : (lvl <= 40 ? "#f5b940" : "#f2f4f7"))
                font.pixelSize: Math.round(topStatusRibbon.height * 0.54); font.bold: true
            }
            Rectangle {
                visible: topStatusRibbon.showBattery && (topStatusRibbon.showWifi || topStatusRibbon.showCustomerCount)
                width: 1; height: Math.round(topStatusRibbon.height * 0.55); anchors.verticalCenter: parent.verticalCenter; color: "#394454"
            }
            Text {
                visible: topStatusRibbon.showWifi; anchors.verticalCenter: parent.verticalCenter
                readonly property int wifi: root.controller ? root.controller.wifiStrength : 100
                text: "📶 Wi-Fi " + wifi + "%"
                color: wifi <= 25 ? "#ff6b6b" : (wifi <= 50 ? "#f5b940" : "#7ec8ff")
                font.pixelSize: Math.round(topStatusRibbon.height * 0.54); font.bold: true
            }
            Rectangle {
                visible: topStatusRibbon.showWifi && topStatusRibbon.showCustomerCount
                width: 1; height: Math.round(topStatusRibbon.height * 0.55); anchors.verticalCenter: parent.verticalCenter; color: "#394454"
            }
            Text {
                visible: topStatusRibbon.showCustomerCount; anchors.verticalCenter: parent.verticalCenter
                text: "👥 " + qsTr("Customer Count: ") + topStatusRibbon.customerCount; color: "#4ade80"
                font.pixelSize: Math.round(topStatusRibbon.height * 0.54); font.bold: true
            }
        }
    }

    // Screen saver: dimmed after no touches; the first touch only wakes it.
    Rectangle {
        id: screenSaver
        objectName: "screenSaver"
        anchors.fill: parent
        z: 90
        visible: root.controller.asleep
        color: "#f2050608"
        Column {
            anchors.centerIn: parent
            spacing: 12
            opacity: 0.55
            // The store's logo (Store Settings), when there is one.
            Image {
                id: screenSaverLogo
                objectName: "screenSaverLogo"
                readonly property var pos: root.controller.pos
                anchors.horizontalCenter: parent.horizontalCenter
                visible: status === Image.Ready
                // The logo from Store Settings, the same picture the login page shows (it follows a change
                // there, on tablets too); if that can't be loaded: on a tablet the copy in its app folder,
                // then the one built into the app (assets/images/store-logo.png), when there is one.
                readonly property url builtIn: "qrc:/images/store-logo.png"
                readonly property url tabletCopy: Qt.platform.os === "android" ? "file:///sdcard/Android/data/org.viewtouch.pos/files/logo.png" : ""
                readonly property url wanted: pos ? (pos.imageRevision < 0 ? "" : pos.imageUrl("logo:")) : ""
                function fallback(from) {
                    if (from.toString() === wanted.toString() && tabletCopy.toString() !== "") return tabletCopy
                    return builtIn
                }
                source: wanted.toString() !== "" ? wanted : fallback(wanted)
                onWantedChanged: source = wanted.toString() !== "" ? wanted : fallback(wanted)
                onStatusChanged: if (status === Image.Error && source !== builtIn) source = fallback(source)
                sourceSize.height: Math.round(Math.min(root.width, root.height) * 0.3)
                width: Math.round(root.height * 0.28)
                height: Math.round(root.height * 0.28)
                fillMode: Image.PreserveAspectFit
                mipmap: true
                asynchronous: true
            }
            Text {
                id: saverClock
                anchors.horizontalCenter: parent.horizontalCenter
                color: "#c9d1de"
                font.pixelSize: Math.min(root.width, root.height) * 0.1
                Timer {
                    interval: 1000
                    repeat: true
                    triggeredOnStart: true
                    running: screenSaver.visible
                    onTriggered: saverClock.text = Qt.locale().toString(new Date(), "h:mm AP")
                }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: qsTr("Touch to wake")
                color: "#8a94a6"
                font.pixelSize: Math.min(root.width, root.height) * 0.03
            }
        }
        // Wakes when the finger lifts: the page is still off during the press.
        MouseArea { anchors.fill: parent; onReleased: root.controller.wake() }
    }

    // Taking a card on this screen's reader: the amount and Cancel, over
    // everything. (On a Stripe reader, Stripe's own screen covers this.)
    Rectangle {
        id: cardWait
        objectName: "cardWait"
        readonly property CardReader reader: root.controller.cardReader
        anchors.fill: parent
        z: 75
        visible: reader.busy
        color: Qt.rgba(0.04, 0.05, 0.07, 0.92)
        readonly property real u: Math.max(14, Math.min(root.width, root.height) / 28)
        MouseArea { anchors.fill: parent }   // nothing behind it while the card is taken
        Column {
            anchors.centerIn: parent
            width: Math.min(parent.width * 0.86, cardWait.u * 30)
            spacing: cardWait.u
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: "💳"
                font.pixelSize: cardWait.u * 4
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: cardWait.reader.amount
                color: "white"
                font.pixelSize: cardWait.u * 2.6
                font.bold: true
            }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: cardWait.reader.status
                color: "#c8cfda"
                font.pixelSize: cardWait.u
            }
            // Stripe test mode, a reader beside the screen: "tap" a test card.
            Row {
                visible: cardWait.reader.testCards
                width: parent.width
                spacing: cardWait.u * 0.5
                WidgetKey {
                    objectName: "testCardApprove"
                    width: (parent.width - parent.spacing) / 2
                    height: cardWait.u * 2.6
                    fontScale: 0.3
                    baseColor: "#1f8a4c"
                    text: qsTr("Tap Test Card")
                    onClicked: cardWait.reader.presentTestCard(false)
                }
                WidgetKey {
                    objectName: "testCardDecline"
                    width: (parent.width - parent.spacing) / 2
                    height: cardWait.u * 2.6
                    fontScale: 0.3
                    baseColor: "#8a2c30"
                    text: qsTr("Tap Declined Card")
                    onClicked: cardWait.reader.presentTestCard(true)
                }
            }
            WidgetKey {
                objectName: "cardCancel"
                width: parent.width
                height: cardWait.u * 3
                fontScale: 0.36
                text: qsTr("Cancel")
                onClicked: cardWait.reader.cancel()
            }
        }
    }

    // The guest's receipt: where to print it, an email (a Stripe card), or none.
    // Near the top, so the keyboard below leaves the email box in view.
    Rectangle {
        id: receiptSheet
        objectName: "receiptSheet"
        readonly property var offer: root.controller.pos ? (root.controller.pos as PosService).receiptOffer : ({})
        readonly property real u: Math.max(14, Math.min(root.width, root.height) / 30)
        anchors.fill: parent
        z: 74
        visible: !!offer.checkId
        color: Qt.rgba(0.04, 0.05, 0.07, 0.9)
        onVisibleChanged: if (visible) receiptEmail.text = offer.email ?? ""
        MouseArea { anchors.fill: parent }
        Column {
            anchors.horizontalCenter: parent.horizontalCenter
            y: Math.max(receiptSheet.u, parent.height * 0.08)
            width: Math.min(parent.width * 0.9, receiptSheet.u * 30)
            spacing: receiptSheet.u * 0.6
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: qsTr("Receipt · %1 · %2").arg(receiptSheet.offer.label ?? "").arg(receiptSheet.offer.total ?? "")
                color: "white"
                font.pixelSize: receiptSheet.u * 1.3
                font.bold: true
            }
            Text {
                visible: (receiptSheet.offer.printers ?? []).length > 0
                text: qsTr("Print on")
                color: "#c8cfda"
                font.pixelSize: receiptSheet.u * 0.9
            }
            Flow {
                width: parent.width
                spacing: receiptSheet.u * 0.4
                Repeater {
                    model: receiptSheet.offer.printers ?? []
                    delegate: WidgetKey {
                        required property var modelData
                        objectName: "receiptOn-" + modelData.id
                        width: (parent.width - receiptSheet.u * 0.4) / 2
                        height: receiptSheet.u * 2.8
                        fontScale: 0.34
                        text: modelData.name
                        baseColor: "#2f5fb0"
                        onClicked: (root.controller.pos as PosService).printReceiptOn(receiptSheet.offer.checkId, modelData.id)
                    }
                }
            }
            Text {
                visible: !(receiptSheet.offer.printers ?? []).length
                width: parent.width
                wrapMode: Text.WordWrap
                text: qsTr("No printer prints receipts yet (Manager → Printers → Prints receipts).")
                color: "#c8cfda"
                font.pixelSize: receiptSheet.u * 0.8
            }
            // A card from a Stripe reader: Stripe emails its receipt.
            Text {
                visible: !!receiptSheet.offer.canEmail
                text: qsTr("Or email it")
                color: "#c8cfda"
                font.pixelSize: receiptSheet.u * 0.9
            }
            Row {
                visible: !!receiptSheet.offer.canEmail
                width: parent.width
                spacing: receiptSheet.u * 0.4
                TextField {
                    id: receiptEmail
                    objectName: "receiptEmail"
                    width: parent.width - emailSend.width - parent.spacing
                    height: receiptSheet.u * 2.8
                    font.pixelSize: receiptSheet.u
                    inputMethodHints: Qt.ImhEmailCharactersOnly | Qt.ImhNoAutoUppercase
                    placeholderText: qsTr("guest@example.com")
                    onAccepted: emailSend.clicked()
                }
                WidgetKey {
                    id: emailSend
                    objectName: "receiptEmailSend"
                    width: receiptSheet.u * 6
                    height: receiptSheet.u * 2.8
                    fontScale: 0.34
                    text: qsTr("Email")
                    baseColor: "#1f8a4c"
                    onClicked: (root.controller.pos as PosService).emailReceipt(receiptSheet.offer.checkId, receiptEmail.text)
                }
            }
            WidgetKey {
                objectName: "noReceipt"
                width: parent.width
                height: receiptSheet.u * 2.6
                fontScale: 0.34
                text: qsTr("No Receipt")
                onClicked: (root.controller.pos as PosService).noReceipt()
            }
        }
    }

    // A new store's setup guide (managers; Manager -> Setup Guide…).
    Loader {
        id: setupLoader
        anchors.fill: parent
        transform: Translate { y: -root.lift }
        z: 70
        active: root.controller.setupOpen
        sourceComponent: SetupGuide { controller: root.controller }
    }

    JobChooser {
        id: jobChooser
        anchors.fill: parent
        z: 59
        pos: root.controller.pos as PosService
    }

    // Open the store: bank this terminal's drawer before the first sale (or wait for the register).
    OpeningSheet {
        id: openingSheet
        objectName: "openingSheet"
        anchors.fill: parent
        z: 57
        pos: root.controller.pos as PosService
        controller: root.controller
    }

    CashTipsPrompt {
        id: cashTipsPrompt
        anchors.fill: parent
        z: 59
        pos: root.controller.pos as PosService
    }

    PriceCheckOverlay {
        anchors.fill: parent
        z: 58
        pos: root.controller.pos as PosService
    }

    // ITEM RETURN: the old sale, or the item scanned at a price the cashier may change.
    ItemReturnSheet {
        id: itemReturnSheet
        objectName: "itemReturnSheet"
        anchors.fill: parent
        z: 59
        pos: root.controller.pos as PosService
        controller: root.controller
    }

    // QUICK LABEL (anyone): typed text on a label, printed by the label utility on the main computer.
    QuickLabelSheet {
        id: quickLabelSheet
        objectName: "quickLabelSheet"
        anchors.fill: parent
        z: 59
        pos: root.controller.pos as PosService
        controller: root.controller
    }

    // Log Delivery / Separate Deposits (Cashier Duty; End of Day's Separate Deposit…).
    DutyLogSheet {
        id: dutyLogSheet
        anchors.fill: parent
        z: 59
        pos: root.controller.pos as PosService
        controller: root.controller
    }

    // TV channel number pad (the DIRECTV pages' CH # key): a channel typed, tuned on that box.
    TvChannelPad {
        id: tvChannelPad
        objectName: "tvChannelPad"
        anchors.fill: parent
        z: 59
        pos: root.controller.pos as PosService
        controller: root.controller
    }

    // Choose Floor Plan (a manager): tonight's setup for every screen.
    FloorPlanChooser {
        id: floorPlanChooser
        anchors.fill: parent
        z: 59
        controller: root.controller
    }

    ReasonSheet {
        id: reasonSheet
        anchors.fill: parent
        z: 59
        pos: root.controller.pos as PosService
    }

    HandoffSheet {
        id: handoffSheet
        anchors.fill: parent
        z: 58
        pos: root.controller.pos as PosService
    }

    ApprovalPad {
        id: approvalPad
        anchors.fill: parent
        z: 60
        pos: root.controller.pos as PosService
    }

    Rectangle {
        id: toastBox
        objectName: "toast"
        z: 99   // over every popup: "type the TDS (3 digits)" showed behind the one asking for it
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        // At the top while the keyboard is up (not over the field being typed in).
        anchors.bottomMargin: root.keyboardUp ? root.height - height - 24 : 24
        width: Math.min(toastText.implicitWidth + 40, root.width - 40)
        height: toastText.implicitHeight + 20
        radius: 18
        color: "#e0101418"
        opacity: 0
        visible: opacity > 0

        Text {
            id: toastText
            anchors.centerIn: parent
            width: parent.width - 40
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: "white"
            font.pixelSize: 16
        }

        Behavior on opacity { NumberAnimation { duration: 150 } }
        Timer { id: toastTimer; interval: 2600; onTriggered: toastBox.opacity = 0 }
    }

    // A held button: what it does (touch to close; gone after a while).
    Rectangle {
        id: explainCard
        objectName: "explainCard"
        readonly property var info: root.controller.explanation
        visible: !!info.text
        z: 50
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        anchors.topMargin: 24
        width: Math.min(root.width - 40, 640)
        height: explainCol.implicitHeight + 32
        radius: 14
        color: "#f0101418"
        border.color: "#4c8dff"
        border.width: 2
        onInfoChanged: if (info.text) explainTimer.restart()
        Timer { id: explainTimer; interval: 9000; onTriggered: root.controller.clearExplanation() }
        Column {
            id: explainCol
            x: 20; y: 16
            width: parent.width - 40
            spacing: 6
            Text {
                width: parent.width
                text: explainCard.info.title ?? ""
                color: "white"
                font.pixelSize: 22
                font.bold: true
                wrapMode: Text.WordWrap
            }
            Text {
                width: parent.width
                text: explainCard.info.text ?? ""
                color: "#d7dde8"
                font.pixelSize: 18
                wrapMode: Text.WordWrap
            }
            Text {
                width: parent.width
                text: qsTr("Hold any button to see what it does. Touch here to close.")
                color: "#8a94a6"
                font.pixelSize: 13
                wrapMode: Text.WordWrap
            }
        }
        MouseArea { anchors.fill: parent; onClicked: root.controller.clearExplanation() }
    }

    PdfViewOverlay { controller: root.controller }
    PrintSidesSheet { controller: root.controller }
    ScanAddOverlay { id: scanAddOverlay; controller: root.controller }
    // The small 1D barcode on a license may have come first: the license scan closes its "not on file".
    Connections {
        target: root.controller
        function onIdCardScanned() { scanAddOverlay.closeOverlay() }
    }
    AgeCheckOverlay { controller: root.controller }
    RegisterPhoneAsk { controller: root.controller }
    ClockAskOverlay { controller: root.controller; editing: root.editing }
    // Responsible service: a drink waiting for the bartender (caution) or a manager (stop).
    OverServiceOverlay { controller: root.controller }
    // The bar: a spirit just rung, waiting for its mixer (or No mixer) and notes.
    MixerOverlay { controller: root.controller }
    // Find a Tablet: another screen is looking for this one ("Here I am", beeping), over everything.
    FindMeOverlay {
        parent: Overlay.overlay
        anchors.fill: parent
        controller: root.controller
    }
    Connections {
        target: root.controller
        function onStatusChanged() { root.toast(root.controller.statusText) }
        function onUnrecognizedBarcode(code) { if (root.pageId !== "admin-menu") scanAddOverlay.promptFor(code) }
    }
    Connections {
        target: root.editor
        ignoreUnknownSignals: true
        function onNoticeChanged() { root.toast(root.editor.notice) }
    }

    // The stress test's numbers (vtmodern --stress). Only built then: a
    // store's window has no panel, and no tour of the pages.
    Loader {
        anchors.fill: parent
        z: 95
        active: root.stress !== null
        sourceComponent: Item {
            StressPanel { stress: root.stress; controller: root.controller }
        }
    }
}
