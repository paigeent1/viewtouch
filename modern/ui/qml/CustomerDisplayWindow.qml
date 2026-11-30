import QtQuick

// The customer display as a window of its own, full screen on the second
// monitor (desktop sessions; a kiosk splits its one window instead).
Window {
    id: win
    required property PosService pos
    property LayoutController controller: null   // the screen's: its Customer Display page
    width: 1024
    height: 600
    visible: true
    color: "#0f1318"
    title: qsTr("ViewTouch — Customer Display")
    // Guests only touch this screen: it never takes the keyboard, so a keyboard-mode barcode scanner
    // keeps typing into the register's window (BHDAN 2026-11-28 and 11-30: scans stopped until a restart).
    flags: Qt.Window | Qt.WindowDoesNotAcceptFocus
    CustomerDisplay { anchors.fill: parent; pos: win.pos; controller: win.controller }
    // Guests only touch this screen: no mouse pointer left where they touched. Touches and
    // clicks pass through (it takes no buttons); the POS screen keeps its pointer.
    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.NoButton
        hoverEnabled: true
        cursorShape: Qt.BlankCursor
    }
}
