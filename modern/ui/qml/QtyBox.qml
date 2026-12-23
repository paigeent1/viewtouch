import QtQuick

// The register's number display, on a page with a × key: right over the keypad, as the Pay screen's (owner
// 2026-12-23), or in the page's biggest empty space; over no key. Dark and empty until a number is typed: the
// number, and from $1.00 what it is as a price (MISC / open department keys). After ×, yellow: how many of the
// next item, until it's rung or CLEAR. (Digits left from before went unseen and × refused; owner's videos
// 2026-12-22.)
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

    property bool roomy: false   // a real empty space was found; else only while there's something to say
    visible: hasTimes && !editing && (qty > 0 || typing || roomy)
    function place() {
        const s = hasTimes && !editing ? emptySpot() : null
        roomy = s !== null
        spot = s ?? Qt.rect(canvas.width * 0.3, 0, canvas.width * 0.4, canvas.height * 0.09)
    }
    onHasTimesChanged: { place(); Qt.callLater(place) }
    onEditingChanged: Qt.callLater(place)
    Component.onCompleted: Qt.callLater(place)
    onCanvasChanged: Qt.callLater(place)
    // Another page (or its keys only now there) while a number is typed: placed again.
    property var controller: null
    Connections { target: box.zones; function onCountChanged() { Qt.callLater(box.place) } }
    Connections { target: box.controller; function onPageChanged() { Qt.callLater(box.place) } }

    // The biggest rectangle no visible zone touches, on a grid of 64 x 54; none big enough: null.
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
        if (!best) return null
        // As wide as the keys right under it (7 8 9, not SUSPEND across the gap), and in line with them.
        const under = []
        for (let i = 0; i < zones.count; ++i) {
            const z = zones.itemAt(i)
            if (z && z.visible && Math.abs(z.y - best.y - best.height) <= ch * 2 && z.x >= best.x - cw && z.x < best.x + best.width) under.push(z)
        }
        under.sort((p, q) => p.x - q.x)
        if (under.length > 0) {
            const left = under[0].x
            let right = left
            for (const z of under) if (right === left || (z.x >= right && z.x - right <= canvas.width * 0.015)) right = z.x + z.width
            if (right - left >= canvas.width * 0.16) best = Qt.rect(left, best.y, Math.min(right - left, best.x + best.width - left), best.height)
        }
        return best
    }

    readonly property real gap: canvas.height * 0.01
    x: spot.x
    y: spot.y + gap
    width: Math.min(spot.width, canvas.width * 0.48)
    height: Math.min(spot.height - gap * 2, canvas.height * 0.14)
    radius: 12
    readonly property bool times: qty > 0 && !typing
    color: times ? "#ffd60a" : "#0b0f16"
    border.width: 4
    border.color: times ? "#111827" : "#3b4658"

    // Typed: the price at the right as on the Pay screen, the digits as keyed at the left; under $1.00 the
    // number alone.
    Text {
        visible: box.typing && box.price
        anchors { left: parent.left; leftMargin: box.height * 0.25; verticalCenter: parent.verticalCenter }
        width: Math.min(implicitWidth, box.width * 0.4)
        text: box.price ? box.typed : ""
        color: "#94a3b8"
        font.bold: true
        font.pixelSize: Math.max(12, box.height * 0.36)
        minimumPixelSize: 10
        fontSizeMode: Text.HorizontalFit
    }
    Text {
        objectName: "qtyBoxTyped"
        visible: box.typing
        anchors { right: parent.right; rightMargin: box.height * 0.25; verticalCenter: parent.verticalCenter }
        width: Math.min(implicitWidth, box.width * (box.price ? 0.52 : 0.9))
        horizontalAlignment: Text.AlignRight
        text: !box.typing ? "" : box.price ? box.pos.entryAmount : box.typed
        color: "#e8eefc"
        font.bold: true
        font.pixelSize: Math.max(12, box.height * 0.66)
        minimumPixelSize: 12
        fontSizeMode: Text.HorizontalFit
    }

    Row {
        visible: box.times
        anchors.fill: parent
        anchors.margins: box.height * 0.08
        anchors.leftMargin: box.height * 0.2
        spacing: box.height * 0.25
        Text {
            id: howMany
            objectName: "qtyBoxCount"
            width: Math.min(implicitWidth, parent.width * 0.45)
            height: parent.height
            verticalAlignment: Text.AlignVCenter
            text: "× " + box.qty
            color: "#111827"
            font.bold: true
            font.pixelSize: Math.max(12, box.height * 0.66)
        }
        Text {
            width: parent.width - howMany.width - parent.spacing
            height: parent.height
            verticalAlignment: Text.AlignVCenter
            text: qsTr("Scan or touch the item")
            color: "#111827"
            font.bold: true
            font.pixelSize: Math.max(12, box.height * 0.28)   // one line in the register's font
            minimumPixelSize: 10
            fontSizeMode: Text.Fit
            wrapMode: Text.WordWrap
        }
    }
}
