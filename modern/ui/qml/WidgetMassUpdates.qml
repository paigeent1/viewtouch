import QtQuick
import QtQuick.Controls.Fusion
import QtQuick.Dialogs
import QtQuick.Layouts

// Menu Builder > Mass Updates (owner 2026-11-24, after ILSA's Mass Updates screen): the retail items as a
// grid, narrowed, sorted and paged on the main computer (PosService::massView: a page of 200 comes here,
// never the whole price book). Find, a range on a field, a category and its tree, No category, New items.
// Tick items (All: every item found, on every page), then a change below: prices (by margin on cost, or
// add $ / add % / set, rounded like ILSA), copy a price, costs, other fields. Each is a Preview first
// (old -> new for every item); Apply makes it one change set (Undo puts it back) that Store Updating can
// save as a file for another store, which matches it by UPC. Built for the Pi's wide screen; a narrow
// tablet scrolls sideways. Applying is an admin's (the price book permission), or an admin's PIN.
Item {
    id: w
    objectName: "massUpdates"
    property ZoneItem zone
    readonly property PosService pos: zone ? zone.pos : null
    readonly property real unit: Math.max(14, Math.min(width / 80, height / 36))
    readonly property real touch: Math.max(44, unit * 2.6)   // a finger's height for every control
    readonly property real wide: unit * 78          // the grid's columns: narrower than that scrolls sideways (84 ran off the
                                                    // edge at unit = width / 80; owner 2026-11-30)
    readonly property var info: pos ? pos.massUpdate : ({})
    readonly property var rows: info.rows ?? []
    readonly property var preview: info.preview ?? null
    readonly property bool canApply: info.canApply === true
    readonly property string money: pos ? pos.currencySymbol : "$"
    property var view: ({ scope: "retail", find: "", category: "", path: [], noCategory: false, newDays: 0,
                          field: "", from: "", to: "", chosenOnly: false, sort: "name", desc: false, page: 0 })
    property string roundTo: "none"
    property string fileError: ""   // a change set file that couldn't be read
    readonly property var buydownDraft: pos && pos.buydowns ? (pos.buydowns.draft ?? null) : null
    property bool buydownsWanted: false   // asked of the main computer (a tablet is sent it only then)
    function openBuydowns() {
        if (!pos) return
        if (!buydownsWanted) pos.want("buydowns", true)
        buydownsWanted = true
        pos.buydownsOpen(true)
        buydowns.visible = true
    }
    readonly property var sysDiscDraft: pos && pos.systemDiscounts ? (pos.systemDiscounts.draft ?? null) : null
    property bool sysDiscWanted: false
    property bool kitsWanted: false
    readonly property var kitDraft: pos && pos.kits ? (pos.kits.draft ?? null) : null
    function openKits() {
        if (!pos) return
        if (!kitsWanted) pos.want("kits", true)
        kitsWanted = true
        pos.kitsOpen(true)
        kits.visible = true
    }
    function openSysDisc(mode) {
        if (!pos) return
        sysDisc.mode = mode ?? ""
        if (!sysDiscWanted) pos.want("systemDiscounts", true)
        sysDiscWanted = true
        pos.sysDiscOpen(true)
        sysDisc.visible = true
    }

    function setView(changes) {
        const v = Object.assign({}, view, changes)
        if (changes.page === undefined) v.page = 0
        view = v
        if (pos) pos.massView(v)
    }
    function sortBy(key) { setView({ sort: key, desc: view.sort === key ? !view.desc : false }) }
    function why() { return whyField.text.trim() }
    function previewAction(a) { if (pos) pos.massPreview(Object.assign({ round: roundTo, why: why() }, a)) }

    // The grid comes to a tablet only while a screen shows it (PosServer: on request).
    Item {
        visible: false
        readonly property var p: w.pos
        property var asked: null
        function ask() {
            if (asked === p) return
            if (asked) asked.want("massUpdate", false)
            asked = p
            if (p) p.want("massUpdate", true)
        }
        onPChanged: ask()
        Component.onCompleted: ask()
        Component.onDestruction: if (asked) { asked.want("massUpdate", false); asked.massClose(); if (w.buydownsWanted) asked.want("buydowns", false); asked.buydownsOpen(false); if (w.sysDiscWanted) asked.want("systemDiscounts", false); asked.sysDiscOpen(false); if (w.kitsWanted) asked.want("kits", false); asked.kitsOpen(false) }
    }
    Component.onCompleted: {
        if (!pos || !pos.loggedIn) return
        // From Menu Builder's Select: those items, ticked and shown alone.
        const from = zone && zone.controller ? zone.controller.take("massUpdates") : undefined
        if (from && from.scope) view = Object.assign({}, view, { scope: from.scope })
        if (from && from.ids && from.ids.length > 0) {
            view = Object.assign({}, view, { chosenOnly: true })
            pos.massView(view)
            pos.massChooseOnly(from.ids)
        } else {
            pos.massView(view)
        }
    }
    Timer { id: findLater; interval: 350; onTriggered: w.setView({ find: findField.text }) }

    // (Inline components don't see the ids around them: each is given the size, u.)
    component Small: Button {
        property real u: 16
        implicitHeight: Math.max(44, u * 2.6)
        Layout.minimumWidth: 48   // a finger's width, however short its text
        font.pixelSize: u * 0.8
    }
    component Pick: Button {
        property real u: 16
        implicitHeight: Math.max(44, u * 2.6)
        Layout.minimumWidth: 48   // a finger's width, however short its text
        font.pixelSize: u * 0.75
        checkable: true
        highlighted: checked
    }
    component Field: TextField {
        property real u: 16
        implicitHeight: Math.max(44, u * 2.6)
        font.pixelSize: u * 0.8
    }
    component Choice: ComboBox {
        property real u: 16
        implicitHeight: Math.max(44, u * 2.6)
        font.pixelSize: u * 0.75
    }

    Flickable {
        id: sideways
        anchors.fill: parent
        contentWidth: Math.max(width, w.wide)
        contentHeight: height
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        clip: true
        interactive: contentWidth > width

        ColumnLayout {
            width: sideways.contentWidth
            height: sideways.height
            spacing: 6

            // --- narrowing: find, category, its tree, the shortcuts ---
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Field { u: w.unit;
                    id: findField
                    objectName: "massFind"
                    Layout.preferredWidth: w.unit * 16
                    placeholderText: qsTr("Find: name, UPC or item #")
                    onTextEdited: findLater.restart()
                    onAccepted: { findLater.stop(); w.setView({ find: text }) }
                }
                Choice { u: w.unit;
                    objectName: "massCategory"
                    Layout.preferredWidth: w.unit * 11
                    readonly property var cats: w.info.categories ?? []
                    model: [qsTr("All categories")].concat(cats.map(c => c.name))
                    currentIndex: Math.max(0, cats.findIndex(c => c.id === w.view.category) + 1)
                    onActivated: i => w.setView({ category: i === 0 ? "" : cats[i - 1].id, path: [] })
                }
                Choice { u: w.unit;
                    objectName: "massBrand"
                    Layout.preferredWidth: w.unit * 10
                    readonly property var list: w.info.brands ?? []
                    model: [qsTr("All brands")].concat(list)
                    currentIndex: Math.max(0, list.indexOf(w.view.path[0] ?? "") + 1)
                    onActivated: i => w.setView({ path: i === 0 ? [] : [list[i - 1]] })
                }
                Choice { u: w.unit;
                    objectName: "massGroup"
                    visible: (w.info.groups ?? []).length > 0
                    Layout.preferredWidth: w.unit * 9
                    readonly property var list: w.info.groups ?? []
                    model: [qsTr("All product groups")].concat(list)
                    currentIndex: Math.max(0, list.indexOf(w.view.path[1] ?? "") + 1)
                    onActivated: i => w.setView({ path: i === 0 ? [w.view.path[0]] : [w.view.path[0], list[i - 1]] })
                }
                Choice { u: w.unit;
                    objectName: "massSub"
                    visible: (w.info.subs ?? []).length > 0
                    Layout.preferredWidth: w.unit * 9
                    readonly property var list: w.info.subs ?? []
                    model: [qsTr("All sub groups")].concat(list)
                    currentIndex: Math.max(0, list.indexOf(w.view.path[2] ?? "") + 1)
                    onActivated: i => w.setView({ path: i === 0 ? w.view.path.slice(0, 2) : [w.view.path[0], w.view.path[1], list[i - 1]] })
                }
                Pick { u: w.unit;
                    objectName: "massNoCategory"
                    text: qsTr("No category (%1)").arg(w.info.noCategoryCount ?? 0)
                    checked: w.view.noCategory
                    onClicked: w.setView({ noCategory: checked })
                }
                Pick { u: w.unit;
                    objectName: "massNewItems"
                    text: qsTr("New items")
                    checked: w.view.newDays > 0
                    onClicked: w.setView({ newDays: checked ? Math.max(1, Number(newDays.text) || 30) : 0 })
                }
                Field { u: w.unit;
                    id: newDays
                    Layout.preferredWidth: w.unit * 3.5
                    text: "30"
                    inputMethodHints: Qt.ImhDigitsOnly
                    onAccepted: if (w.view.newDays > 0) w.setView({ newDays: Math.max(1, Number(text) || 30) })
                }
                Label { text: qsTr("days"); font.pixelSize: w.unit * 0.8 }
                Item { Layout.fillWidth: true }
            }
            // --- a range on a field (ILSA's Sort by Field, Start Value, End Value, Apply Range) ---
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Label { text: qsTr("Range on"); font.pixelSize: w.unit * 0.8 }
                Choice { u: w.unit;
                    id: rangeField
                    objectName: "massRangeField"
                    Layout.preferredWidth: w.unit * 10
                    readonly property var keys: ["name", "upc", "category", "brand", "cost", "price", "margin"]
                    model: [qsTr("Description"), qsTr("UPC"), qsTr("Category"), qsTr("Brand"), qsTr("Cost"), qsTr("Price"), qsTr("Margin %")]
                }
                Field { u: w.unit; id: rangeFrom; objectName: "massRangeFrom"; Layout.preferredWidth: w.unit * 10; placeholderText: qsTr("Start value") }
                Label { text: qsTr("to"); font.pixelSize: w.unit * 0.8 }
                Field { u: w.unit; id: rangeTo; objectName: "massRangeTo"; Layout.preferredWidth: w.unit * 10; placeholderText: qsTr("End value") }
                Small { u: w.unit;
                    objectName: "massRangeApply"
                    text: qsTr("Apply range")
                    onClicked: w.setView({ field: rangeField.keys[rangeField.currentIndex], from: rangeFrom.text, to: rangeTo.text })
                }
                Small { u: w.unit;
                    visible: w.view.field !== ""
                    text: qsTr("Clear range")
                    onClicked: { rangeFrom.text = ""; rangeTo.text = ""; w.setView({ field: "", from: "", to: "" }) }
                }
                Item { Layout.fillWidth: true }
                // Prices from the price source waiting for a person (Store Settings: "When someone applies them").
                Small { u: w.unit;
                    objectName: "massWaitingPrices"
                    visible: (w.info.waitingPrices ?? 0) > 0
                    text: qsTr("Prices from %1 (%2)…").arg(w.info.priceSource ?? "").arg(w.info.waitingPrices ?? 0)
                    palette.button: "#b35c00"; palette.buttonText: "white"
                    onClicked: w.pos.massReviewWaiting()
                }
            }
            // --- pricing and specials (their own row, wrapping on a narrow screen: owner 2026-11-28, they pushed the
            // screen past its right edge on BHDAN) ---
            Flow {
                objectName: "massSpecialsRow"
                Layout.fillWidth: true
                spacing: 6
                // This store's price zone: its markup on the price source's prices.
                Small { u: w.unit;
                    objectName: "massPriceZone"
                    text: qsTr("Price zone…")
                    onClicked: { zoneName.text = w.info.zone ? w.info.zone.name : "Base"; zoneMarkup.text = w.info.zone ? String(w.info.zone.markup) : "0";
                                 zonePop.round = w.info.zone ? w.info.zone.round : "none"; zonePop.open() }
                }
                // Manufacturer buydowns and promotions (BuydownsPanel.qml).
                Small { u: w.unit;
                    objectName: "massBuydowns"
                    text: qsTr("Buydowns / Promotions")
                    palette.button: "#1d4ed8"; palette.buttonText: "white"
                    onClicked: w.openBuydowns()
                }
                // System discounts: money off by how many are on the check (SystemDiscountsPanel.qml).
                Small { u: w.unit;
                    objectName: "massSystemDiscounts"
                    text: qsTr("System Discounts")
                    palette.button: "#1d4ed8"; palette.buttonText: "white"
                    onClicked: w.openSysDisc("")
                }
                // Mix-Match: 2 for $1.00, buy one get one, 50% off the third (the same screen, its own list).
                Small { u: w.unit;
                    objectName: "massMixMatch"
                    text: qsTr("Mix-Match")
                    palette.button: "#1d4ed8"; palette.buttonText: "white"
                    onClicked: w.openSysDisc("mixmatch")
                }
                // Sampler kits: an item at its own price whose contents leave stock (KitsPanel.qml).
                Small { u: w.unit;
                    objectName: "massKits"
                    text: qsTr("Sampler Kits")
                    palette.button: "#1d4ed8"; palette.buttonText: "white"
                    onClicked: w.openKits()
                }
            }
            // --- how many, choosing, pages ---
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Label {
                    objectName: "massCount"
                    text: qsTr("%1 of %2 items · %3 chosen").arg(Number(w.info.count ?? 0).toLocaleString(Qt.locale(), "f", 0))
                                                            .arg(Number(w.info.total ?? 0).toLocaleString(Qt.locale(), "f", 0))
                                                            .arg(Number(w.info.chosen ?? 0).toLocaleString(Qt.locale(), "f", 0))
                    font.pixelSize: w.unit * 0.85
                    font.bold: true
                }
                Small { u: w.unit; objectName: "massAll"; text: qsTr("All"); onClicked: w.pos.massChooseAll() }
                Small { u: w.unit; objectName: "massNone"; text: qsTr("None"); onClicked: { w.view = Object.assign({}, w.view, { chosenOnly: false }); w.pos.massChooseNone() } }
                Pick { u: w.unit;
                    objectName: "massChosenOnly"
                    text: qsTr("Show chosen only")
                    checked: w.view.chosenOnly
                    onClicked: w.setView({ chosenOnly: checked })
                }
                Item { Layout.fillWidth: true }
                Small { u: w.unit; text: "‹"; enabled: (w.info.page ?? 0) > 0; onClicked: w.setView({ page: (w.info.page ?? 0) - 1 }) }
                Label {
                    text: qsTr("Page %1 of %2").arg((w.info.page ?? 0) + 1).arg(w.info.pages ?? 1)
                    font.pixelSize: w.unit * 0.8
                }
                Small { u: w.unit; objectName: "massNextPage"; text: "›"; enabled: (w.info.page ?? 0) + 1 < (w.info.pages ?? 1); onClicked: w.setView({ page: (w.info.page ?? 0) + 1 }) }
            }

            // --- the grid ---
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                // (A layout shares its spare height by preferred heights: with none, the grid got none at all.)
                Layout.preferredHeight: w.touch * 8
                Layout.minimumHeight: w.touch * 3
                color: "#f4f6fa"
                radius: 4
                // At a store that takes its prices from another: that store's price beside this one's ("BH price").
                readonly property var columns: [["", qsTr("✓"), 2.8], ["upc", qsTr("UPC"), 8], ["name", qsTr("Description"), 0],
                                                ["category", qsTr("Category"), 9], ["brand", qsTr("Brand"), 9],
                                                ["group", qsTr("Product group"), 7], ["cost", qsTr("Cost"), 5]]
                                               .concat((w.info.baseLabel ?? "") !== "" ? [["base", w.info.baseLabel, 6]] : [])
                                               .concat([["price", qsTr("Price"), 5], ["margin", qsTr("Margin %"), 5],
                                                        ["soldOut", qsTr("Sold out"), 4.5]])
                id: grid
                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 4
                    spacing: 2
                    RowLayout {   // headings: touch to sort, again to reverse
                        Layout.fillWidth: true
                        spacing: 4
                        Repeater {
                            model: grid.columns
                            delegate: Label {
                                required property var modelData
                                objectName: "massSort-" + modelData[0]
                                text: modelData[1] + (modelData[0] !== "" && w.view.sort === modelData[0] ? (w.view.desc ? " ▼" : " ▲") : "")
                                Layout.preferredWidth: modelData[2] > 0 ? w.unit * modelData[2] : -1
                                Layout.fillWidth: modelData[2] === 0
                                Layout.preferredHeight: w.touch
                                verticalAlignment: Text.AlignVCenter
                                font.pixelSize: w.unit * 0.72
                                font.bold: true
                                color: "#1d3fb8"
                                padding: w.unit * 0.3
                                TapHandler { enabled: modelData[0] !== ""; onTapped: { if (TouchGuard.covered(point.scenePressPosition, parent)) return; w.sortBy(modelData[0]) } }
                            }
                        }
                    }
                    ListView {
                        id: rowList
                        objectName: "massList"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.preferredHeight: w.touch * 6
                        clip: true
                        spacing: 1
                        model: w.rows
                        delegate: Rectangle {
                            id: row
                            required property var modelData
                            required property int index
                            objectName: "massRow-" + modelData.id
                            width: ListView.view.width
                            height: w.touch
                            color: modelData.chosen ? "#c7d2fe" : row.index % 2 ? "#ffffff" : "#e9edf5"
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 4
                                anchors.rightMargin: 4
                                spacing: 4
                                CheckBox {
                                    objectName: "massTick-" + row.modelData.id
                                    Layout.preferredWidth: w.unit * 2.8
                                    Layout.minimumWidth: 44
                                    Layout.fillHeight: true
                                    checked: row.modelData.chosen
                                    onClicked: w.pos.massChoose([row.modelData.id], checked)
                                }
                                Repeater {
                                    model: grid.columns.slice(1)
                                    delegate: Label {
                                        required property var modelData
                                        readonly property string key: modelData[0]
                                        readonly property var value: row.modelData[key]
                                        Layout.preferredWidth: modelData[2] > 0 ? w.unit * modelData[2] : -1
                                        Layout.fillWidth: modelData[2] === 0
                                        text: key === "soldOut" ? (value ? qsTr("yes") : "")
                                            : (key === "cost" || key === "price" || key === "base") && value !== "" ? w.money + value
                                            : key === "margin" && value !== "" ? value + "%" : (value ?? "")
                                        elide: Text.ElideRight
                                        horizontalAlignment: key === "cost" || key === "price" || key === "base" || key === "margin" ? Text.AlignRight : Text.AlignLeft
                                        font.pixelSize: w.unit * 0.68
                                        color: key === "soldOut" ? "#b91c1c" : (key === "cost" || key === "price" || key === "name") ? "#1d3fb8" : "#111827"
                                        font.underline: key === "cost" || key === "price" || key === "name"
                                        // Cost and price: touch to type a new one for this item (owner 2026-11-28).
                                        TapHandler {
                                            enabled: parent.key === "cost" || parent.key === "price"
                                            onTapped: { if (TouchGuard.covered(point.scenePressPosition, parent)) return; cellPop.edit(row.modelData, parent.key) }
                                        }
                                        // The description: touch for the item's card in the Menu Builder (owner 2026-11-30).
                                        TapHandler {
                                            enabled: parent.key === "name" && !!w.zone && !!w.zone.controller
                                            onTapped: {
                                                if (TouchGuard.covered(point.scenePressPosition, parent)) return
                                                const c = w.zone.controller
                                                c.keep("menuBuilderOpen", row.modelData.id)
                                                c.keep("menuBuilderFromCoach", true)   // straight to it, in its mode
                                                c.jumpTo("menu-builder")
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        Label {
                            anchors.centerIn: parent
                            visible: w.rows.length === 0
                            text: qsTr("No items found.")
                            font.pixelSize: w.unit
                            color: "#374151"
                        }
                    }
                }
            }

            // Ticking items for a buydown being edited: back to it, with them.
            RowLayout {
                objectName: "massBuydownBar"
                visible: !buydowns.visible && !!w.buydownDraft
                Layout.fillWidth: true
                spacing: 6
                Label {
                    Layout.fillWidth: true
                    text: w.buydownDraft ? qsTr("Editing %1: tick its items here, then add them.").arg(w.buydownDraft.name || qsTr("a new buydown")) : ""
                    font.pixelSize: w.unit * 0.85
                    font.bold: true
                    color: "#1d4ed8"
                    elide: Text.ElideRight
                }
                Small { u: w.unit; objectName: "massBuydownAdd"; text: qsTr("Add the ticked items"); onClicked: { w.pos.buydownAddChosen(); buydowns.visible = true } }
                Small { u: w.unit; objectName: "massBuydownBack"; text: qsTr("Back to the buydown"); onClicked: buydowns.visible = true }
            }
            // Ticking items for a kit's contents: back to it, with them.
            RowLayout {
                objectName: "massKitBar"
                visible: !kits.visible && !!w.kitDraft
                Layout.fillWidth: true
                spacing: 6
                Label {
                    Layout.fillWidth: true
                    text: w.kitDraft ? qsTr("Making %1: tick what's in it here, then add them.").arg(w.kitDraft.name) : ""
                    font.pixelSize: w.unit * 0.85
                    font.bold: true
                    color: "#1d4ed8"
                    elide: Text.ElideRight
                }
                Small { u: w.unit; objectName: "massKitAdd"; text: qsTr("Add the ticked items"); onClicked: { w.pos.kitAddChosen(); kits.visible = true } }
                Small { u: w.unit; objectName: "massKitBack"; text: qsTr("Back to the kit"); onClicked: kits.visible = true }
            }
            // Ticking items for a system discount being edited: back to it, with them.
            RowLayout {
                objectName: "massSysDiscBar"
                visible: !sysDisc.visible && !!w.sysDiscDraft
                Layout.fillWidth: true
                spacing: 6
                Label {
                    Layout.fillWidth: true
                    text: w.sysDiscDraft ? qsTr("Editing %1: tick its items here, then add them.").arg(w.sysDiscDraft.name || qsTr("a new system discount")) : ""
                    font.pixelSize: w.unit * 0.85
                    font.bold: true
                    color: "#1d4ed8"
                    elide: Text.ElideRight
                }
                Small { u: w.unit; objectName: "massSysDiscAdd"; text: qsTr("Add the ticked items"); onClicked: { w.pos.sysDiscAddChosen(); sysDisc.visible = true } }
                Small { u: w.unit; objectName: "massSysDiscBack"; text: qsTr("Back to the system discount"); onClicked: sysDisc.visible = true }
            }
            Label {
                objectName: "massMessage"
                visible: text !== ""
                Layout.fillWidth: true
                text: w.fileError !== "" ? w.fileError : (w.info.message ?? "")
                font.pixelSize: w.unit * 0.85
                color: "#f5b940"
                wrapMode: Text.WordWrap
            }

            // --- what to do with the chosen ones ---
            TabBar {
                id: tabs
                Layout.fillWidth: true
                font.pixelSize: w.unit * 0.8
                TabButton { implicitHeight: w.touch; objectName: "massTabPrices"; text: qsTr("Standard Prices") }
                TabButton { implicitHeight: w.touch; objectName: "massTabCopy"; text: qsTr("Copy Prices") }
                TabButton { implicitHeight: w.touch; objectName: "massTabCost"; text: qsTr("Cost Updates") }
                TabButton { implicitHeight: w.touch; objectName: "massTabFields"; text: qsTr("Field Updates") }
                TabButton { implicitHeight: w.touch; objectName: "massTabStores"; text: qsTr("Store Updating") }
            }
            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: false   // (a layout fills by default: the grid takes the spare height)
                Layout.preferredHeight: Math.max(w.unit * 6.2, w.touch * 2 + 12)
                currentIndex: tabs.currentIndex
                // Prices: by margin, or by hand.
                ColumnLayout {
                    spacing: 4
                    RowLayout {
                        spacing: 6
                        Label { text: qsTr("Gross margin price:"); font.pixelSize: w.unit * 0.8; font.bold: true }
                        Field { u: w.unit; id: marginPct; objectName: "massMargin"; Layout.preferredWidth: w.unit * 5; placeholderText: "40"; inputMethodHints: Qt.ImhFormattedNumbersOnly }
                        Label { text: qsTr("% on cost"); font.pixelSize: w.unit * 0.8 }
                        Small { u: w.unit; objectName: "massMarginPreview"; text: qsTr("Preview"); onClicked: w.previewAction({ kind: "margin", amount: marginPct.text }) }
                        Label { text: qsTr("Round to:"); font.pixelSize: w.unit * 0.8 }
                        Repeater {   // ILSA's Round to (the manual price uses it too)
                            model: [["none", qsTr("None")], ["5up", qsTr("5 (up)")], ["9up", qsTr("9 (up)")],
                                    ["9near", qsTr("9 (up/down)")], ["5or9up", qsTr("5 or 9 (up)")],
                                    ["49or99up", qsTr(".49 / .99 (up)")]]
                            delegate: Pick {
                                required property var modelData
                                u: w.unit
                                objectName: "massRound-" + modelData[0]
                                text: modelData[1]
                                checked: w.roundTo === modelData[0]
                                onClicked: w.roundTo = modelData[0]
                            }
                        }
                    }
                    RowLayout {
                        spacing: 6
                        Label { text: qsTr("Manual price:"); font.pixelSize: w.unit * 0.8; font.bold: true }
                        Choice { u: w.unit;
                            id: priceHow
                            objectName: "massPriceHow"
                            Layout.preferredWidth: w.unit * 8
                            readonly property var keys: ["add", "percent", "set"]
                            model: [qsTr("Add $ to price"), qsTr("Add % to price"), qsTr("Set price")]
                        }
                        Field { u: w.unit; id: priceAmount; objectName: "massPriceAmount"; Layout.preferredWidth: w.unit * 5; placeholderText: "0.00"; inputMethodHints: Qt.ImhFormattedNumbersOnly }
                        Small { u: w.unit;
                            objectName: "massPricePreview"
                            text: qsTr("Preview")
                            onClicked: w.previewAction({ kind: "price", how: priceHow.keys[priceHow.currentIndex], amount: priceAmount.text })
                        }
                        Label { text: qsTr("(same Round to)"); font.pixelSize: w.unit * 0.7; opacity: 0.7 }
                    }
                }
                // Copy one item's price to the others.
                RowLayout {
                    spacing: 6
                    Label { text: qsTr("Copy the price of (UPC or item #):"); font.pixelSize: w.unit * 0.8 }
                    Field { u: w.unit; id: copyFrom; objectName: "massCopyFrom"; Layout.preferredWidth: w.unit * 12 }
                    Label { text: qsTr("to the chosen items"); font.pixelSize: w.unit * 0.8 }
                    Small { u: w.unit; objectName: "massCopyPreview"; text: qsTr("Preview"); onClicked: w.previewAction({ kind: "copy", from: copyFrom.text, round: "none" }) }
                    Item { Layout.fillWidth: true }
                }
                // Costs.
                RowLayout {
                    spacing: 6
                    Choice { u: w.unit;
                        id: costHow
                        objectName: "massCostHow"
                        Layout.preferredWidth: w.unit * 8
                        readonly property var keys: ["set", "add", "percent"]
                        model: [qsTr("Set cost"), qsTr("Add $ to cost"), qsTr("Add % to cost")]
                    }
                    Field { u: w.unit; id: costAmount; objectName: "massCostAmount"; Layout.preferredWidth: w.unit * 5; placeholderText: "0.00"; inputMethodHints: Qt.ImhFormattedNumbersOnly }
                    Small { u: w.unit;
                        objectName: "massCostPreview"
                        text: qsTr("Preview")
                        onClicked: w.previewAction({ kind: "cost", how: costHow.keys[costHow.currentIndex], amount: costAmount.text, round: "none" })
                    }
                    Label { text: qsTr("A box's singles get their cost from it, as on the card."); font.pixelSize: w.unit * 0.7; opacity: 0.7 }
                    Item { Layout.fillWidth: true }
                }
                // Other fields.
                RowLayout {
                    spacing: 6
                    Choice { u: w.unit;
                        id: fieldPick
                        objectName: "massFieldPick"
                        Layout.preferredWidth: w.unit * 9
                        readonly property var keys: ["category", "taxClass", "soldOut", "noDiscount", "buttonColor"]
                        model: [qsTr("Move to category"), qsTr("Tax"), qsTr("Sold out / for sale"), qsTr("No discounts"), qsTr("Button color")]
                    }
                    Choice { u: w.unit;
                        id: fieldValue
                        objectName: "massFieldValue"
                        visible: fieldPick.currentIndex !== 4
                        Layout.preferredWidth: w.unit * 11
                        readonly property var choices: {
                            switch (fieldPick.keys[fieldPick.currentIndex]) {
                            case "category": return (w.info.categories ?? []).map(c => [c.id, c.name])
                            case "taxClass": return [["food", qsTr("Food")], ["alcohol", qsTr("Alcohol")], ["merchandise", qsTr("Merchandise")], ["room", qsTr("Room")]]
                            case "soldOut": return [["yes", qsTr("Sold out")], ["no", qsTr("For sale")]]
                            default: return [["yes", qsTr("No discounts")], ["no", qsTr("Discounts allowed")]]
                            }
                        }
                        model: choices.map(c => c[1])
                    }
                    Field { u: w.unit;
                        id: colorValue
                        visible: fieldPick.currentIndex === 4
                        Layout.preferredWidth: w.unit * 8
                        placeholderText: qsTr("#2b62b0 (empty: none)")
                    }
                    Small { u: w.unit;
                        objectName: "massFieldPreview"
                        text: qsTr("Preview")
                        onClicked: w.previewAction({ kind: "field", field: fieldPick.keys[fieldPick.currentIndex], round: "none",
                                                     value: fieldPick.currentIndex === 4 ? colorValue.text
                                                          : (fieldValue.choices[fieldValue.currentIndex] ?? [""])[0] })
                    }
                    Item { Layout.fillWidth: true }
                }
                // Other stores: a change set as a file, one from another store, the ones applied here.
                RowLayout {
                    spacing: 6
                    ColumnLayout {
                        Layout.preferredWidth: w.unit * 16
                        spacing: 4
                        Small { u: w.unit;
                            objectName: "massImport"
                            Layout.fillWidth: true
                            text: qsTr("Import a change set…")
                            onClicked: importFile.open()
                        }
                        Label {
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            text: qsTr("Another store's file: its items are found here by UPC and shown first.")
                            font.pixelSize: w.unit * 0.65
                            opacity: 0.7
                        }
                    }
                    ListView {
                        objectName: "massSets"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.preferredHeight: w.touch * 2
                        clip: true
                        spacing: 2
                        model: w.info.sets ?? []
                        delegate: RowLayout {
                            required property var modelData
                            width: ListView.view.width
                            spacing: 6
                            Label {
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                                font.pixelSize: w.unit * 0.7
                                text: modelData.when + " · " + modelData.label + " · " + qsTr("%n change(s)", "", modelData.count)
                                      + " · " + modelData.who + (modelData.from && modelData.from !== w.pos.storeName ? " · " + qsTr("from %1").arg(modelData.from) : "")
                                      + (modelData.undone ? " · " + qsTr("undone") : "")
                            }
                            Small { u: w.unit; text: qsTr("Export"); onClicked: w.zone.controller.exportChangeSet(modelData.id) }
                        }
                        Label {
                            visible: (w.info.sets ?? []).length === 0
                            text: qsTr("No changes applied here yet.")
                            font.pixelSize: w.unit * 0.75
                            opacity: 0.7
                        }
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 6
                Field { u: w.unit; id: whyField; objectName: "massWhy"; Layout.preferredWidth: w.unit * 20; placeholderText: qsTr("Why (optional): kept with the change") }
                Label {
                    visible: !w.canApply
                    text: qsTr("Applying needs an admin (or an admin's PIN).")
                    font.pixelSize: w.unit * 0.75
                    opacity: 0.8
                }
                Item { Layout.fillWidth: true }
                Small { u: w.unit;
                    objectName: "massUndo"
                    visible: !!w.info.last && !w.info.last.undone
                    text: w.info.last ? qsTr("Undo: %1").arg(w.info.last.label) : ""
                    onClicked: w.pos.massUndo()
                }
            }
        }
    }

    FileDialog {
        id: importFile
        title: qsTr("A change set from another store")
        nameFilters: [qsTr("ViewTouch change sets (*.vtchanges.json *.json)"), qsTr("All files (*)")]
        onAccepted: {
            const read = w.zone.controller.readChangeSetFile(selectedFile)
            w.fileError = read.error ?? ""
            if (!read.error) w.pos.massImport(read)
        }
    }

    // --- the preview: old -> new for every item, then Apply or Cancel ---
    Rectangle {
        objectName: "massPreview"
        visible: w.preview !== null
        anchors.fill: parent
        z: 10
        color: "#e6111827"
        MouseArea { anchors.fill: parent }   // (touches don't reach the grid under it)
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: w.unit
            spacing: 6
            Label {
                Layout.fillWidth: true
                color: "white"
                font.pixelSize: w.unit * 1.1
                font.bold: true
                wrapMode: Text.WordWrap
                text: !w.preview ? ""
                    : (w.preview.kind === "import" ? qsTr("From %1: ").arg(w.preview.from) : "") + w.preview.label
            }
            Label {
                objectName: "massPreviewCount"
                Layout.fillWidth: true
                color: "white"
                font.pixelSize: w.unit * 0.9
                wrapMode: Text.WordWrap
                text: !w.preview ? ""
                    : qsTr("%n change(s) to %1 item(s). Nothing is changed until Apply.", "", w.preview.count).arg(w.preview.items)
                      + (w.preview.skippedCount > 0 ? "  " + qsTr("%n left out (below).", "", w.preview.skippedCount) : "")
            }
            ListView {
                objectName: "massPreviewList"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: w.touch * 6
                clip: true
                spacing: 1
                model: w.preview ? w.preview.lines : []
                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    width: ListView.view.width
                    height: w.unit * 1.8
                    color: index % 2 ? "#1f2937" : "#273244"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 6
                        anchors.rightMargin: 6
                        spacing: 6
                        Label { Layout.preferredWidth: w.unit * 8; text: modelData.upc; color: "#cbd5e1"; font.pixelSize: w.unit * 0.7 }
                        Label { Layout.fillWidth: true; text: modelData.item; elide: Text.ElideRight; color: "white"; font.pixelSize: w.unit * 0.7 }
                        Label { Layout.preferredWidth: w.unit * 6; text: modelData.fieldLabel; color: "#cbd5e1"; font.pixelSize: w.unit * 0.7 }
                        Label {   // the price source's price a zone price is made from
                            visible: modelData.base !== undefined
                            text: qsTr("%1 %2 →").arg(w.info.baseLabel ?? "").arg(modelData.base ?? "")
                            color: "#a5f3fc"
                            font.pixelSize: w.unit * 0.7
                        }
                        Label {
                            Layout.preferredWidth: w.unit * 16
                            readonly property bool cash: modelData.field === "price" || modelData.field === "cost"
                            text: (cash && modelData.before !== "" ? w.money : "") + (modelData.before === "" ? "—" : modelData.before)
                                  + "  →  " + (cash && modelData.after !== "" ? w.money : "") + (modelData.after === "" ? "—" : modelData.after)
                            color: "#fde68a"
                            font.pixelSize: w.unit * 0.75
                            font.bold: true
                            horizontalAlignment: Text.AlignRight
                        }
                    }
                }
            }
            Label {
                objectName: "massPreviewSkipped"
                visible: !!w.preview && w.preview.skippedCount > 0
                Layout.fillWidth: true
                Layout.maximumHeight: w.unit * 4
                color: "#f5b940"
                font.pixelSize: w.unit * 0.7
                wrapMode: Text.WordWrap
                elide: Text.ElideRight
                text: !w.preview ? "" : qsTr("Left out: %1").arg(w.preview.skipped.map(s => (s.item || s.upc) + " (" + s.why + ")").join(", "))
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Small { u: w.unit; text: "‹"; visible: !!w.preview && w.preview.pages > 1; enabled: !!w.preview && w.preview.page > 0; onClicked: w.pos.massPreviewPage(w.preview.page - 1) }
                Label {
                    visible: !!w.preview && w.preview.pages > 1
                    color: "white"
                    text: w.preview ? qsTr("Page %1 of %2").arg(w.preview.page + 1).arg(w.preview.pages) : ""
                    font.pixelSize: w.unit * 0.8
                }
                Small { u: w.unit; text: "›"; visible: !!w.preview && w.preview.pages > 1; enabled: !!w.preview && w.preview.page + 1 < w.preview.pages; onClicked: w.pos.massPreviewPage(w.preview.page + 1) }
                Item { Layout.fillWidth: true }
                Label {
                    visible: !w.canApply
                    color: "#cbd5e1"
                    text: qsTr("An admin's PIN will be asked for.")
                    font.pixelSize: w.unit * 0.75
                }
                Small { u: w.unit;
                    objectName: "massApply"
                    text: qsTr("Apply")
                    enabled: !!w.preview && w.preview.count > 0
                    palette.button: "#15803d"; palette.buttonText: "white"
                    onClicked: w.pos.massApply()
                }
                Small { u: w.unit; objectName: "massCancel"; text: qsTr("Cancel"); onClicked: w.pos.massCancel() }
            }
        }
    }

    // Buydowns / Promotions: over the grid; "Tick items in Mass Updates" shows the grid again.
    BuydownsPanel {
        id: buydowns
        visible: false
        anchors.fill: parent
        z: 20
        pos: w.pos
        unit: w.unit
        touch: w.touch
        zoneController: w.zone ? w.zone.controller : null
        onPickItems: visible = false
        onClosed: {
            visible = false
            if (w.pos) { w.pos.buydownsOpen(false); if (w.buydownsWanted) w.pos.want("buydowns", false) }
            w.buydownsWanted = false
        }
    }

    // System Discounts: over the grid too; "Tick items in Mass Updates" shows the grid again.
    SystemDiscountsPanel {
        id: sysDisc
        visible: false
        anchors.fill: parent
        z: 20
        pos: w.pos
        unit: w.unit
        touch: w.touch
        zoneController: w.zone ? w.zone.controller : null
        onPickItems: visible = false
        onClosed: {
            visible = false
            if (w.pos) { w.pos.sysDiscOpen(false); if (w.sysDiscWanted) w.pos.want("systemDiscounts", false) }
            w.sysDiscWanted = false
        }
    }

    KitsPanel {
        id: kits
        visible: false
        anchors.fill: parent
        z: 20
        pos: w.pos
        unit: w.unit
        touch: w.touch
        onPickItems: visible = false
        onClosed: {
            visible = false
            if (w.pos) { w.pos.kitsOpen(false); if (w.kitsWanted) w.pos.want("kits", false) }
            w.kitsWanted = false
        }
    }

    // One cell: this item's cost or price typed here, saved at once (PosService::massSetCell). A box's cost
    // changes its singles' too, as Cost Updates does.
    Popup {
        id: cellPop
        objectName: "massCellPopup"
        property string itemId: ""
        property string field: ""
        property string name: ""
        property string was: ""
        function edit(item, key) {
            itemId = item.id
            field = key
            name = item.name
            was = item[key] ?? ""
            cellField.text = was
            open()
            cellField.forceActiveFocus()
            cellField.selectAll()
        }
        function save() { if (w.pos) w.pos.massSetCell(itemId, field, cellField.text); close() }
        anchors.centerIn: parent
        modal: true
        padding: w.unit
        background: Rectangle { color: "white"; radius: 8; border.color: "#94a3b8" }
        ColumnLayout {
            spacing: 8
            Label {
                text: cellPop.name
                font.pixelSize: w.unit * 0.9
                font.bold: true
                color: "#111827"
            }
            RowLayout {
                spacing: 8
                Label {
                    text: (cellPop.field === "cost" ? qsTr("Cost") : qsTr("Price")) + (cellPop.was !== "" ? "  " + qsTr("(now %1)").arg(w.money + cellPop.was) : "")
                    font.pixelSize: w.unit * 0.8
                    color: "#111827"
                }
                Field {
                    id: cellField
                    u: w.unit
                    objectName: "massCellField"
                    Layout.preferredWidth: w.unit * 8
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    onAccepted: cellPop.save()
                }
                Small { u: w.unit; objectName: "massCellSave"; text: qsTr("Save"); palette.button: "#15803d"; palette.buttonText: "white"; onClicked: cellPop.save() }
                Small { u: w.unit; text: qsTr("Cancel"); onClicked: cellPop.close() }
            }
            Label {
                visible: cellPop.field === "cost"
                text: qsTr("A box's singles get their cost from it. The price stays as it is.")
                font.pixelSize: w.unit * 0.7
                color: "#4b5563"
            }
            Label {
                visible: !(w.info.canApply ?? true)
                text: qsTr("An admin's PIN will be asked for.")
                font.pixelSize: w.unit * 0.7
                color: "#4b5563"
            }
        }
    }

    // Mass Updates > Price zone… (owner 2026-11-26): this store's rule on the prices it takes from its price
    // source (Store Settings > Take retail prices from): + a percent (0: the same) and a rounding. New prices from
    // there get it by themselves; Reapply shows every retail item's price from its base, then Apply.
    Popup {
        id: zonePop
        objectName: "massZonePopup"
        property string round: "none"
        anchors.centerIn: parent
        modal: true
        padding: w.unit
        ColumnLayout {
            spacing: 8
            Label { text: qsTr("Price zone"); font.pixelSize: w.unit; font.bold: true }
            Label {
                text: (w.info.priceSource ?? "") !== ""
                      ? qsTr("Prices come from %1 (%2 received). Costs are never marked up.").arg(w.info.priceSource).arg(w.info.basesKnown ?? 0)
                      : qsTr("This store takes its prices from no other store (Store Settings > Other stores).")
                font.pixelSize: w.unit * 0.75
                wrapMode: Text.WordWrap
                Layout.maximumWidth: w.unit * 34
            }
            RowLayout {
                spacing: 6
                Label { text: qsTr("Zone name"); font.pixelSize: w.unit * 0.8 }
                Field { u: w.unit; id: zoneName; objectName: "massZoneName"; Layout.preferredWidth: w.unit * 10 }
                Label { text: qsTr("+"); font.pixelSize: w.unit * 0.8 }
                Field { u: w.unit; id: zoneMarkup; objectName: "massZoneMarkup"; Layout.preferredWidth: w.unit * 5; inputMethodHints: Qt.ImhFormattedNumbersOnly }
                Label { text: qsTr("%"); font.pixelSize: w.unit * 0.8 }
            }
            RowLayout {
                spacing: 6
                Label { text: qsTr("Round to:"); font.pixelSize: w.unit * 0.8 }
                Repeater {
                    model: [["none", qsTr("None")], ["49or99up", qsTr("Up to the next .49 or .99")]]
                    delegate: Pick {
                        required property var modelData
                        u: w.unit
                        objectName: "massZoneRound-" + modelData[0]
                        text: modelData[1]
                        checked: zonePop.round === modelData[0]
                        onClicked: zonePop.round = modelData[0]
                    }
                }
            }
            RowLayout {
                spacing: 6
                Small { u: w.unit; objectName: "massZoneSave"; text: qsTr("Save")
                        onClicked: w.pos.massSetPriceZone({ name: zoneName.text, markup: zoneMarkup.text, round: zonePop.round }) }
                Small { u: w.unit; objectName: "massZoneReapply"; text: qsTr("Reapply to all retail items now…")
                        onClicked: { w.pos.massSetPriceZone({ name: zoneName.text, markup: zoneMarkup.text, round: zonePop.round });
                                     w.previewAction({ kind: "zone" }); zonePop.close() } }
                Small { u: w.unit; text: qsTr("Close"); onClicked: zonePop.close() }
            }
        }
    }
}
