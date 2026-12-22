import QtQuick
import QtQuick.Layouts

// A report's PDF, shown by ViewTouch itself over the page (no Chromium window on the register: one left
// open behind it stopped the touches, BHDAN 2026-12-22). Print sends it to the reports' printer.
Rectangle {
    id: ov
    objectName: "pdfView"
    property var controller: null
    readonly property var view: controller ? controller.pdfView : ({})
    readonly property var pages: view.pages ?? []
    property int page: 0
    property bool sent: false       // just touched Print: not twice
    property string said: ""        // what printing answered ("Printing … on …", or what's missing)
    onViewChanged: { page = 0; sent = false; said = "" }
    Timer { id: again; interval: 4000; onTriggered: ov.sent = false }
    Connections {
        target: ov.visible && ov.controller ? ov.controller.pos : null
        function onNotice(text) { ov.said = text }
    }
    anchors.fill: parent
    z: 91
    visible: (view.file ?? "") !== ""
    color: "#0b0f17"

    MouseArea { anchors.fill: parent; hoverEnabled: true; onWheel: wheel => wheel.accepted = true }

    component PdfKey: Rectangle {
        id: k
        property string label
        property bool usable: true
        signal touched()
        Layout.preferredWidth: Math.max(120, t.implicitWidth + 48)
        Layout.preferredHeight: 64
        radius: 10
        color: "#334155"
        opacity: usable ? 1 : 0.35
        Text { id: t; anchors.centerIn: parent; text: k.label; color: "white"; font.pixelSize: 22; font.bold: true }
        MouseArea { anchors.fill: parent; enabled: k.usable; onClicked: k.touched() }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10
        RowLayout {
            Layout.fillWidth: true
            spacing: 12
            Text {
                Layout.fillWidth: true
                text: ov.view.title ?? ""
                color: "white"
                font.pixelSize: 24
                font.bold: true
                elide: Text.ElideRight
            }
            PdfKey { label: "◀"; usable: ov.page > 0; onTouched: ov.page-- }
            Text {
                visible: ov.pages.length > 0
                text: qsTr("%1 of %2").arg(ov.page + 1).arg(ov.pages.length)
                color: "white"
                font.pixelSize: 20
            }
            PdfKey { label: "▶"; usable: ov.page < ov.pages.length - 1; onTouched: ov.page++ }
            PdfKey {
                objectName: "pdfPrint"
                label: qsTr("Print")
                usable: !ov.sent
                color: "#1d4ed8"
                onTouched: { ov.sent = true; again.restart(); ov.controller.printPdfView() }
            }
            PdfKey { objectName: "pdfClose"; label: qsTr("Close"); color: "#b91c1c"; onTouched: ov.controller.closePdfView() }
        }
        Text {
            visible: ov.said !== ""
            Layout.fillWidth: true
            text: ov.said
            wrapMode: Text.WordWrap
            color: "#f5b940"
            font.pixelSize: 22
        }
        Flickable {
            id: flick
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: width
            contentHeight: sheet.height
            boundsBehavior: Flickable.StopAtBounds
            Image {
                id: sheet
                objectName: "pdfPage"
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(flick.width, 1300)
                height: implicitWidth > 0 ? width * implicitHeight / implicitWidth : 0
                source: ov.visible && ov.pages.length > ov.page ? ov.pages[ov.page] : ""
                asynchronous: true
                cache: false
                onSourceChanged: flick.contentY = 0
            }
            Text {
                visible: ov.pages.length === 0
                width: flick.width
                topPadding: 60
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: ov.view.error ? ov.view.error : qsTr("Opening…")
                color: "#cbd5e1"
                font.pixelSize: 22
            }
        }
    }
}
