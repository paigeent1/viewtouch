import QtQuick

// × typed: how many of the next item, in the page's biggest empty space (BHDAN's register: above
// Cashier Duty), so it covers no key. It stays until an item is rung or Clear is touched. It was a
// message over the 0 and 00 keys, gone after 3 seconds (owner's video 2026-12-22). Before the ×, on a page
// with a × key: the number as it's typed, in white (nothing on the register showed it, so digits left from
// before went unseen and × refused; his next video that day).
Rectangle {
    id: box
    objectName: "qtyBox"

    property var pos: null
    property Repeater zones: null
    property size canvas: Qt.size(1920, 1080)
    property bool editing: false
    readonly property int qty: pos ? pos.pendingQty : 0
    property bool hasTimes: false   // this page has a × key; no other shows the box (it covered the Pay screen's amount)
    readonly property string typed: hasTimes && pos && pos.loggedIn ? pos.entry : ""
    readonly property bool price: typed.length > 2
    readonly property bool typing: typed !== ""   // a new number over a × already typed: the number
    property rect spot: Qt.rect(0, 0, 0, 0)

    visible: hasTimes && (qty > 0 || typing) && !editing
    function place() { if (visible) spot = emptySpot() }
    onVisibleChanged: { place(); Qt.callLater(place) }
    onCanvasChanged: Qt.callLater(place)
    // Another page (or its keys only now there) while a number is typed: placed again.
    property var controller: null
    Connections { target: box.zones; function onCountChanged() { Qt.callLater(box.place) } }
    Connections { target: box.controller; function onPageChanged() { Qt.callLater(box.place) } }

    // The biggest rectangle no visible zone touches, on a grid of 64 x 54; none big enough: the top.
    function emptySpot() {
        const cols = 64, rows = 54, cw = canvas.width / cols, ch = canvas.height / rows
        const taken = new Array(cols * rows).fill(false)
        for (let i = 0; zones && i < zones.count; ++i) {
            const z = zones.itemAt(i)
            if (!z || !z.visible) continue
            const x0 = Math.max(0, Math.floor(z.x / cw)), x1 = Math.min(cols, Math.ceil((z.x + z.width) / cw))
            const y0 = Math.max(0, Math.floor(z.y / ch)), y1 = Math.min(rows, Math.ceil((z.y + z.height) / ch))
            for (let y = y0; y < y1; ++y)
                for (let x = x0; x < x1; ++x) taken[y * cols + x] = true
        }
        let best = null, bestArea = 0
        const high = new Array(cols).fill(0)   // free cells above, in each column
        for (let y = 0; y < rows; ++y) {
            for (let x = 0; x < cols; ++x) high[x] = taken[y * cols + x] ? 0 : high[x] + 1
            for (let x = 0; x < cols; ++x) {
                let h = high[x]
                for (let r = x; r < cols && h > 0; ++r) {
                    h = Math.min(h, high[r])
                    const w = r - x + 1
                    if (w * cw < canvas.width * 0.16 || h * ch < canvas.height * 0.06) continue
                    if (w * h > bestArea) {
                        bestArea = w * h
                        best = Qt.rect(x * cw, (y - h + 1) * ch, w * cw, h * ch)
                    }
                }
            }
        }
        return best ?? Qt.rect(canvas.width * 0.3, 0, canvas.width * 0.4, canvas.height * 0.09)
    }

    readonly property real gap: canvas.height * 0.01
    x: spot.x + gap
    y: spot.y + gap
    width: Math.min(spot.width - gap * 2, canvas.width * (!typing ? 0.42 : price ? 0.34 : 0.12))
    height: Math.min(spot.height - gap * 2, canvas.height * 0.14)
    radius: 12
    color: typing ? "#ffffff" : "#ffd60a"
    border.width: 4
    border.color: "#111827"

    Row {
        anchors.fill: parent
        anchors.margins: box.height * 0.08
        anchors.leftMargin: box.height * 0.2
        spacing: box.height * 0.25
        Text {
            id: howMany
            objectName: "qtyBoxCount"
            width: Math.min(implicitWidth, parent.width * 0.55)
            height: parent.height
            verticalAlignment: Text.AlignVCenter
            text: box.typing ? box.typed : "× " + box.qty
            color: "#111827"
            font.bold: true
            font.pixelSize: Math.max(12, box.height * 0.66)
            minimumPixelSize: 12
            fontSizeMode: Text.HorizontalFit
        }
        Text {
            width: parent.width - howMany.width - parent.spacing
            height: parent.height
            verticalAlignment: Text.AlignVCenter
            // Typing: the number alone, and from $1.00 what it is as an open department's price (MISC keys).
            // It said "× for how many, or a price of $0.02" (owner 2026-12-23: "I don't like this").
            text: !box.typing ? qsTr("Scan or touch the item") : box.price ? box.pos.entryAmount : ""
            color: "#111827"
            font.bold: true
            font.pixelSize: Math.max(12, box.height * (box.typing ? 0.5 : 0.28))   // one line in the register's font
            minimumPixelSize: 10
            fontSizeMode: Text.Fit
            wrapMode: Text.WordWrap
        }
    }
}
