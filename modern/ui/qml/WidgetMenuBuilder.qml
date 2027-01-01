import QtQuick
import QtQuick.Controls.Fusion
import QtQuick.Dialogs
import QtQuick.Layouts

// Manager -> Menu Builder: the whole menu on one screen. Categories (their
// order, color, meal periods, and what new items in them start with); a
// category's items as tiles, + Add Item; an item's card: name, price,
// category, photo, its choices picked from a list, and what's on it (No,
// Light, Extra, On the side then work everywhere). On a phone, one at a
// time: categories, items, the card.
Item {
    function checkPendingScanAdd() {
        const ctrl = w.zone ? w.zone.controller : null; if (!ctrl) return
        const bc = String(ctrl.widgetState("pendingNewBarcode") ?? "").trim()
        if (bc === "") return
        const tp = String(ctrl.widgetState("pendingNewItemType") ?? "retail").trim()
        ctrl.setWidgetState("pendingNewBarcode", ""); ctrl.setWidgetState("pendingNewItemType", "")
        w.builderScope = (tp === "hospitality" || tp === "event" || tp === "retail") ? tp : "retail"; w.choosingScope = false
        if (typeof w.startNewItem === "function") w.startNewItem(); else { w.editingCategory = false; w.editingItem = true; w.draft = w.newItemDraft ? w.newItemDraft() : {} }
        w.set("upc", bc); w.set("barcodes", bc); w.set("isRetail", tp === "retail"); w.set("isEvent", tp === "event")
        w.set("taxClass", tp === "retail" ? "merchandise" : (tp === "event" ? "room" : "food")); w.set("printer", tp === "hospitality" ? "kitchen" : "")
    }

    id: w
    focus: true
    // Unitech MS912+ Hands-Free Scanner: Jump to existing item if barcode exists, else fill empty UPC
    property string scanBuf: ""
    readonly property Item focusedItem: Window.activeFocusItem   // where a scan goes (scanKey) while the card is open
    property double lastScanKeyMs: 0
    function findExistingItemByBarcode(raw) {
        const c = String(raw ?? "").trim()
        if (c.length < 4) return null
        let c12 = c
        if (/^[0-9]{11}$/.test(c)) {
            let s = 0
            for (let i = 0; i < 11; ++i) s += Number(c[10 - i]) * (i % 2 === 0 ? 3 : 1)
            c12 = c + String((10 - (s % 10)) % 10)
        }
        for (let i = 0; i < w.allItems.length; ++i) {
            const it = w.allItems[i]
            const codes = String(it.barcodes ?? ((it.upc ?? "") + "," + (it.altupc ?? ""))).split(",").map(s => s.trim()).filter(Boolean)
            if (codes.includes(c) || codes.includes(c12)) return it
        }
        return null
    }
    Timer {
        interval: 80
        running: w.visible
        repeat: true
        onTriggered: {
            if (!w.zone || !w.zone.controller) return
            const typedText = w.zone.controller.take("builderType")
            if (typedText) w.typed(String(typedText))
            const scanned = w.zone.controller.take("adminScan")
            if (!scanned) return
            const code = String(scanned).trim()
            if (code === "") return
            // Add Item -> Single in a box: the box's UPC.
            if (addKindDialog.opened && addKindDialog.stage === "box") { addKindDialog.scanned(code); return }
            // A field with the cursor in it on the card (its scanKey: Parent Master UPC): the scan goes there.
            // (The UPC field keeps its way: filled when it's empty, else the item scanned is opened.)
            const f = w.focusedItem
            if (w.editingItem && f && f.scanKey) { w.set(f.scanKey, code); return }
            const existing = w.findExistingItemByBarcode(code)
            if (existing) {
                w.choosingScope = false
                w.builderScope = w.scopeOfItem(existing)
                w.categoryId = existing.family
                w.editItem(existing)
                return
            }
            if (w.editingItem && w.draft && String(w.draft.upc ?? "").trim() === "") {
                w.set("upc", code)
                const combined = [code, (w.draft.altupc ?? "").trim()].filter(Boolean).join(", ")
                w.set("barcodes", combined)
            }
        }
    }

    // Every button a finger's size.
    component TouchButton: MenuTouchButton {}
    property ZoneItem zone
    readonly property PosService pos: zone ? zone.pos : null
    // Menu Builder's own item list (builderItems): the bar and kitchen menu, plus the one price book
    // department open, the item on the card and what the search finds; it comes to a tablet only while
    // this screen shows (PosServer: on request), and is read again only when it changed
    // (builderRevision): a 30,000-item price book stays on the main computer.
    Item {
        visible: false
        readonly property var p: w.pos
        property var asked: null
        function ask() {
            if (asked === p) return
            if (asked) { asked.want("builderItems", false); asked.want("builderTree", false) }
            asked = p
            if (p) { p.want("builderItems", true); p.want("builderTree", true) }
            w.refreshItems()
        }
        onPChanged: ask()
        Component.onCompleted: ask()
        Component.onDestruction: if (asked) { asked.want("builderItems", false); asked.want("builderTree", false) }
    }
    property var allItems: []
    function refreshItems() { allItems = pos ? pos.builderItems.filter(i => !i.modifier) : [] }
    readonly property string builderRevision: pos ? pos.builderRevision : ""
    onBuilderRevisionChanged: refreshItems()
    // The items by id (made once per list, so nothing below walks the whole list for one item).
    readonly property var itemById: {
        const o = {}
        for (const i of allItems) o[i.id] = i
        return o
    }
    // A big price book department opens as a tree (owner, 2026-11-23), like the Labels screen: one level at a
    // time (brand, product group, sub group), its items only on Show Items or at the bottom, at most 300 of
    // them. The main computer sends only that level (builderTree; builderItems has its items).
    readonly property var builderTree: pos && pos.builderTree ? pos.builderTree : ({})
    property var treePath: []          // the level open: [brand, product group, sub group]
    property bool treeShowItems: false // Show Items on it
    readonly property bool treeHere: builderTree.tree === true && builderTree.category === categoryId
    readonly property bool treeLevels: treeHere && builderTree.showingItems !== true   // its next level listed
    readonly property bool treePartial: builderTree.partial === true && builderTree.category === categoryId
    readonly property var treeChildren: treeHere ? (builderTree.children ?? []) : []
    readonly property bool treeCanGoBack: treeHere && (treePath.length > 0 || (treeShowItems && treeChildren.length > 0))
    function treeOpen(name) { treePath = treePath.concat([name]); treeShowItems = false }
    function treeBack() {
        if (treeShowItems && treeChildren.length > 0) { treeShowItems = false; return }
        treePath = treePath.slice(0, -1)
        treeShowItems = false
    }
    onCategoryIdChanged: { treePath = []; treeShowItems = false }
    // A level that's gone meanwhile (a brand renamed): the main computer opened as much of it as is there.
    onBuilderTreeChanged: {
        const t = builderTree
        if (t.tree === true && t.category === categoryId && t.path && t.asked
            && JSON.stringify(t.asked) === JSON.stringify(treePath) && t.path.length < treePath.length)
            treePath = t.path.slice()
    }
    // What this screen shows, told to the main computer (the search a moment after the last key).
    readonly property var builderView: [categoryId, editingItem ? (draft.id ?? "") : "",
                                        editingItem ? (draft.parentUpc ?? "") : "", treePath, treeShowItems, builderScope]
    onBuilderViewChanged: tellView.restart()
    onSearchChanged: tellView.restart()
    function tell() {
        if (w.pos)
            w.pos.setBuilderView(w.builderView[0], w.search, w.builderView[1], w.builderView[2],
                                 { path: w.treePath, showItems: w.treeShowItems, scope: w.builderScope })
    }
    Timer {
        id: tellView
        interval: 250
        onTriggered: w.tell()
    }
    readonly property bool narrow: zone ? zone.narrow : false
    readonly property real zoom: zone ? zone.formZoom(narrow ? 340 : 1180) : 1

    // Every category, and this mode's (owner, 2026-11-23): Retail shows the price book's departments,
    // Hospitality the food and drink, Event the tickets. Each category's kind is on its card.
    readonly property var allCategories: pos ? pos.menuCategories : []
    readonly property var categories: allCategories.filter(c => (c.scope || "hospitality") === builderScope)
    // Its kind (Retail, Hospitality, Event): its category's, else its own marks.
    function scopeOfItem(i) {
        const c = allCategories.find(x => x.id === i.family)
        return c && c.scope ? c.scope : i.isEvent ? "event" : i.isRetail ? "retail" : "hospitality"
    }
    // Typed on a keyboard with nothing to type into (Main.qml passes letters as "builderType"): the
    // letters so far go to the first of this mode's categories whose name starts with them, a moment
    // after the typing stops (owner 2026-11-24: "type a letter to go to a category like PREMIUM CIGARS").
    // A pause of more than a second starts over. Not while a card is open (its changes would be lost).
    property string typeAhead: ""
    property double typeAheadAt: 0
    function typeAheadMatch(t) {
        const u = t.toUpperCase()
        const cs = categories
        return cs.find(c => c.name.toUpperCase().startsWith(u))
            ?? cs.find(c => c.name.toUpperCase().split(/\s+/).some(word => word.startsWith(u)))
            ?? null
    }
    function typed(text) {
        if (choosingScope || cardOpen || mode !== "menu") return
        const now = Date.now()
        typeAhead = (now - typeAheadAt > 1000 ? "" : typeAhead) + text
        typeAheadAt = now
        const c = typeAheadMatch(typeAhead)
        if (c) {
            categoryFilter = ""
            const at = listedCategories.findIndex(x => x.id === c.id)
            if (at >= 0) categoryList.positionViewAtIndex(at, ListView.Contain)
            typeAheadOpen.target = c.id
            typeAheadOpen.restart()
        }
        typeAheadClear.restart()
    }
    Timer {
        id: typeAheadOpen
        property string target: ""
        interval: 350
        onTriggered: if (target !== "" && !w.cardOpen && target !== w.categoryId) w.pickCategory(target)
    }
    Timer { id: typeAheadClear; interval: 1500; onTriggered: w.typeAhead = "" }

    // The category list (the right-hand panel when no card is open; on a phone, the first page),
    // narrowed by its filter box.
    property string categoryFilter: ""
    readonly property var listedCategories: {
        const t = categoryFilter.trim().toLowerCase()
        return t === "" ? categories : categories.filter(c => c.name.toLowerCase().includes(t))
    }
    // Moved before or after another of this mode's categories (its place among all of them).
    function moveCategoryNextTo(id, otherId) {
        const to = allCategories.findIndex(c => c.id === otherId)
        if (to >= 0 && otherId !== id) pos.moveCategoryTo(id, to)
    }
    readonly property bool cardOpen: editingItem || editingCategory || editingGroup
    readonly property bool categoriesRight: !narrow && mode === "menu" && !cardOpen
    onBuilderScopeChanged: {
        categoryFilter = ""
        if (!categories.some(c => c.id === categoryId))
            categoryId = categories.length ? categories[0].id : ""
    }
    readonly property var groups: pos ? pos.choiceGroups.filter(g => !g.own) : []
    readonly property var periods: pos ? pos.mealPeriods : []
    readonly property var stations: pos ? pos.kitchenStations.filter(s => !s.printer) : []
    readonly property var printers: pos ? pos.kitchenStations.filter(s => s.printer) : []
    readonly property var taxes: [{ id: "food", name: qsTr("Food") }, { id: "alcohol", name: qsTr("Alcohol") },
                                  { id: "merchandise", name: qsTr("Merchandise") }, { id: "room", name: qsTr("Room") }]

    // What's chosen, and the card being edited.
    property string categoryId: ""
    readonly property var category: allCategories.find(c => c.id === categoryId) ?? null
    property bool choosingScope: true
    property string builderScope: "hospitality"
    readonly property bool eventMode: builderScope === "event"   // "hospitality" | "retail"
    readonly property bool retailMode: builderScope === "retail"
    // The open category's items (a big department's: the ones of the level shown only, not what the
    // search or the card brought along).
    readonly property var items: {
        if (treePartial) {
            if (treeLevels) return []
            const shown = new Set(builderTree.shownIds ?? [])
            return allItems.filter(i => i.family === categoryId && shown.has(i.id))
        }
        return allItems.filter(i => i.family === categoryId)
    }
    property string itemId: ""        // "" + editingItem: a new one
    property bool editingItem: false
    property bool editingCategory: false
    property bool editingGroup: false
    property string mode: "menu"          // menu | choices (Choice Groups)
    readonly property var editedGroup: editingGroup && draft.id ? (pos ? pos.choiceGroups.find(g => g.id === draft.id) : null) : null
    property var draft: ({})
    property string stage: "categories"   // a phone: categories | items | card
    // Dragging an item tile or a category (hold, then drag): which, and where to.
    property string dragId: ""
    property int dropIndex: -1
    // An item dragged onto a category on the left: moved there.
    property string dropCategory: ""
    property int listScroll: 0
    Timer {
        interval: 30
        repeat: true
        running: w.dragId !== "" && w.listScroll !== 0
        onTriggered: categoryList.contentY = Math.max(0, Math.min(categoryList.contentHeight - categoryList.height,
                                                                  categoryList.contentY + 14 * w.listScroll))
    }
    // Select: several items, then one change for all of them.
    property bool selecting: false
    property bool preview: false
    property var selected: []
    function toggleSelected(id) {
        selected = selected.includes(id) ? selected.filter(x => x !== id) : selected.concat([id])
    }
    function changeSelected(changes) {
        pos.changeMenuItems(selected, changes)
    }

    Component.onCompleted: { Qt.callLater(w.checkPendingScanAdd); 
        if (categories.length) categoryId = categories[0].id
        // Sent from the order screen's quick card (All Settings…): that item.
        const open = zone && zone.controller ? zone.controller.take("menuBuilderOpen") : undefined
        if (open) {
            const i = allItems.find(x => x.id === open || x.name.toLowerCase() === String(open).toLowerCase())
            const direct = zone.controller.take("menuBuilderFromCoach") === true
            if (i) {
                // From the profit coach (Change the Price…, Open It), Mass Updates: straight to the item, in its mode.
                if (direct) {
                    choosingScope = false
                    builderScope = scopeOfItem(i)
                }
                categoryId = i.family
                editItem(i)
                // Change the Price…: the new price filled in, not saved.
                const price = zone.controller.take("menuBuilderPrice")
                if (price !== undefined) set("price", String(price))
            } else {
                waitingFor = String(open)   // not here yet (31,000 items still coming): opened when it is
                waitingDirect = direct
            }
            return
        }
        // A card left unsaved when this page was left: back as it was.
        const k = zone && zone.controller ? zone.controller.take("menuBuilder") : undefined
        if (k) {
            mode = k.mode
            if (k.categoryId) categoryId = k.categoryId
            draft = k.draft
            itemId = k.draft.id ?? ""
            returnToItem = k.returnToItem ?? null
            editingItem = k.editingItem
            editingCategory = k.editingCategory
            editingGroup = k.editingGroup
            stage = "card"
        }
    }
    Component.onDestruction: {
        if (zone && zone.controller)
            zone.controller.keep("menuBuilder", unsaved()
                ? { mode: mode, categoryId: categoryId, draft: draft, returnToItem: returnToItem,
                    editingItem: editingItem, editingCategory: editingCategory, editingGroup: editingGroup }
                : undefined)
    }
    // A new category, once saved, is the one shown.
    property string waitingForCategory: ""
    onCategoriesChanged: {
        const added = waitingForCategory === "" ? null
                    : categories.find(c => c.name.toLowerCase() === waitingForCategory.toLowerCase())
        if (added) {
            waitingForCategory = ""
            pickCategory(added.id)
            Qt.callLater(() => categoryList.positionViewAtIndex(listedCategories.findIndex(c => c.id === added.id), ListView.Contain))
        } else if ((!category || !categories.some(c => c.id === categoryId)) && !editingItem && categories.length) {
            categoryId = categories[0].id   // gone, or moved to another mode
        }
    }

    function copy(o) { return JSON.parse(JSON.stringify(o)) }
    // The open card's item as saved.
    readonly property var savedItem: editingItem && draft.id ? (allItems.find(i => i.id === draft.id) ?? null) : null
    function pickCategory(id) {
        categoryId = id   // chosen items stay chosen (Select works across categories)
        editingItem = false
        editingCategory = false
        stage = "items"
    }
    function editCategory(c) {
        returnToItem = null
        draft = categoryDraft(c)
        editingCategory = true
        editingItem = false
        stage = "card"
    }
    function itemDraft(i) {
        return i ? { id: i.id, name: i.name, price: i.priceValue.toFixed(2), family: i.family, image: i.image,
                     groups: i.groups.slice(), onIt: i.onIt.join(", "), available: i.availableSet,
                     kioskHide: i.kioskHide, description: i.description, favorite: i.favorite, noDiscount: i.noDiscount === true,
                     allergens: (i.allergens ?? []).slice(), kitchenName: i.kitchenName, number: i.number, barcodes: i.barcodes ?? "", upc: i.upc ?? ((i.barcodes ?? "").split(",")[0] ?? "").trim(), altupc: i.altupc ?? (i.barcodes ?? "").split(",").slice(1).join(", ").trim(), cost: i.cost ?? "", basePriceText: i.basePriceText ?? "", parentUpc: i.parentUpc ?? "", packSize: i.packSize ?? "", parentUnit: i.parentUnit ?? "", singleUnit: i.singleUnit ?? "", isRetail: i.isRetail ?? w.retailMode, isEvent: i.isEvent ?? w.eventMode,
                     length: i.length ?? "", ringGauge: i.ringGauge ?? "", ringGauge2: i.ringGauge2 ?? "",
                     abv: i.abv ?? "", pourOz: i.pourOz ?? "",
                     scanMaker: i.scanMaker ?? "", scanCategory: i.scanCategory ?? "", scanUom: i.scanUom ?? "", scanUnits: i.scanUnits ?? "",
                     buttonColor: i.buttonColor, prepMinutes: i.prepMinutes ? String(i.prepMinutes) : "",
                     takeoutPrice: i.takeoutPrice, periodPrices: Object.assign({}, i.periodPrices),
                     taxClass: i.taxClass, printer: i.printer, station: i.station,
                     section: i.section ?? "", breakBefore: i.breakBefore ?? "" }
                 : { id: "", name: "", price: "", family: categoryId, image: "", groups: [], onIt: "",
                     available: true, kioskHide: false, description: "", favorite: false, allergens: [],
                     noDiscount: category ? category.noDiscount === true : false,
                     kitchenName: "", number: "", barcodes: "", upc: "", altupc: "", cost: "", parentUpc: "", packSize: "", parentUnit: "", singleUnit: "", isRetail: w.retailMode, isEvent: w.eventMode,
                     length: "", ringGauge: "", ringGauge2: "", abv: "", pourOz: "", buttonColor: "", prepMinutes: "", takeoutPrice: "", periodPrices: {},
                     scanMaker: "", scanCategory: "", scanUom: "", scanUnits: "",
                     section: "", breakBefore: "",
                     // what its category's items start with
                     taxClass: w.retailMode ? "merchandise" : (category ? (category.taxClass || "food") : "food"),
                     printer: w.retailMode ? "" : (category ? (category.printer || "kitchen") : "kitchen"), station: category ? category.station : "" }
    }
    function categoryDraft(c) {
        return c ? { id: c.id, name: c.name, color: c.color, periods: c.periods.slice(), printer: c.printer,
                     station: c.station, taxClass: c.taxClass, buttonSize: c.buttonSize ?? "", photos: c.photos === true,
                     hidePrice: c.hidePrice === true, shades: c.shades === true, noDiscount: c.noDiscount === true,
                     preferential: c.preferential === true,
                     retailOnly: c.retailOnly === true, scope: c.scope || "hospitality" }
                 : { id: "", name: "", color: StoreColors.starters[categories.length % StoreColors.starters.length], periods: [],
                     printer: w.retailMode ? "" : "kitchen", station: "", taxClass: w.retailMode ? "merchandise" : "food",
                     buttonSize: "", photos: false, hidePrice: false, shades: false,
                     noDiscount: false, preferential: false, retailOnly: w.retailMode, scope: w.builderScope }
    }
    function groupDraft(g) {
        const kind = !g ? "one" : g.max === 1 ? "one" : g.max === 0 ? "any" : "upTo"
        return g ? { id: g.id, name: g.name, kind: kind, upTo: g.max > 1 ? g.max : 3, required: g.min > 0,
                     atLeast: Math.max(1, g.min), askHow: g.askHow, options: g.options.map(o => ({ name: o.name,
                     price: o.price ? o.price.toFixed(2) : "", included: o.included, kitchenName: o.kitchenName,
                     sizePrices: Object.assign({}, o.sizePrices ?? {}) })) }
                 : { id: "", name: "", kind: "one", upTo: 3, required: true, atLeast: 1, askHow: false,
                     options: [{ name: "", price: "", included: false }, { name: "", price: "", included: false }] }
    }
    // Unsaved changes on the open card? Compared with what's saved, the way
    // the store reads it ("3.5" is 3.50; groups and periods in any order).
    function same(a, b) {
        const norm = v => {
            // A list kept through the controller (keep/take) comes back as
            // Qt's list, not a JavaScript Array (Qt 6.12): either is a list.
            if (Array.isArray(v) || (v !== null && typeof v === "object" && typeof v.length === "number")) {
                const n = Array.from(v, norm)
                return n.every(x => typeof x === "string") ? n.slice().sort() : n
            }
            if (v && typeof v === "object") {
                const o = {}
                for (const k of Object.keys(v).sort()) {
                    const n = norm(v[k])
                    if (n !== "") o[k] = n
                }
                return o
            }
            if (typeof v === "string") {
                const t = v.trim()
                if (t !== "" && !isNaN(Number(t.replace(",", ".")))) return String(Number(t.replace(",", ".")))
                return t.split(",").map(x => x.trim()).filter(x => x).join(",")
            }
            return v === undefined || v === null ? "" : v
        }
        return JSON.stringify(norm(a)) === JSON.stringify(norm(b))
    }
    function unsaved() {
        // A new one already saved: it's there by its name now.
        const named = list => !draft.id && (draft.name ?? "").trim() !== ""
                              && list.some(x => x.name.toLowerCase() === draft.name.trim().toLowerCase())
        if ((editingItem && named(allItems)) || (editingCategory && named(allCategories)) || (editingGroup && named(allGroups)))
            return false
        if (editingItem) {
            const saved = draft.id ? allItems.find(i => i.id === draft.id) : null
            if (draft.id && !saved) return false   // removed meanwhile
            const fresh = itemDraft(saved)
            if (!draft.id)
                for (const k of ["family", "taxClass", "printer", "station"]) fresh[k] = draft[k]
            // No Parent UPC: the count in it isn't kept, so it isn't a change (owner 2026-11-30: a box's link
            // taken off and saved still said "Not saved yet").
            if (String(draft.parentUpc ?? "").trim() === "" && String(fresh.parentUpc ?? "").trim() === "")
                fresh.packSize = draft.packSize
            return !same(fresh, draft)
        }
        if (editingCategory) {
            const saved = draft.id ? allCategories.find(c => c.id === draft.id) : null
            if (draft.id && !saved) return false
            const fresh = categoryDraft(saved)
            if (!draft.id) fresh.color = draft.color
            return !same(fresh, draft)
        }
        if (editingGroup) {
            const saved = draft.id ? allGroups.find(g => g.id === draft.id) : null
            if (draft.id && !saved) return false
            return !same(groupDraft(saved), draft)
        }
        return false
    }
    // Before leaving the open card for another: keep or drop its changes.
    function leave(then) {
        if (unsaved()) {
            leaveDialog.then = then
            leaveDialog.open()
        } else {
            then()
        }
    }
    // A problem from the menu check: straight to what to fix.
    function openProblem(p) {
        if (p.item) {
            const i = w.allItems.find(x => x.id === p.item)
            if (i) { w.mode = "menu"; w.builderScope = w.scopeOfItem(i); w.choosingScope = false; w.categoryId = i.family; w.editItem(i) }
        } else if (p.group) {
            const g = w.allGroups.find(x => x.id === p.group)
            if (g) w.editGroup(g)
        } else if (p.category) {
            const c = w.allCategories.find(x => x.id === p.category)
            if (c) { w.mode = "menu"; w.builderScope = c.scope || "hospitality"; w.choosingScope = false; w.categoryId = c.id; w.editCategory(c) }
        }
    }
    function saveCard() {
        if (editingItem) saveItem()
        else if (editingCategory) saveCategoryCard()
        else if (editingGroup) saveGroupCard()
    }
    function saveCategoryCard() {
        // Moved to another kind: its items go with it, asked first ("Move 1,830 items to Retail?").
        const saved = draft.id ? allCategories.find(x => x.id === draft.id) : null
        if (saved && (saved.scope || "hospitality") !== draft.scope && saved.count > 0 && !moveKindDialog.asked) {
            moveKindDialog.count = saved.count
            moveKindDialog.open()
            return
        }
        const moved = moveKindDialog.asked
        moveKindDialog.asked = false
        const c = copy(draft)
        if (!c.id)
            waitingForCategory = c.name.trim()
        pos.saveCategory(c)
        if (!c.id || moved)
            editingCategory = false   // (moved: it's in the other mode now)
    }
    function saveGroupCard() {
        const g = groupRecord()
        if (!g.id)
            waitingForGroup = g.name.trim()
        pos.saveChoiceGroup(g)
    }
    // + New Choice Group on an item's card: back to the item afterwards.
    property var returnToItem: null
    function backToItem(groupId) {
        const d = returnToItem
        returnToItem = null
        if (!d) return
        if (groupId && !d.groups.includes(groupId))
            d.groups.push(groupId)
        mode = "menu"
        if (d.family) categoryId = d.family
        draft = d
        itemId = d.id
        editingGroup = false
        editingCategory = false
        editingItem = true
        stage = "card"
    }
    function editItem(i) {
        returnToItem = null
        draft = itemDraft(i)
        itemId = i ? i.id : ""
        addKind = ""
        costTyped = false
        editingItem = true
        editingCategory = false
        stage = "card"
    }
    // + Add Item (owner 2026-11-24). Retail asks first: a box or carton (parent), a single that comes in a
    // box (child: its box is asked for next), or a single with no box. Hospitality and Event don't ask.
    // The new card opens with the cursor in its UPC field, for a scan.
    property string addKind: ""        // the new card's: parent | child | single ("": not asked)
    property bool boxFirst: false      // Add the box first: once the box is saved, back to the single
    property bool costTyped: false     // the cost typed by hand: not worked out from the box any more
    onEditingItemChanged: if (!editingItem) boxFirst = false
    function startAdd() {
        if (retailMode) addKindDialog.ask()
        else editItem(null)
    }
    function startNewItem() { editItem(null) }   // (a scan of an unknown code, from the order screens)
    function startNew(kind, upc) {
        editItem(null)
        addKind = kind
        if (upc) { set("upc", upc); set("barcodes", upc) }
        focusUpc()
    }
    // A single in a box: Parent Master UPC filled in; its own UPC next, then how many come in the box.
    function startChild(box) {
        editItem(null)
        addKind = "child"
        const d = copy(draft)
        d.child = true
        d.parentUpc = box.upc
        d.packSize = ""
        draft = d
        focusUpc()
    }
    // The box isn't an item yet: its card first (with the UPC typed or scanned), then back to the single.
    function addBoxFirst(typed) {
        const code = /^[0-9]{4,}$/.test(typed)
        startNew("parent", code ? typed : "")
        if (!code && typed !== "") set("name", typed)
        boxFirst = true
    }
    function backToSingle(box) {
        const upc = String(box.upc ?? (String(box.barcodes ?? "").split(",")[0] ?? "")).trim()
        if (upc !== "") {
            startChild({ id: box.id, name: box.name, upc: upc, price: box.price })
        } else {
            addKindDialog.askBox()   // (its UPC wasn't kept: the box asked for again)
        }
    }
    function focusUpc() {
        moreOpen = true
        focusUpcSoon.restart()
    }
    Timer {
        id: focusUpcSoon
        interval: 80
        onTriggered: {
            if (!w.editingItem) return
            const p = upcField.mapToItem(cardColumn, 0, 0)
            cardFlick.contentY = Math.max(0, Math.min(cardFlick.contentHeight - cardFlick.height, p.y - 80))
            upcField.forceActiveFocus()
        }
    }
    // The box this single comes in (by Parent Master UPC), when it's an item here.
    // The on hand's units when none are typed: a box of cigars (box / ea), else a carton (ctn / pk).
    readonly property var unitDefaults: {
        const words = (String(parentItem ? parentItem.name : "") + " " + String(category ? category.name : "")).toLowerCase()
        if (words.indexOf("carton") >= 0 || words.indexOf("ctn") >= 0 || words.indexOf("cigarette") >= 0) return ["ctn", "pk"]
        return words.indexOf("box") >= 0 || words.indexOf("cigar") >= 0 ? ["box", "ea"] : ["ctn", "pk"]
    }
    // The singles that come in this item (their Parent UPC is one of its barcodes; owner 2026-11-30: the child's
    // UPC on the box's card, a button to go to it and back).
    readonly property var childItems: {
        if (!editingItem || !(draft.id ?? "")) return []
        const strip = c => String(c ?? "").trim().replace(/^0+/, "")
        const mine = (String(draft.upc ?? "") + "," + String(draft.altupc ?? "")).split(",").map(strip).filter(c => c.length >= 4)
        if (mine.length === 0) return []
        return allItems.filter(x => x.id !== draft.id && mine.indexOf(strip(x.parentUpc)) >= 0)
    }
    function goToItem(item) {
        if (item) leave(() => { categoryId = item.family; editItem(item) })
    }
    readonly property var parentItem: editingItem && String(draft.parentUpc ?? "").trim() !== ""
                                      ? findExistingItemByBarcode(draft.parentUpc) : null
    onParentItemChanged: childCost()
    // A single's cost: the box's cost / how many come in it, once both are known (still changeable).
    function childCost() {
        if (!editingItem || costTyped || !parentItem) return
        if (addKind !== "child" && String(draft.cost ?? "").trim() !== "") return
        const count = parseInt(draft.packSize ?? "")
        const boxCost = Number(parentItem.cost || 0)
        if (!(count >= 1) || !(boxCost > 0)) return
        const cost = (boxCost / count).toFixed(2)
        if (cost === String(draft.cost ?? "")) return
        set("cost", cost)
        const m = parseFloat(targetMarginInput.text)
        if (targetMarginInput.text.trim() !== "" && m >= 0 && m < 100)
            set("price", (Number(cost) / (1.0 - m / 100.0)).toFixed(2))
    }
    // The retail price book is an admin's (owner 2026-11-24): everything can be looked at; a change asks for
    // an admin's PIN (the main computer's approval, as for voids). Sold Out / For Sale stays a manager's.
    readonly property bool mayPriceBook: pos ? pos.permissions.includes("pricebook") : false
    readonly property bool priceBookLocked: retailMode && !mayPriceBook
    // A choice group: its rule in words (how many; required), its options as rows.
    function editGroup(g) {
        draft = groupDraft(g)
        mode = "choices"
        editingGroup = true
        editingItem = false
        editingCategory = false
        stage = "card"
    }
    function setOption(i, key, value) {
        const d = copy(draft)
        d.options[i][key] = value
        draft = d
    }
    // The sizes the store's items come in (Small, Large…), each once.
    readonly property var sizeNames: {
        const out = []
        for (const i of allItems)
            for (const z of (i.sizes ?? []))
                if (!out.some(n => n.toLowerCase() === z.name.toLowerCase())) out.push(z.name)
        return out
    }
    function setSizePrice(i, size, value) {
        const d = copy(draft)
        d.options[i].sizePrices = Object.assign({}, d.options[i].sizePrices ?? {})
        d.options[i].sizePrices[size.toLowerCase()] = value
        draft = d
    }
    function moveOption(i, by) {
        const d = copy(draft)
        const j = i + by
        if (j < 0 || j >= d.options.length) return
        const t = d.options[i]; d.options[i] = d.options[j]; d.options[j] = t
        draft = d
    }
    function groupRecord() {
        const d = draft
        const max = d.kind === "one" ? 1 : d.kind === "upTo" ? Math.max(2, Number(d.upTo) || 2) : 0
        const min = !d.required ? 0 : d.kind === "any" ? Math.max(1, Number(d.atLeast) || 1) : 1
        return { id: d.id, name: d.name, min: min, max: max, askHow: d.askHow, options: d.options }
    }
    property string waitingForGroup: ""
    readonly property var allGroups: pos ? pos.choiceGroups : []
    onAllGroupsChanged: {
        if (waitingForGroup === "")
            return
        const added = allGroups.find(g => g.name.toLowerCase() === waitingForGroup.toLowerCase())
        if (added) {
            waitingForGroup = ""
            if (returnToItem) {
                backToItem(added.id)
                return
            }
            editGroup(added)
            Qt.callLater(() => groupList.positionViewAtIndex(groups.findIndex(g => g.id === added.id), ListView.Contain))
        }
    }
    function setPeriodPrice(period, value) {
        const p = Object.assign({}, draft.periodPrices ?? {})
        p[period] = value
        set("periodPrices", p)
    }
    // The card's More settings, open or not (stays so from item to item).
    property bool moreOpen: false
    // Find an item anywhere on the menu (its name, or its number).
    property string search: ""
    // The main computer searches (its index: this mode's categories, a UPC looked up, at most 200);
    // until its answer comes, what this screen has.
    readonly property bool foundByServer: builderTree.found !== undefined && builderTree.search === search.trim()
    readonly property var found: {
        const t = search.trim().toLowerCase()
        if (t === "") return []
        if (foundByServer)
            return builderTree.found.map(id => itemById[id]).filter(i => i !== undefined)
        const mine = new Set(categories.map(c => c.id))   // this mode's categories only
        return allItems.filter(i => mine.has(i.family) && (i.name.toLowerCase().includes(t) || (i.number !== "" && i.number === t))).slice(0, 30)
    }
    // Like…: another item's choices, what's on it, allergens, kitchen and
    // tax, kitchen time and color (not its name, price, number or photo).
    function copyFrom(i) {
        const d = copy(draft)
        Object.assign(d, { groups: i.groups.slice(), onIt: i.onIt.join(", "), allergens: (i.allergens ?? []).slice(),
                           printer: i.printer, station: i.station, taxClass: i.taxClass,
                           prepMinutes: i.prepMinutes ? String(i.prepMinutes) : "", buttonColor: i.buttonColor })
        draft = d
    }
    function set(key, value) {
        const d = copy(draft)
        d[key] = value
        draft = d
    }
    function toggleIn(key, value) {
        const list = (draft[key] ?? []).slice()
        const at = list.indexOf(value)
        if (at >= 0) list.splice(at, 1); else list.push(value)
        set(key, list)
    }
    // A new item, once saved, is the one shown.
    property string waitingFor: ""
    property bool waitingDirect: false   // straight to it, in its mode, past the mode choice
    // Duplicate: the item that wasn't there before is the one shown.
    property var idsBefore: null
    property string syncPrice: ""
    onAllItemsChanged: {
        if (syncPrice !== "" && editingItem && draft.id === syncPrice) {
            const i = allItems.find(x => x.id === syncPrice)
            if (i) set("price", i.priceValue.toFixed(2))
            syncPrice = ""
        }
        if (idsBefore) {
            const copy = allItems.find(i => !idsBefore.includes(i.id))
            if (copy) {
                idsBefore = null
                categoryId = copy.family
                editItem(copy)
            }
            return
        }
        if (waitingFor === "")
            return
        // (By id too: Mass Updates sends the item's id; owner 2026-11-30, it showed the mode choice instead.)
        const added = allItems.find(i => i.id === waitingFor || i.name.toLowerCase() === waitingFor.toLowerCase())
        if (added) {
            waitingFor = ""
            if (waitingDirect) {
                waitingDirect = false
                choosingScope = false
                builderScope = scopeOfItem(added)
            }
            categoryId = added.family
            const backToSingle = boxFirst
            editItem(added)
            // Add the box first: the box is saved, so on to the single in it (after this change is
            // through: the list is still being rebuilt here).
            if (backToSingle) {
                boxFirst = false
                const box = added
                Qt.callLater(() => w.backToSingle(box))
            }
        }
    }
    // Import…, Starter… and + Category open and close with each touch (a second touch closes what the
    // first opened). Import and choosing a starter menu, once started, ignore a second touch for 2
    // seconds: with a big price book the screen is slow, and touches made meanwhile arrive all at once.
    property var lastTaps: ({})
    function once(key) {
        const now = Date.now()
        if (now - (lastTaps[key] ?? 0) < 2000)
            return false
        lastTaps[key] = now
        return true
    }
    function saveItem() {
        // Only Sold Out / For Sale changed (a manager without the price book): only that is sent.
        if (priceBookLocked && savedItem) {
            const fresh = itemDraft(savedItem)
            fresh.available = draft.available
            if (same(fresh, draft)) {
                pos.saveMenuItemCard({ id: savedItem.id, name: savedItem.name, available: draft.available })
                return
            }
        }
        const card = copy(draft)
        if (card.id === "") {
            waitingFor = card.name.trim()
            // The screen's list holds the open category only (a price book is too big for all of it):
            // open the new item's own category, so the new item comes into the list and the card
            // turns into it (Save, not Add). 2026-11-06: added to PREMIUM CIGARS while another
            // category was open, the card kept saying "Add" and a second tap said it's on the menu.
            if (card.family && card.family !== categoryId)
                categoryId = card.family
        }
        pos.saveMenuItemCard(card)
    }

    Item {
        width: w.width / w.zoom
        height: w.height / w.zoom
        scale: w.zoom
        transformOrigin: Item.TopLeft

        // Older stores: meal pages with category buttons placed by hand.
        Rectangle {
            id: handBuilt
            objectName: "builderHandBuilt"
            visible: w.zone && w.zone.controller ? w.zone.controller.menuScreensHandBuilt : false
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
            height: visible ? handBuiltRow.implicitHeight + 20 : 0
            radius: 8
            color: "#4a3a14"
            RowLayout {
                id: handBuiltRow
                anchors.fill: parent
                anchors.margins: 10
                spacing: 12
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    font.pixelSize: 15
                    text: qsTr("Your menu pages have buttons placed by hand, so new items and categories don't show up on them. Switch them to fill themselves from the menu? You'll see them in the page editor first, to Save or Undo.")
                }
                TouchButton {
                    objectName: "builderSwitchScreens"
                    highlighted: true
                    text: qsTr("Switch to Self-Filling")
                    onClicked: w.zone.controller.switchToSelfFillingMenu()
                }
            }
        }

        RowLayout {
            anchors { left: parent.left; right: parent.right; top: handBuilt.bottom; bottom: parent.bottom; margins: 8 }
            spacing: 12

            // --- categories ---
            ColumnLayout {
                visible: !w.editingItem && (!w.narrow || w.stage === "categories")
                Layout.preferredWidth: w.narrow ? -1 : 270
                Layout.fillWidth: w.narrow
                Layout.fillHeight: true
                spacing: 8
                TouchButton {
                    objectName: "builderScopeToggle"
                    Layout.fillWidth: true
                    implicitHeight: 44
                    palette.button: w.retailMode ? "#1f4e5f" : w.eventMode ? "#461b57" : "#3a2e5f"
                    text: w.retailMode ? qsTr("🏷️ Retail Inventory Mode (Switch…)")
                        : w.eventMode ? qsTr("🎟️ Events Mode (Switch…)") : qsTr("🍽️ Hospitality F&B Mode (Switch…)")
                    onClicked: w.leave(() => { w.editingItem = false; w.editingCategory = false; w.choosingScope = true })
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    TouchButton {
                        objectName: "builderModeMenu"
                        Layout.fillWidth: true
                        text: qsTr("Menu")
                        highlighted: w.mode === "menu"
                        onClicked: w.leave(() => { w.returnToItem = null; w.mode = "menu"; w.editingGroup = false })
                    }
                    TouchButton {
                        objectName: "builderModeChoices"
                        Layout.fillWidth: true
                        text: qsTr("Choice Groups")
                        highlighted: w.mode === "choices"
                        onClicked: w.leave(() => { w.mode = "choices"; w.editingItem = false; w.editingCategory = false; w.selecting = false; w.selected = [] })
                    }
                }
                // Ready to go? What would trip up service. And the last change, taken back.
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    TouchButton {
                        objectName: "builderCheck"
                        readonly property var problems: w.pos ? w.pos.menuProblems : []
                        readonly property int serious: problems.filter(p => p.serious).length
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        // Half the width with Undo beside it: shorter.
                        text: serious ? qsTr("⚠ %n to fix", "", serious)
                                      : undoButton.visible ? qsTr("✓ Ready")
                                      : problems.length ? qsTr("✓ Ready (%n note(s))", "", problems.length) : qsTr("✓ Ready to go")
                        palette.button: serious ? "#7a2e2e" : "#1f5f3a"
                        onClicked: checkDialog.open()
                    }
                    // (The card open closes: what it shows may be gone.)
                    TouchButton {
                        id: undoButton
                        objectName: "builderUndo"
                        visible: !!w.pos && w.pos.menuUndoText !== ""
                        Layout.fillWidth: true
                        Layout.preferredWidth: 1
                        font.pixelSize: 14
                        text: qsTr("↶ Undo") + "\n" + (w.pos ? w.pos.menuUndoText : "")
                        onClicked: {
                            w.editingItem = false
                            w.editingCategory = false
                            w.editingGroup = false
                            w.returnToItem = null
                            w.stage = w.mode === "choices" ? "categories" : "items"
                            w.pos.undoMenuChange()
                        }
                    }
                }
                // Anywhere on the menu: its name or number.
                TextField {
                    objectName: "builderSearch"
                    visible: w.mode === "menu"
                    Layout.fillWidth: true
                    implicitHeight: 48
                    font.pixelSize: 16
                    placeholderText: qsTr("🔍 Find an item (name or number)")
                    text: w.search
                    onTextEdited: w.search = text
                    inputMethodHints: Qt.ImhNoPredictiveText
                }
                ListView {
                    id: foundList
                    objectName: "builderFound"
                    visible: w.mode === "menu" && w.search.trim() !== ""
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 6
                    model: w.found
                    delegate: Rectangle {
                        required property var modelData
                        id: foundRow
                        objectName: "builderFound-" + modelData.id
                        width: foundList.width
                        height: 64
                        radius: 8
                        color: w.editingItem && w.itemId === modelData.id ? "#2b3a52" : "#232933"
                        readonly property var cat: w.categories.find(c => c.id === modelData.family)
                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 10
                            Rectangle { width: 18; height: 40; radius: 4; color: foundRow.cat ? foundRow.cat.color || "#4a5260" : "#4a5260" }
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 0
                                Label { text: modelData.name; font.pixelSize: 18; font.bold: true; elide: Text.ElideRight; Layout.fillWidth: true }
                                Label {
                                    text: (foundRow.cat ? foundRow.cat.name + "  ·  " : "")
                                          + (modelData.availableSet ? modelData.price : qsTr("sold out"))
                                          + (modelData.number !== "" ? "  ·  #" + modelData.number : "")
                                    font.pixelSize: 13
                                    opacity: 0.7
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                const item = modelData, b = w
                                b.leave(() => { b.categoryId = item.family; b.editItem(item) })
                            }
                        }
                    }
                    Label {
                        anchors.centerIn: parent
                        visible: w.found.length === 0
                        text: qsTr("Nothing on the menu by that name.")
                        opacity: 0.6
                    }
                    // At most 200 found: the first ones, and a word to type more.
                    footer: Label {
                        objectName: "builderFoundNote"
                        width: foundList.width
                        visible: w.foundByServer && text !== ""
                        height: visible ? implicitHeight + 8 : 0
                        topPadding: 8
                        wrapMode: Text.WordWrap
                        text: w.builderTree.foundNote ?? ""
                        color: "#f5b940"
                        font.pixelSize: 14
                    }
                }
                // Choice groups: every one, its rule and who uses it.
                ListView {
                    id: groupList
                    objectName: "builderGroups"
                    visible: w.mode === "choices"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 6
                    model: w.groups
                    delegate: Rectangle {
                        required property var modelData
                        objectName: "builderGroupRow-" + modelData.id
                        width: groupList.width
                        height: 64
                        radius: 8
                        color: w.editingGroup && w.draft.id === modelData.id ? "#2b3a52" : "#232933"
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 0
                            Label { text: modelData.name; font.pixelSize: 18; font.bold: true; elide: Text.ElideRight; Layout.fillWidth: true }
                            Label {
                                text: modelData.rule + "  ·  " + qsTr("%n option(s)", "", modelData.options.length)
                                      + "  ·  " + qsTr("used by %n", "", modelData.usedBy.length)
                                font.pixelSize: 13
                                opacity: 0.7
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                const group = modelData, b = w
                                b.leave(() => b.editGroup(group))
                            }
                        }
                    }
                }
                TouchButton {
                    objectName: "builderAddGroup"
                    visible: w.mode === "choices"
                    Layout.fillWidth: true
                    text: qsTr("+ Choice Group")
                    onClicked: w.leave(() => { w.returnToItem = null; w.editGroup(null) })
                }
                // The categories: here on a phone (and beside a category's card); on a wide screen with no
                // card open, the whole right-hand panel (owner, 2026-11-23: more than two at a time).
                Item {
                    id: leftCategorySlot
                    visible: w.mode === "menu" && w.search.trim() === "" && !w.categoriesRight
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    ColumnLayout {
                        id: categoryPanel
                        objectName: "builderCategoryPanel"
                        parent: w.categoriesRight ? rightCategorySlot : leftCategorySlot
                        anchors.fill: parent
                        spacing: 8
                        Label {
                            objectName: "builderCategoryPanelTitle"
                            visible: w.categoriesRight
                            Layout.fillWidth: true
                            text: (w.retailMode ? qsTr("Retail categories") : w.eventMode ? qsTr("Event categories")
                                                                           : qsTr("Hospitality categories"))
                                  + "  ·  " + w.categories.length + (w.typeAhead !== "" ? "   ⌨ " + w.typeAhead.toUpperCase() : "")
                            font.pixelSize: 20
                            font.bold: true
                            elide: Text.ElideRight
                        }
                        TextField {
                            objectName: "builderCategoryFilter"
                            Layout.fillWidth: true
                            implicitHeight: 44
                            font.pixelSize: 15
                            placeholderText: qsTr("Filter categories")
                            text: w.categoryFilter
                            onTextEdited: w.categoryFilter = text
                            inputMethodHints: Qt.ImhNoPredictiveText
                        }
                        Label {
                            visible: w.listedCategories.length === 0
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            opacity: 0.6
                            text: w.categories.length === 0 ? qsTr("No categories in this mode yet: + Category.")
                                                            : qsTr("No category by that name.")
                        }
                        ListView {
                            id: categoryList
                            interactive: w.dragId === ""
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            spacing: 6
                            model: w.listedCategories
                            delegate: Rectangle {
                                required property var modelData
                                required property int index
                                objectName: "builderCategory-" + modelData.id
                                width: categoryList.width
                                height: 64
                                radius: 8
                                color: modelData.id === w.categoryId ? "#2b3a52" : "#232933"
                                border.color: modelData.id === w.categoryId ? "#4c8dff" : "transparent"
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 10
                                    Rectangle { width: 18; height: 40; radius: 4; color: modelData.color || "#4a5260" }
                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 0
                                        Label { text: modelData.name; font.pixelSize: 18; font.bold: true; elide: Text.ElideRight; Layout.fillWidth: true }
                                        Label {
                                            text: qsTr("%n item(s)", "", modelData.count) + "  ·  "
                                                  + (modelData.periods.length === 0 ? qsTr("all day")
                                                     : modelData.periods.map(p => (w.periods.find(x => x.id === p) ?? { name: p }).name).join(", "))
                                            font.pixelSize: 13
                                            opacity: 0.7
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                        }
                                    }
                                }
                                // An item dragged onto it.
                                Rectangle {
                                    objectName: "builderDropOn-" + modelData.id
                                    anchors.fill: parent
                                    visible: w.dropCategory === modelData.id
                                    color: "#33f5b940"
                                    radius: parent.radius
                                    border.color: "#f5b940"
                                    border.width: 4
                                }
                                Rectangle {
                                    anchors.fill: parent
                                    visible: w.dragId !== "" && w.dropIndex === index && w.dragId !== modelData.id && w.mode === "menu"
                                    color: "transparent"
                                    radius: parent.radius
                                    border.color: "#f5b940"
                                    border.width: 4
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    pressAndHoldInterval: 350
                                    property bool dragging: false
                                    preventStealing: dragging
                                    onClicked: {
                                        const id = modelData.id, b = w
                                        b.leave(() => b.pickCategory(id))
                                    }
                                    onPressAndHold: m => {
                                        dragging = true
                                        w.dragId = modelData.id
                                        ghost.text = modelData.name
                                        ghost.color = modelData.color || "#4a5260"
                                        moved(m)
                                    }
                                    function moved(m) {
                                        const p = mapToItem(categoryList, m.x, m.y)
                                        w.dropIndex = categoryList.indexAt(p.x + categoryList.contentX, p.y + categoryList.contentY)
                                        const g = mapToItem(ghost.parent, m.x, m.y)
                                        ghost.x = g.x - ghost.width / 2
                                        ghost.y = g.y - ghost.height / 2
                                    }
                                    onPositionChanged: m => { if (dragging) moved(m) }
                                    onReleased: {
                                        if (!dragging) return
                                        dragging = false
                                        const to = w.dropIndex
                                        const id = w.dragId
                                        w.dragId = ""
                                        w.dropIndex = -1
                                        if (to >= 0 && w.listedCategories[to] && w.listedCategories[to].id !== id)
                                            w.moveCategoryNextTo(id, w.listedCategories[to].id)
                                    }
                                    onCanceled: { dragging = false; w.dragId = ""; w.dropIndex = -1 }
                                }
                            }
                        }
                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            TouchButton {
                                objectName: "builderAddCategory"
                                Layout.fillWidth: true
                                text: qsTr("+ Category")
                                // Open: a new category's card; touched again (that card still open): closed.
                                onClicked: {
                                    if (w.editingCategory && w.draft && !w.draft.id) {
                                        w.leave(() => { w.editingCategory = false; w.stage = "items" })
                                        return
                                    }
                                    w.leave(() => w.editCategory(null))
                                }
                            }
                            TouchButton {
                                objectName: "builderThemes"
                                Layout.preferredWidth: 44
                                text: "🎨"
                                ToolTip.visible: hovered
                                ToolTip.text: qsTr("Colors for every category at once")
                                onClicked: themeDialog.open()
                            }
                            // Up or down among this mode's categories.
                            TouchButton {
                                objectName: "builderCategoryUp"
                                Layout.preferredWidth: 44
                                text: "▲"
                                readonly property int at: w.categories.findIndex(c => c.id === w.categoryId)
                                enabled: at > 0
                                onClicked: w.moveCategoryNextTo(w.categoryId, w.categories[at - 1].id)
                            }
                            TouchButton {
                                objectName: "builderCategoryDown"
                                Layout.preferredWidth: 44
                                text: "▼"
                                readonly property int at: w.categories.findIndex(c => c.id === w.categoryId)
                                enabled: at >= 0 && at < w.categories.length - 1
                                onClicked: w.moveCategoryNextTo(w.categoryId, w.categories[at + 1].id)
                            }
                        }
                    }
                }
                Item {   // (the list is on the right: the keys below stay at the bottom)
                    visible: w.mode === "menu" && w.search.trim() === "" && w.categoriesRight
                    Layout.fillHeight: true
                }
                // Many at once: from a spreadsheet, or a starter menu; the
                // printed menu. One row, or two when the words are longer
                // (Spanish) than the keys.
                GridLayout {
                    visible: w.mode === "menu"
                    Layout.fillWidth: true
                    columnSpacing: 6
                    rowSpacing: 6
                    // (Each label and its padding: a key's own minimum is wider than needed.)
                    function room(k) { return k.implicitContentWidth + k.leftPadding + k.rightPadding }
                    columns: room(importKey) + room(exportKey) + room(startersKey) + room(printKey)
                             + 3 * columnSpacing <= width ? 4 : 2
                    TouchButton {
                        id: importKey
                        objectName: "builderImport"
                        font.pixelSize: 13
                        leftPadding: 2
                        rightPadding: 2
                        Layout.fillWidth: true
                        Layout.preferredWidth: implicitWidth
                        text: qsTr("Import…")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("A spreadsheet saved as CSV, or another store's menu")
                        onClicked: {   // open; touched again: closed
                            if (importFile.visible || importDialog.visible) {
                                importFile.close()
                                importDialog.close()
                            } else {
                                importFile.open()
                            }
                        }
                    }
                    TouchButton {
                        id: exportKey
                        objectName: "builderExport"
                        font.pixelSize: 13
                        leftPadding: 2
                        rightPadding: 2
                        Layout.fillWidth: true
                        Layout.preferredWidth: implicitWidth
                        text: qsTr("Export")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("The whole menu as a file, for Import… at another store")
                        onClicked: w.zone.controller.exportMenu()
                    }
                    TouchButton {
                        id: startersKey
                        objectName: "builderTemplates"
                        font.pixelSize: 13
                        leftPadding: 2
                        rightPadding: 2
                        Layout.fillWidth: true
                        Layout.preferredWidth: implicitWidth
                        text: qsTr("Starter…")
                        onClicked: templateDialog.visible ? templateDialog.close() : templateDialog.open()   // open / closed
                    }
                    TouchButton {
                        id: printKey
                        objectName: "builderPrintMenu"
                        font.pixelSize: 13
                        leftPadding: 2
                        rightPadding: 2
                        Layout.fillWidth: true
                        Layout.preferredWidth: implicitWidth
                        text: qsTr("Print…")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("The menu with today's prices as a PDF, to print or hand out")
                        onClicked: w.leave(() => printDialog.open())
                    }
                }
            }

            // --- the category's items ---
            ColumnLayout {
                visible:  !w.editingItem && (!w.narrow || w.stage === "items") && w.mode === "menu"
                Layout.preferredWidth: w.narrow ? -1 : 430
                Layout.fillWidth: w.narrow
                Layout.fillHeight: true
                spacing: 8
                // The category's name: beside its keys, or above them when
                // it's too long to read there.
                TextMetrics {
                    id: categoryName
                    font.pixelSize: 22
                    font.bold: true
                    text: w.category ? w.category.name : ""
                }
                Label {
                    objectName: "builderCategoryNameAbove"
                    visible: !categoryHeader.nameFits && text !== ""
                    Layout.fillWidth: true
                    text: categoryName.text
                    font: categoryName.font
                    elide: Text.ElideRight
                }
                RowLayout {
                    id: categoryHeader
                    readonly property bool nameFits: categoryName.advanceWidth + 12
                        <= width - (backKey.visible ? backKey.implicitWidth + spacing : 0)
                           - pricesKey.implicitWidth - severalKey.implicitWidth - editCategoryKey.implicitWidth - 3 * spacing
                    Layout.fillWidth: true
                    // (In a big department's tree: up one level first.)
                    TouchButton {
                        id: backKey
                        objectName: "builderBack"
                        visible: w.narrow || w.treeCanGoBack
                        text: w.treeCanGoBack ? qsTr("‹ Back") : qsTr("‹ Categories")
                        onClicked: {
                            if (w.treeCanGoBack) w.treeBack()
                            else w.stage = "categories"
                        }
                    }
                    Label {
                        Layout.fillWidth: true
                        text: categoryHeader.nameFits ? categoryName.text : ""
                        font.pixelSize: 22
                        font.bold: true
                        elide: Text.ElideRight
                    }
                    TouchButton {
                        id: pricesKey
                        objectName: "builderPrices"
                        visible: !!w.category
                        text: qsTr("Prices…")
                        onClicked: w.leave(() => pricesDialog.open())
                    }
                    TouchButton {
                        id: severalKey
                        objectName: "builderAddSeveral"
                        visible: !!w.category
                        text: qsTr("Add Several…")
                        onClicked: severalDialog.open()
                    }
                    TouchButton {
                        id: editCategoryKey
                        objectName: "builderEditCategory"
                        visible: !!w.category
                        text: qsTr("Edit Category")
                        onClicked: w.leave(() => w.editCategory(w.category))
                    }
                }
                Label {
                    objectName: "builderPriceBookNote"
                    visible: w.priceBookLocked
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Price book changes need an admin. You can look at everything; a change asks for an admin's PIN. Sold Out and For Sale are yours.")
                    color: "#f5b940"
                    font.pixelSize: 13
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Label {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: w.selecting ? qsTr("Touch the items to change together. To change one item or add one, touch Done.")
                            : w.treePartial ? (w.items.length > 0 && !w.narrow ? qsTr("Hold one and drag it onto a category to move it.") : "")
                            : w.items.length > 1 ? (w.narrow ? qsTr("Hold one and drag it to move it (the order screen follows).")
                                                             : qsTr("Hold one and drag it to move it, or onto a category."))
                            : ""
                        opacity: 0.6
                        font.pixelSize: 13
                    }
                    // The order screen's buttons, as they'll look.
                    TouchButton {
                        objectName: "builderPreview"
                        visible: !!w.category && w.items.length > 0 && !w.selecting
                        implicitHeight: 44
                        font.pixelSize: 14
                        checkable: true
                        checked: w.preview
                        highlighted: checked
                        text: qsTr("👁 Preview")
                        onClicked: w.preview = checked
                    }
                    TouchButton {
                        objectName: "builderSelect"
                        visible: !!w.category && w.items.length > 0
                        implicitHeight: 44
                        font.pixelSize: 14
                        highlighted: w.selecting
                        text: w.selecting ? qsTr("Done") : qsTr("Select…")
                        onClicked: {
                            if (w.selecting) {
                                w.selecting = false
                                w.selected = []
                            } else {
                                const b = w
                                b.leave(() => { b.editingItem = false; b.editingCategory = false; b.selecting = true; b.selected = [] })
                            }
                        }
                    }
                }
                // Prices set to change later.
                Button {
                    objectName: "builderPriceChanges"
                    readonly property var list: w.pos ? w.pos.priceChanges : []
                    visible: list.length > 0
                    Layout.fillWidth: true
                    implicitHeight: 40
                    font.pixelSize: 14
                    text: list.length === 1 ? "⏰ " + list[0].label + "  ·  " + list[0].when
                                            : "⏰ " + qsTr("%n price changes set for later", "", list.length)
                    onClicked: w.leave(() => pricesDialog.open())
                }
                // What to do with the chosen ones.
                Flow {
                    objectName: "builderSelectBar"
                    visible: w.selecting
                    Layout.fillWidth: true
                    spacing: 6
                    Label {
                        height: 44
                        verticalAlignment: Text.AlignVCenter
                        text: qsTr("%n chosen", "", w.selected.length)
                        font.bold: true
                        font.pixelSize: 15
                    }
                    TouchButton {
                        objectName: "builderSelectAll"
                        implicitHeight: 44
                        font.pixelSize: 14
                        readonly property bool all: w.items.length > 0 && w.items.every(i => w.selected.includes(i.id))
                        text: all ? qsTr("None") : qsTr("All")
                        onClicked: {
                            const here = w.items.map(i => i.id)
                            w.selected = all ? w.selected.filter(id => !here.includes(id))
                                             : w.selected.concat(here.filter(id => !w.selected.includes(id)))
                        }
                    }
                    TouchButton {
                        objectName: "builderSelectMove"
                        implicitHeight: 44
                        font.pixelSize: 14
                        enabled: w.selected.length > 0
                        text: qsTr("Move to…")
                        onClicked: moveSeveral.open()
                    }
                    TouchButton {
                        objectName: "builderSelectColor"
                        implicitHeight: 44
                        font.pixelSize: 14
                        enabled: w.selected.length > 0
                        text: qsTr("Color…")
                        onClicked: colorSeveral.open()
                    }
                    TouchButton {
                        objectName: "builderSelectSoldOut"
                        implicitHeight: 44
                        font.pixelSize: 14
                        enabled: w.selected.length > 0
                        text: qsTr("Sold Out")
                        onClicked: w.changeSelected({ available: false })
                    }
                    TouchButton {
                        objectName: "builderSelectForSale"
                        implicitHeight: 44
                        font.pixelSize: 14
                        enabled: w.selected.length > 0
                        text: qsTr("For Sale")
                        onClicked: w.changeSelected({ available: true })
                    }
                    TouchButton {   // Mass Updates with these ticked (prices, costs, fields; shown first)
                        objectName: "builderSelectMass"
                        implicitHeight: 44
                        font.pixelSize: 14
                        enabled: w.selected.length > 0
                        text: qsTr("Mass update…")
                        onClicked: {
                            w.zone.controller.keep("massUpdates", { ids: w.selected, scope: w.builderScope || "retail" })
                            w.zone.controller.jumpTo("mass-updates")
                        }
                    }
                    TouchButton {
                        objectName: "builderSelectRemove"
                        implicitHeight: 44
                        font.pixelSize: 14
                        enabled: w.selected.length > 0
                        text: qsTr("Remove…")
                        onClicked: removeSeveral.open()
                    }
                }
                // A big department: where in its tree (Category › Brand › …), and what's shown.
                Label {
                    objectName: "builderTreePath"
                    visible: w.treeHere && w.treePath.length > 0
                    Layout.fillWidth: true
                    text: w.treePath.join("  ›  ")
                    font.pixelSize: 16
                    font.bold: true
                    elide: Text.ElideMiddle
                }
                Label {
                    objectName: "builderTreeNote"
                    visible: w.treeHere && text !== ""
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: w.builderTree.note ?? ""
                    color: "#f5b940"
                    font.pixelSize: 14
                }
                // Its next level (brands, then product groups, sub groups), each with how many items,
                // and Show Items for everything on this level.
                ListView {
                    id: treeList
                    objectName: "builderTreeLevels"
                    visible: w.treeLevels
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 6
                    model: w.treeLevels ? w.treeChildren : []
                    header: Column {
                        width: treeList.width
                        spacing: 6
                        bottomPadding: 6
                        TouchButton {
                            objectName: "builderTreeShowItems"
                            width: parent.width
                            text: qsTr("Show Items (%1)").arg(Number(w.builderTree.count ?? 0).toLocaleString(Qt.locale(), "f", 0))
                            onClicked: w.treeShowItems = true
                        }
                        Label {
                            text: w.builderTree.levelTitle ?? ""
                            visible: text !== ""
                            font.pixelSize: 15
                            opacity: 0.7
                        }
                    }
                    delegate: Rectangle {
                        required property var modelData
                        objectName: "builderTreeLevel-" + modelData.name
                        width: treeList.width
                        height: 56
                        radius: 8
                        color: "#232933"
                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 10
                            spacing: 10
                            Label {
                                Layout.fillWidth: true
                                text: modelData.name
                                font.pixelSize: 18
                                font.bold: true
                                elide: Text.ElideRight
                            }
                            Label {
                                text: Number(modelData.count).toLocaleString(Qt.locale(), "f", 0) + "  ›"
                                font.pixelSize: 15
                                opacity: 0.7
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: w.treeOpen(modelData.name)
                        }
                    }
                }
                // Preview: this category on the order screen (its menu area, scaled down).
                Rectangle {
                    objectName: "builderPreviewPane"
                    visible: w.preview && !w.selecting && !w.treeLevels
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    color: "#14171c"
                    radius: 8
                    clip: true
                    readonly property real design: 1300
                    MenuButtons {
                        width: parent.design
                        height: parent.height * parent.design / Math.max(1, parent.width)
                        scale: parent.width / parent.design
                        transformOrigin: Item.TopLeft
                        items: w.items
                        category: w.category ?? ({})
                        categories: w.categories
                        pos: w.pos
                        onItemTapped: item => {
                            const b = w
                            b.leave(() => b.editItem(item))
                        }
                    }
                }
                GridView {
                    id: itemGrid
                    visible: !w.preview || w.selecting || w.treeLevels
                    interactive: w.dragId === ""
                    Layout.fillWidth: true
                    // (Under a tree's level list: just + Add Item.)
                    Layout.fillHeight: !w.treeLevels
                    Layout.preferredHeight: w.treeLevels ? cellHeight : -1
                    clip: true
                    // Retail: one item to a row, name on the left and price on the right, so the price
                    // book's long names show (owner 2026-11-23). Food and drink keep two tiles to a row.
                    readonly property bool rows: w.retailMode
                    cellWidth: rows ? width : width / 2
                    cellHeight: rows ? 64 : 96
                    model: [{ add: true }].concat(w.items)
                    delegate: Item {
                        required property var modelData
                        required property int index
                        width: itemGrid.cellWidth
                        height: itemGrid.cellHeight
                        Rectangle {
                            objectName: modelData.add ? "builderAddItem" : "builderItem-" + modelData.id
                            anchors.fill: parent
                            anchors.margins: 4
                            radius: 10
                            readonly property string tint: modelData.add ? "#1f5f3a"
                                                          : (modelData.buttonColor || (w.category ? w.category.color : "") || "#343c49")
                            color: tint
                            opacity: modelData.add ? (w.selecting ? 0.35 : 1) : modelData.availableSet ? 1 : 0.5   // + Add Item waits for Done
                            readonly property bool marked: !modelData.add && (w.selecting ? w.selected.includes(modelData.id)
                                                                                           : w.editingItem && w.itemId === modelData.id)
                            border.color: marked ? "#f5b940" : Qt.darker(tint, 1.3)
                            border.width: marked ? 4 : 1
                            RowLayout {
                                visible: itemGrid.rows
                                anchors { fill: parent; leftMargin: 14; rightMargin: 14 }
                                spacing: 12
                                Label {
                                    Layout.fillWidth: true
                                    text: modelData.add ? qsTr("+ Add Item") : modelData.name
                                    horizontalAlignment: modelData.add ? Text.AlignHCenter : Text.AlignLeft
                                    color: StoreColors.ink(parent.parent.tint)
                                    font.pixelSize: 18
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Label {
                                    visible: !modelData.add
                                    text: modelData.add ? "" : (modelData.section ? modelData.section + "  ·  " : "")
                                                               + (modelData.availableSet ? modelData.price : qsTr("sold out"))
                                    color: StoreColors.ink(parent.parent.tint)
                                    opacity: 0.85
                                    font.pixelSize: 17
                                }
                            }
                            Column {
                                visible: !itemGrid.rows
                                anchors.centerIn: parent
                                width: parent.width - 16
                                Label {
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    text: modelData.add ? qsTr("+ Add Item") : modelData.name
                                    color: StoreColors.ink(parent.parent.tint)
                                    font.pixelSize: 18
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                Label {
                                    width: parent.width
                                    horizontalAlignment: Text.AlignHCenter
                                    visible: !modelData.add
                                    text: modelData.add ? "" : (modelData.section ? modelData.section + "  ·  " : "")
                                                               + (modelData.availableSet ? modelData.price : qsTr("sold out"))
                                    color: StoreColors.ink(parent.parent.tint)
                                    opacity: 0.8
                                    font.pixelSize: 15
                                }
                            }
                            // Outlined: where a dragged item will go.
                            Rectangle {
                                anchors.fill: parent
                                visible: w.dragId !== "" && !modelData.add && w.dropIndex === index && w.dragId !== modelData.id
                                color: "transparent"
                                radius: parent.radius
                                border.color: "#f5b940"
                                border.width: 4
                            }
                            MouseArea {
                                anchors.fill: parent
                                enabled: !!w.category
                                pressAndHoldInterval: 350
                                property bool dragging: false
                                preventStealing: dragging
                                onClicked: {
                                    if (w.selecting) {
                                        if (!modelData.add) w.toggleSelected(modelData.id)
                                        return
                                    }
                                    // Taken now: after a Save in the prompt this tile (and
                                    // what it can see) may be gone.
                                    const item = modelData.add ? null : modelData, b = w
                                    b.leave(() => item ? b.editItem(item) : b.startAdd())
                                }
                                // Held: dragged to another place in the category, or onto another.
                                onPressAndHold: m => {
                                    if (modelData.add || w.selecting) return
                                    dragging = true
                                    w.dragId = modelData.id
                                    ghost.text = modelData.name
                                    ghost.color = parent.tint
                                    moved(m)
                                }
                                function moved(m) {
                                    const p = mapToItem(itemGrid, m.x, m.y)
                                    w.dropIndex = itemGrid.indexAt(p.x + itemGrid.contentX, p.y + itemGrid.contentY)
                                    // Over the categories: onto one.
                                    const c = mapToItem(categoryList, m.x, m.y)
                                    const onList = categoryList.visible && c.x >= 0 && c.y >= 0 && c.x < categoryList.width && c.y < categoryList.height
                                    // Near its top or bottom: it scrolls, for categories out of view.
                                    const overColumn = categoryList.visible && c.x >= 0 && c.x < categoryList.width
                                    w.listScroll = !overColumn ? 0 : c.y < 48 ? -1 : c.y > categoryList.height - 48 ? 1 : 0
                                    const at = onList ? categoryList.indexAt(c.x + categoryList.contentX, c.y + categoryList.contentY) : -1
                                    w.dropCategory = at >= 0 && w.listedCategories[at].id !== w.categoryId ? w.listedCategories[at].id : ""
                                    if (w.dropCategory !== "") w.dropIndex = -1
                                    const g = mapToItem(ghost.parent, m.x, m.y)
                                    ghost.x = g.x - ghost.width / 2
                                    ghost.y = g.y - ghost.height / 2
                                }
                                onPositionChanged: m => { if (dragging) moved(m) }
                                onReleased: {
                                    if (!dragging) return
                                    dragging = false
                                    // Cleared first: the move rebuilds the tiles (this one too).
                                    const to = w.dropIndex - 1   // the first tile is + Add Item
                                    const id = w.dragId, onto = w.dropCategory, name = modelData.name
                                    w.dragId = ""
                                    w.dropIndex = -1
                                    w.dropCategory = ""
                                    w.listScroll = 0
                                    if (onto !== "")
                                        w.pos.saveMenuItemCard({ id: id, name: name, family: onto })
                                    else if (!w.treePartial && to >= 0 && to < w.items.length && w.items[to].id !== id)   // (not among some of a big department's)
                                        w.pos.moveMenuItemTo(id, to)
                                }
                                onCanceled: { dragging = false; w.dragId = ""; w.dropIndex = -1; w.dropCategory = ""; w.listScroll = 0 }
                            }
                            // Chosen (Select).
                            Rectangle {
                                visible: w.selecting && !modelData.add && w.selected.includes(modelData.id)
                                anchors.top: parent.top
                                anchors.right: parent.right
                                anchors.margins: 6
                                width: 30; height: 30; radius: 15
                                color: "#f5b940"
                                Label { anchors.centerIn: parent; text: "✓"; color: "#14171c"; font.bold: true; font.pixelSize: 18 }
                            }
                        }
                    }
                }
            }

            // --- the card: an item, or a category ---
            Rectangle {
                visible: !w.narrow || w.stage === "card"
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: 10
                color: "#1c2129"
                // The categories, when no card is open (a wide screen).
                Item {
                    id: rightCategorySlot
                    anchors.fill: parent
                    anchors.margins: 14
                    visible: w.categoriesRight
                }
                Label {
                    anchors.centerIn: parent
                    visible: !w.cardOpen && !w.categoriesRight
                    width: parent.width - 40
                    wrapMode: Text.WordWrap
                    horizontalAlignment: Text.AlignHCenter
                    text: w.mode === "choices" ? qsTr("Touch a choice group to change it, or + Choice Group.")
                        : w.selecting ? qsTr("Touch items to choose them (in any category), then move, color, sell out or remove them together.")
                        : qsTr("Touch an item to change it, or + Add Item.")
                    opacity: 0.6
                    font.pixelSize: 18
                }

                Flickable {
                    id: cardFlick
                    objectName: "builderCard"
                    Timer {
                        id: moreScroll
                        property real top: 0
                        interval: 30
                        onTriggered: cardFlick.contentY = Math.max(0, Math.min(cardFlick.contentHeight - cardFlick.height, top))
                    }
                    anchors { left: parent.left; right: parent.right; top: parent.top; bottom: cardButtons.top; margins: 14 }
                    visible: w.editingItem || w.editingCategory || w.editingGroup
                    clip: true
                    contentHeight: cardColumn.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    // The bar is the card's sibling, held to its right edge: attached to the card
                    // (its child), Qt left it where it first was when this panel widened as the card
                    // opened (owner 2026-11-23: a scroll bar drawn in the middle of the card).
                    ScrollBar.vertical: cardBar

                    ColumnLayout {
                        id: cardColumn
                        width: cardFlick.width - cardBar.room
                        spacing: 10

                        TouchButton { visible: w.narrow; text: qsTr("‹ Back"); onClicked: w.stage = w.mode === "choices" ? "categories" : "items" }
                        // A wide screen: this panel shows the categories again once the card is closed.
                        TouchButton {
                            objectName: "builderCardCategories"
                            visible: !w.narrow && w.mode === "menu" && w.editingCategory
                            text: qsTr("‹ Categories")
                            onClicked: w.leave(() => { w.editingCategory = false; w.stage = "items" })
                        }

                        // --- an item ---
                        ColumnLayout {
                            visible: w.editingItem
                            Layout.fillWidth: true
                            spacing: 10
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 12
                                TouchButton {
                                    objectName: "builderBackToItems"
                                    implicitHeight: 44
                                    font.pixelSize: 15
                                    text: qsTr("‹ Back to Catalog")
                                    onClicked: w.leave(() => { w.editingItem = false; w.stage = "items" })
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: (w.draft.isRetail ?? w.retailMode)
                                          ? (w.draft.id ? qsTr("Retail POS Item Maintenance — ") + (w.draft.name || "") : qsTr("New Retail Inventory Item"))
                                          : (w.draft.id ? w.draft.name || "" : qsTr("New Item"))
                                    font.pixelSize: 22
                                    font.bold: true
                                    elide: Text.ElideRight
                                }
                                TouchButton {
                                    objectName: "builderLike"
                                    implicitHeight: 44
                                    font.pixelSize: 14
                                    text: qsTr("Copy From Item…")
                                    onClicked: likeDialog.open()
                                }
                            }
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 10
                                rowSpacing: 8
                                Label { text: qsTr("Name") }
                                TextField {
                                    objectName: "builderName"
                                    Layout.fillWidth: true
                                    text: w.draft.name ?? ""
                                    placeholderText: qsTr("e.g. Fish Tacos")
                                    onTextEdited: w.set("name", text)
                                }
                                                                // Item Classification Radio Buttons: Retail / F&B / Event
                                Label { text: qsTr("Classification"); font.bold: true }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 20

                                    RadioButton {
                                        id: rbRetail
                                        text: qsTr("🏷️ Retail")
                                        font.pixelSize: 15
                                        checked: Boolean(w.draft.isRetail)
                                        onToggled: {
                                            if (checked) {
                                                w.set("isRetail", true)
                                                w.set("isEvent", false)
                                                w.set("taxClass", "merchandise")
                                                w.set("printer", "")
                                            }
                                        }
                                    }

                                    RadioButton {
                                        id: rbFNB
                                        text: qsTr("🍽️ F&B")
                                        font.pixelSize: 15
                                        checked: !Boolean(w.draft.isRetail) && !Boolean(w.draft.isEvent)
                                        onToggled: {
                                            if (checked) {
                                                w.set("isRetail", false)
                                                w.set("isEvent", false)
                                                w.set("taxClass", "food")
                                                w.set("printer", "kitchen")
                                            }
                                        }
                                    }

                                    RadioButton {
                                        id: rbEvent
                                        text: qsTr("🎟️ Event")
                                        font.pixelSize: 15
                                        checked: Boolean(w.draft.isEvent)
                                        onToggled: {
                                            if (checked) {
                                                w.set("isRetail", false)
                                                w.set("isEvent", true)
                                                w.set("taxClass", "room")
                                                w.set("printer", "")
                                            }
                                        }
                                    }
                                }

                                // Cost, Target Margin %, and Retail Price Calculation
                                Label { text: qsTr("Pricing & Margin"); font.bold: true }
                                // The price source's price (a store that takes its prices from another: "BH price: $10.49").
                                Label {
                                    objectName: "builderBasePrice"
                                    visible: text !== ""
                                    text: w.draft.basePriceText ?? ""
                                    color: "#0e7490"
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 12

                                    ColumnLayout {
                                        Layout.preferredWidth: 150
                                        Label { text: qsTr("Unit Cost ($)") }
                                        TextField {
                                            id: costInput
                                            objectName: "builderCost"
                                            Layout.fillWidth: true
                                            text: w.draft.cost ?? ""
                                            placeholderText: "0.00"
                                            inputMethodHints: Qt.ImhFormattedNumbersOnly
                                            onTextEdited: {
                                                w.costTyped = true
                                                w.set("cost", text)
                                                if (targetMarginInput.text.trim() !== "") {
                                                    const c = parseFloat(text) || 0
                                                    const m = parseFloat(targetMarginInput.text) || 0
                                                    if (c > 0 && m >= 0 && m < 100) {
                                                        const p = c / (1.0 - (m / 100.0))
                                                        w.set("price", p.toFixed(2))
                                                    }
                                                }
                                            }
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.preferredWidth: 150
                                        Label { text: qsTr("Target Margin (%)") }
                                        TextField {
                                            id: targetMarginInput
                                            objectName: "builderMargin"
                                            Layout.fillWidth: true
                                            placeholderText: "e.g. 50"
                                            inputMethodHints: Qt.ImhFormattedNumbersOnly
                                            onTextEdited: {
                                                const m = parseFloat(text) || 0
                                                const c = parseFloat(costInput.text) || 0
                                                if (c > 0 && m >= 0 && m < 100) {
                                                    const p = c / (1.0 - (m / 100.0))
                                                    w.set("price", p.toFixed(2))
                                                }
                                            }
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.preferredWidth: 150
                                        Label { text: qsTr("Retail Price ($)") }
                                        TextField {
                                            id: priceInput
                                            objectName: "builderPrice"
                                            Layout.fillWidth: true
                                            text: w.draft.price ?? ""
                                            placeholderText: "0.00"
                                            inputMethodHints: Qt.ImhFormattedNumbersOnly
                                            onTextEdited: w.set("price", text)
                                            // Follows the card's price when something else sets it (Target Margin,
                                            // Price check's Use; owner 2026-12-04: Use changed the price but the
                                            // box kept showing the old one), but not while it's being typed in.
                                            Connections {
                                                target: w
                                                function onDraftChanged() {
                                                    const want = String(w.draft.price ?? "")
                                                    if (priceInput.text !== want && !(priceInput.activeFocus && Number(priceInput.text) === Number(want)))
                                                        priceInput.text = want
                                                }
                                            }
                                        }
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        Layout.alignment: Qt.AlignVCenter
                                        readonly property real pVal: Number(w.draft.price ?? 0)
                                        readonly property real cVal: Number(w.draft.cost ?? 0)
                                        readonly property real profit: pVal - cVal
                                        readonly property real actualMargin: pVal > 0 ? (profit / pVal) * 100.0 : 0
                                        text: (pVal > 0 && cVal > 0)
                                            ? qsTr("Profit: $%1 | Margin: %2%").arg(profit.toFixed(2)).arg(actualMargin.toFixed(1))
                                            : ""
                                        color: profit >= 0 ? "#7ee2a8" : "#f5b940"
                                        font.bold: true
                                        font.pixelSize: 14
                                    }
                                }

                                // Price check: the price with tax, and back; cash vs card (MenuBuilderPriceCheck.qml).
                                Label { text: qsTr("Price check"); font.bold: true; Layout.alignment: Qt.AlignTop }
                                MenuBuilderPriceCheck { menu: w }

                                // Parent / Subunit Packaging Breakout
                                Label { text: qsTr("Parent / Child Packaging"); font.bold: true }
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: parentBoxCol.implicitHeight + 16
                                    color: "#202630"
                                    radius: 6
                                    border.color: "#353e4d"

                                    ColumnLayout {
                                        id: parentBoxCol
                                        anchors.fill: parent
                                        anchors.margins: 10
                                        spacing: 8

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 12

                                            Label { text: qsTr("Parent Master UPC:") }
                                            TextField {
                                                objectName: "builderParentUpc"
                                                property string scanKey: "parentUpc"   // a scan with the cursor here fills it
                                                Layout.preferredWidth: 180
                                                text: w.draft.parentUpc ?? ""
                                                placeholderText: qsTr("Box/Carton UPC")
                                                inputMethodHints: Qt.ImhNoPredictiveText
                                                onActiveFocusChanged: if (activeFocus) selectAll()
                                                onTextEdited: w.set("parentUpc", text)
                                            }

                                            // The units the on hand is shown in ("4 box 27 ea"); empty: box / ea for
                                            // cigars, ctn / pk for the rest (pos_retail_stock.cpp).
                                            Label { text: qsTr("Units:") }
                                            TextField {
                                                objectName: "builderParentUnit"
                                                Layout.preferredWidth: 70
                                                text: w.draft.parentUnit ?? ""
                                                placeholderText: w.unitDefaults[0]
                                                maximumLength: 8
                                                horizontalAlignment: Text.AlignHCenter
                                                onTextEdited: w.set("parentUnit", text)
                                            }
                                            TextField {
                                                objectName: "builderSingleUnit"
                                                Layout.preferredWidth: 70
                                                text: w.draft.singleUnit ?? ""
                                                placeholderText: w.unitDefaults[1]
                                                maximumLength: 8
                                                horizontalAlignment: Text.AlignHCenter
                                                onTextEdited: w.set("singleUnit", text)
                                            }
                                            Item { Layout.fillWidth: true }
                                        }
                                        // The count and its cost on a row of their own: one row ran past the right edge
                                        // of the Pi's screen (owner 2026-11-30).
                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 12

                                            Label { text: qsTr("Subunit Count in Parent:") }
                                            TextField {
                                                id: subCountField
                                                objectName: "builderPackSize"
                                                Layout.preferredWidth: 80
                                                text: w.draft.packSize ?? "1"
                                                placeholderText: qsTr("e.g. 25")
                                                inputMethodHints: Qt.ImhDigitsOnly
                                                onTextEdited: {
                                                    w.set("packSize", text)
                                                    w.childCost()
                                                }
                                            }

                                            TouchButton {
                                                implicitHeight: 38
                                                font.pixelSize: 13
                                                text: qsTr("Compute Subunit Cost")
                                                onClicked: {
                                                    const parentItem = w.allItems.find(x => (x.upc ?? "") === (w.draft.parentUpc ?? "").trim())
                                                    const pCost = parentItem ? Number(parentItem.cost || 0) : Number(costInput.text || 0)
                                                    const subCount = Math.max(1, parseInt(subCountField.text) || 1)
                                                    const computedUnitCost = (pCost / subCount).toFixed(4)
                                                    costInput.text = computedUnitCost
                                                    w.set("cost", computedUnitCost)
                                                    if (targetMarginInput.text.trim() !== "") {
                                                        const m = parseFloat(targetMarginInput.text) || 0
                                                        if (m >= 0 && m < 100) {
                                                            const p = parseFloat(computedUnitCost) / (1.0 - (m / 100.0))
                                                            w.set("price", p.toFixed(2))
                                                        }
                                                    }
                                                }
                                            }
                                            Item { Layout.fillWidth: true }
                                        }
                                        // What it's linked to: the box's name and price (or that no item has that UPC).
                                        Label {
                                            objectName: "builderParentInfo"
                                            Layout.fillWidth: true
                                            visible: text !== ""
                                            wrapMode: Text.WordWrap
                                            readonly property string upc: String(w.draft.parentUpc ?? "").trim()
                                            text: w.parentItem ? qsTr("In the box: %1  ·  %2").arg(w.parentItem.name).arg(w.parentItem.price)
                                                : upc !== "" ? qsTr("No item has this UPC yet: add the box first.") : ""
                                            color: w.parentItem ? "#7ee2a8" : "#f5b940"
                                            font.pixelSize: 14
                                        }
                                        TouchButton {
                                            objectName: "builderGoParent"
                                            visible: !!w.parentItem
                                            implicitHeight: 38
                                            font.pixelSize: 13
                                            text: qsTr("Go to the box / carton ›")
                                            onClicked: w.goToItem(w.parentItem)
                                        }
                                        // What comes in it: each single, its UPC and count, a button to it.
                                        Repeater {
                                            model: w.childItems
                                            delegate: RowLayout {
                                                required property var modelData
                                                Layout.fillWidth: true
                                                spacing: 10
                                                Label {
                                                    Layout.fillWidth: true
                                                    wrapMode: Text.WordWrap
                                                    text: qsTr("Comes in it: %1 × %2  ·  UPC %3  ·  %4").arg(modelData.packSize || "1")
                                                          .arg(modelData.name).arg(modelData.upc ?? "").arg(modelData.price)
                                                    color: "#7ee2a8"
                                                    font.pixelSize: 14
                                                }
                                                TouchButton {
                                                    objectName: "builderGoChild"
                                                    implicitHeight: 38
                                                    font.pixelSize: 13
                                                    text: qsTr("Go to it ›")
                                                    onClicked: w.goToItem(modelData)
                                                }
                                            }
                                        }
                                        Label {
                                            visible: w.addKind === "child"
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                            text: qsTr("A single: its own UPC, then how many come in the box. Its cost is the box's cost divided by that; you can change it.")
                                            opacity: 0.7
                                            font.pixelSize: 13
                                        }
                                    }
                                }
                                // The retail on hand: a box / carton and its single as sealed + loose; count, Open boxes.
                                Label { text: qsTr("On hand"); font.bold: true; visible: w.draft.isRetail === true && (w.draft.id ?? "") !== ""; Layout.alignment: Qt.AlignTop }
                                MenuBuilderStock { menu: w; visible: w.draft.isRetail === true && (w.draft.id ?? "") !== "" }
                                // A cigar's size: length and ring gauge (a second gauge for a diadema, 52/60).
                                Label { text: qsTr("Cigar size"); visible: w.draft.isRetail === true }
                                RowLayout {
                                    visible: w.draft.isRetail === true
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Label { text: qsTr("Length") }
                                    TextField {
                                        objectName: "builderLength"
                                        Layout.preferredWidth: 110
                                        text: w.draft.length ?? ""
                                        placeholderText: qsTr("6 1/8")
                                        onTextEdited: w.set("length", text)
                                    }
                                    Label { text: qsTr("in.  Ring gauge") }
                                    TextField {
                                        objectName: "builderRingGauge"
                                        Layout.preferredWidth: 70
                                        text: w.draft.ringGauge ?? ""
                                        placeholderText: "52"
                                        inputMethodHints: Qt.ImhDigitsOnly
                                        onTextEdited: w.set("ringGauge", text)
                                    }
                                    Label { text: "/" }
                                    TextField {
                                        objectName: "builderRingGauge2"
                                        Layout.preferredWidth: 70
                                        text: w.draft.ringGauge2 ?? ""
                                        placeholderText: qsTr("2nd")
                                        inputMethodHints: Qt.ImhDigitsOnly
                                        onTextEdited: w.set("ringGauge2", text)
                                        ToolTip.visible: hovered
                                        ToolTip.text: qsTr("A second ring gauge, for a shape that changes along its length (a diadema: 52/60). Usually empty.")
                                    }
                                    Item { Layout.fillWidth: true }
                                }
                                // A drink: its ABV and pour, and the US standard drinks in one (0.6 oz of alcohol each).
                                Label { text: qsTr("Drink"); visible: w.draft.isRetail !== true }
                                RowLayout {
                                    visible: w.draft.isRetail !== true
                                    Layout.fillWidth: true
                                    spacing: 8
                                    readonly property real stdDrinks: {
                                        const a = parseFloat(w.draft.abv ?? ""), p = parseFloat(w.draft.pourOz ?? "")
                                        return a > 0 && p > 0 ? p * a / 100 / 0.6 : 0
                                    }
                                    Label { text: qsTr("ABV %") }
                                    TextField {
                                        objectName: "builderAbv"
                                        Layout.preferredWidth: 80
                                        text: w.draft.abv ?? ""
                                        placeholderText: "5"
                                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                                        onTextEdited: w.set("abv", text)
                                    }
                                    Label { text: qsTr("Pour oz") }
                                    TextField {
                                        objectName: "builderPourOz"
                                        Layout.preferredWidth: 80
                                        text: w.draft.pourOz ?? ""
                                        placeholderText: "1.25"
                                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                                        onTextEdited: w.set("pourOz", text)
                                    }
                                    Label {
                                        objectName: "builderStdDrinks"
                                        opacity: 0.7
                                        text: parent.stdDrinks > 0 ? qsTr("= %1 standard drinks").arg(parent.stdDrinks.toFixed(2)) : ""
                                    }
                                    Item { Layout.fillWidth: true }
                                }
                                // Pricing aid: the pour's cost (its bottle's or keg's cost per oz) x 5, tax included.
                                Item { visible: builderTarget.visible; implicitWidth: 1; implicitHeight: 1 }
                                Label {
                                    id: builderTarget
                                    objectName: "builderFiveX"
                                    readonly property var p: w.savedItem && w.savedItem.pricing ? w.savedItem.pricing : ({})
                                    visible: w.draft.isRetail !== true && p.target !== undefined
                                    Layout.fillWidth: true
                                    wrapMode: Text.WordWrap
                                    opacity: 0.8
                                    text: !visible ? "" : qsTr("5× target, tax included: %1 (pour cost %2%3, tax %4%)")
                                              .arg(p.target).arg(p.pourCost)
                                              .arg(p.costPerOz ? qsTr(", %1 an oz").arg(p.costPerOz) : "").arg(p.taxPercent)
                                }
                                // Tobacco scan data (Altria's weekly file): who makes it, what it is, how it's sold.
                                // Store Settings > Tobacco scan data fills these in bulk (Fill in makers); this is one item's own.
                                Label { text: qsTr("Scan data"); visible: w.draft.isRetail === true }
                                RowLayout {
                                    visible: w.draft.isRetail === true
                                    Layout.fillWidth: true
                                    spacing: 8
                                    readonly property var makers: [
                                        { id: "", name: qsTr("(not set)") }, { id: "pmusa", name: "PM USA" }, { id: "usstc", name: "USSTC" },
                                        { id: "jmc", name: "John Middleton" }, { id: "helix", name: "Helix (on!)" }, { id: "njoy", name: "NJOY" },
                                        { id: "other", name: qsTr("Other maker") }]
                                    readonly property var types: [
                                        { id: "", name: qsTr("(not set)") }, { id: "cig", name: qsTr("Cigarettes") }, { id: "mst", name: qsTr("Smokeless") },
                                        { id: "cigar", name: qsTr("Cigars") }, { id: "onp", name: qsTr("Nicotine pouches") }, { id: "vapor", name: qsTr("Vapor") },
                                        { id: "ryo", name: qsTr("Roll-your-own") }, { id: "pipe", name: qsTr("Pipe tobacco") }, { id: "other", name: qsTr("Other tobacco") },
                                        { id: "cbd", name: qsTr("CBD (never sent)") }, { id: "none", name: qsTr("Not tobacco") }]
                                    readonly property var uoms: [
                                        { id: "", name: qsTr("Automatic") }, { id: "pack", name: qsTr("Pack") }, { id: "carton", name: qsTr("Carton") },
                                        { id: "roll", name: qsTr("Roll") }, { id: "can", name: qsTr("Can") }, { id: "each", name: qsTr("Each") }, { id: "box", name: qsTr("Box") }]
                                    ComboBox {
                                        objectName: "builderScanMaker"
                                        Layout.fillWidth: true
                                        model: parent.makers.map(o => o.name)
                                        currentIndex: Math.max(0, parent.makers.findIndex(o => o.id === (w.draft.scanMaker ?? "")))
                                        onActivated: i => w.set("scanMaker", parent.makers[i].id)
                                    }
                                    ComboBox {
                                        objectName: "builderScanType"
                                        Layout.fillWidth: true
                                        model: parent.types.map(o => o.name)
                                        currentIndex: Math.max(0, parent.types.findIndex(o => o.id === (w.draft.scanCategory ?? "")))
                                        onActivated: i => w.set("scanCategory", parent.types[i].id)
                                    }
                                    ComboBox {
                                        objectName: "builderScanUom"
                                        Layout.preferredWidth: 130
                                        model: parent.uoms.map(o => o.name)
                                        currentIndex: Math.max(0, parent.uoms.findIndex(o => o.id === (w.draft.scanUom ?? "")))
                                        onActivated: i => w.set("scanUom", parent.uoms[i].id)
                                        ToolTip.visible: hovered
                                        ToolTip.text: qsTr("How it's sold. Automatic: a carton or roll when packs or cans are linked to it, else a pack, can or each.")
                                    }
                                    TextField {
                                        objectName: "builderScanUnits"
                                        Layout.preferredWidth: 60
                                        text: w.draft.scanUnits ?? ""
                                        placeholderText: w.savedItem && w.savedItem.scanSoldAs ? w.savedItem.scanSoldAs.replace(/.* x/, "") : "1"
                                        inputMethodHints: Qt.ImhDigitsOnly
                                        onTextEdited: w.set("scanUnits", text)
                                        ToolTip.visible: hovered
                                        ToolTip.text: qsTr("Consumer units in one (a carton 10, a roll 5). Empty: automatic.")
                                    }
                                }
                                // Sizes (Small, Large…): asked first when it's ordered.
                                Label { text: qsTr("Sizes") }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    readonly property var sizes: w.savedItem ? (w.savedItem.sizes ?? []) : []
                                    Label {
                                        objectName: "builderSizesText"
                                        Layout.fillWidth: true
                                        wrapMode: Text.WordWrap
                                        opacity: parent.sizes.length ? 1 : 0.6
                                        text: parent.sizes.length ? parent.sizes.map(z => z.name + " " + z.price).join("  ·  ")
                                            : w.draft.id ? qsTr("One size") : qsTr("One size (add it first for more)")
                                    }
                                    TouchButton {
                                        objectName: "builderSizes"
                                        implicitHeight: 44
                                        font.pixelSize: 14
                                        enabled: !!w.draft.id
                                        text: qsTr("Sizes…")
                                        onClicked: {
                                            const b = w
                                            b.leave(() => sizesDialog.openFor(b.savedItem))
                                        }
                                    }
                                }
                                Label { text: qsTr("Category") }
                                ComboBox {
                                    Layout.fillWidth: true
                                    model: w.categories.map(c => c.name)
                                    currentIndex: w.categories.findIndex(c => c.id === w.draft.family)
                                    onActivated: i => {
                                        const c = w.categories[i]
                                        // A new one: made and taxed the way that category's items are.
                                        if (!w.draft.id) {
                                            const d = w.copy(w.draft)
                                            Object.assign(d, { taxClass: c.taxClass || "food", printer: c.printer || "kitchen", station: c.station })
                                            w.draft = d
                                        }
                                        w.set("family", c.id)
                                    }
                                }
                                // Under a heading on the order screen ("Tacos", "Burritos").
                                Label { text: qsTr("Section") }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 4
                                    readonly property var known: [...new Set(w.allItems.filter(i => i.family === w.draft.family && i.section)
                                                                                     .map(i => i.section))]
                                    TextField {
                                        objectName: "builderSection"
                                        Layout.fillWidth: true
                                        text: w.draft.section ?? ""
                                        placeholderText: qsTr("None, or a heading like Tacos")
                                        onTextEdited: w.set("section", text)
                                    }
                                    Flow {
                                        visible: parent.known.length > 0
                                        Layout.fillWidth: true
                                        spacing: 4
                                        Repeater {
                                            model: parent.parent.known
                                            delegate: TouchButton {
                                                required property string modelData
                                                implicitHeight: 40
                                                font.pixelSize: 14
                                                checkable: true
                                                checked: (w.draft.section ?? "") === modelData
                                                highlighted: checked
                                                text: modelData
                                                onClicked: w.set("section", checked ? modelData : "")
                                            }
                                        }
                                    }
                                }
                                Label { text: qsTr("Photo") }
                                FieldEditor {
                                    Layout.fillWidth: true
                                    field: ({ path: "image", label: "", type: "image" })
                                    pos: w.pos
                                    value: w.draft.image || undefined
                                    onCommit: v => w.set("image", v ?? "")
                                    onReset: w.set("image", "")
                                }
                                // No photo of it? A ready-made picture.
                                Item { width: 1; height: 1 }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    TouchButton {
                                        objectName: "builderReadyPicture"
                                        implicitHeight: 44
                                        font.pixelSize: 14
                                        text: qsTr("🌮 Ready-Made Picture…")
                                        onClicked: pictureDialog.open()
                                    }
                                    Label {
                                        visible: !!w.draft.image && !!w.category && w.category.photos !== true
                                        Layout.fillWidth: true
                                        wrapMode: Text.WordWrap
                                        opacity: 0.7
                                        font.pixelSize: 13
                                        text: qsTr("Turn on Photos for %1 (Edit Category) to show pictures on the order screen; the kiosk shows them always.")
                                              .arg(w.category ? w.category.name : "")
                                    }
                                }
                                Label { text: qsTr("Sold out") }
                                Switch {
                                    checked: !(w.draft.available ?? true)
                                    onToggled: w.set("available", !checked)
                                }
                                Label { text: qsTr("★ Favorite") }
                                Switch {
                                    objectName: "builderFavorite"
                                    checked: w.draft.favorite ?? false
                                    onToggled: w.set("favorite", checked)
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("Always in the order screen's ★ Favorites, with today's best sellers.")
                                }
                                Label { text: qsTr("On the kiosk") }
                                Switch {
                                    checked: !(w.draft.kioskHide ?? false)
                                    onToggled: w.set("kioskHide", !checked)
                                }
                                Label { text: qsTr("🚫 No discounts") }
                                Switch {
                                    objectName: "builderNoDiscount"
                                    checked: w.draft.noDiscount === true
                                    onToggled: w.set("noDiscount", checked)
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("Never discounted or comped, by an item or a subtotal discount (cigarettes at the state minimum).")
                                }
                            }

                            // What's on it, Allergens, and Choice Groups (Hospitality items only)
                            ColumnLayout {
                                visible: !(w.draft.isRetail ?? w.retailMode)
                                Layout.fillWidth: true
                                spacing: 10

                            Label { visible: !(w.draft.isRetail ?? w.retailMode); text: qsTr("What's on it"); font.pixelSize: 18; font.bold: true }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                opacity: 0.7
                                font.pixelSize: 14
                                text: qsTr("The ingredients it comes with, separated by commas. Guests and staff can have each No, Light, Extra or On the side.")
                            }
                            TextField {
                                objectName: "builderOnIt"
                                visible: !(w.draft.isRetail ?? w.retailMode)
                                Layout.fillWidth: true
                                text: w.draft.onIt ?? ""
                                placeholderText: qsTr("e.g. lettuce, tomato, onion, mayo")
                                onTextEdited: w.set("onIt", text)
                            }

                            // Allergens: guests and the kitchen are warned.
                            Label { visible: !(w.draft.isRetail ?? w.retailMode); text: qsTr("Contains"); font.pixelSize: 18; font.bold: true }
                            Flow {
                                Layout.fillWidth: true
                                spacing: 6
                                Repeater {
                                    model: w.pos ? w.pos.allergenList() : []
                                    delegate: TouchButton {
                                        required property var modelData
                                        objectName: "builderAllergen-" + modelData.id
                                        checkable: true
                                        checked: (w.draft.allergens ?? []).includes(modelData.id)
                                        highlighted: checked
                                        text: modelData.name
                                        onClicked: w.toggleIn("allergens", modelData.id)
                                    }
                                }
                            }

                            // Also on a page of buttons placed by hand (a Happy Hour page).
                            RowLayout {
                                readonly property var pages: w.draft.id && w.zone && w.zone.controller && w.pos
                                                             ? (w.pos.adminRevision >= 0 && w.zone.controller.menuScreensHandBuilt !== undefined   // again when pages change
                                                                ? w.zone.controller.handBuiltPages(w.draft.id) : []) : []
                                visible: pages.length > 0
                                Layout.fillWidth: true
                                spacing: 8
                                Label { text: qsTr("Also a button on") }
                                ComboBox {
                                    id: alsoOn
                                    objectName: "builderAlsoOn"
                                    Layout.fillWidth: true
                                    model: parent.pages.map(p => p.name + (p.has ? "  ✓" : ""))
                                }
                                TouchButton {
                                    objectName: "builderAlsoOnAdd"
                                    enabled: alsoOn.currentIndex >= 0 && !(parent.pages[alsoOn.currentIndex] ?? {}).has
                                    text: qsTr("Add Button")
                                    onClicked: w.zone.controller.addItemButton(parent.pages[alsoOn.currentIndex].id, w.draft.id, w.draft.name)
                                }
                            }

                            // Its choices, from the list.
                            Label { visible: !(w.draft.isRetail ?? w.retailMode); text: qsTr("Choices it asks for"); font.pixelSize: 18; font.bold: true }
                            Flow {
                                Layout.fillWidth: true
                                spacing: 6
                                Repeater {
                                    model: w.groups
                                    delegate: TouchButton {
                                        required property var modelData
                                        objectName: "builderGroup-" + modelData.id
                                        checkable: true
                                        checked: (w.draft.groups ?? []).includes(modelData.id)
                                        highlighted: checked
                                        text: modelData.name + "  ·  " + modelData.rule
                                        onClicked: w.toggleIn("groups", modelData.id)
                                    }
                                }
                                TouchButton {
                                    objectName: "builderNewGroup"
                                    text: qsTr("+ New Choice Group…")
                                    onClicked: {
                                        const d = w.copy(w.draft)
                                        w.editGroup(null)
                                        w.returnToItem = d
                                    }
                                }
                            }

                                                        }
                            // The rest most kitchens set: folded away until wanted.
                            TouchButton {
                                objectName: "builderMore"
                                Layout.fillWidth: true
                                flat: true
                                text: (w.moreOpen ? "▾ " : "▸ ") + qsTr("More: kiosk, kitchen, number, other prices")
                                onClicked: {
                                    w.moreOpen = !w.moreOpen
                                    // Opened: scrolled up into view, once laid out.
                                    if (w.moreOpen) {
                                        moreScroll.top = y - 8
                                        moreScroll.restart()
                                    }
                                }
                            }
                            GridLayout {
                                visible: w.moreOpen
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 10
                                rowSpacing: 8
                                Label { text: qsTr("On the kiosk"); Layout.preferredWidth: 110 }
                                TextField {
                                    objectName: "builderDescription"
                                    Layout.fillWidth: true
                                    text: w.draft.description ?? ""
                                    placeholderText: qsTr("A line guests read, e.g. Grilled steak, onion, cilantro")
                                    onTextEdited: w.set("description", text)
                                }
                                Label { text: qsTr("Kitchen name"); Layout.preferredWidth: 110 }
                                TextField {
                                    objectName: "builderKitchenName"
                                    Layout.fillWidth: true
                                    text: w.draft.kitchenName ?? ""
                                    placeholderText: qsTr("Shorter, on tickets: e.g. ASADA")
                                    onTextEdited: w.set("kitchenName", text)
                                }
                                Label { text: qsTr("Number"); Layout.preferredWidth: 110 }
                                TextField {
                                    objectName: "builderNumber"
                                    Layout.fillWidth: true
                                    text: w.draft.number ?? ""
                                    placeholderText: qsTr("To ring it in by number, e.g. 104")
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    onTextEdited: w.set("number", text)
                                }
                                Label { text: qsTr("UPC"); Layout.preferredWidth: 110 }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    function verifyGs1(code) {
                                        const c = (code ?? "").trim()
                                        if (c === "") return { ok: true, msg: "" }
                                        if (!/^[0-9]+$/.test(c)) return { ok: true, msg: "" }
                                        const len = c.length
                                        if (len === 11) {
                                            let s = 0
                                            for (let i = 0; i < len; ++i) s += Number(c[len - 1 - i]) * (i % 2 === 0 ? 3 : 1)
                                            const chk = (10 - (s % 10)) % 10
                                            return { ok: false, msg: qsTr("11 digits — check digit is %1 (full UPC: %2%1)").arg(chk).arg(c) }
                                        }
                                        if (len === 8 || len === 12 || len === 13 || len === 14) {
                                            let s = 0
                                            for (let i = 0; i < len - 1; ++i) s += Number(c[len - 2 - i]) * (i % 2 === 0 ? 3 : 1)
                                            const exp = (10 - (s % 10)) % 10
                                            const act = Number(c[len - 1])
                                            return act === exp
                                                ? { ok: true, msg: qsTr("✓ Valid %1-digit barcode (check digit %2)").arg(len).arg(exp) }
                                                : { ok: false, msg: qsTr("✗ Invalid check digit: ends in %1, should be %2").arg(act).arg(exp) }
                                        }
                                        return { ok: true, msg: "" }
                                    }
                                    TextField {
                                        id: upcField
                                        objectName: "builderUpc"
                                        Layout.fillWidth: true
                                        text: w.draft.upc ?? ""
                                        placeholderText: qsTr("Primary UPC barcode (12/13 digits)")
                                        inputMethodHints: Qt.ImhNoPredictiveText
                                        // A single's UPC scanned (the scanner's Enter): how many come in the box, next.
                                        onAccepted: if (w.addKind === "child") subCountField.forceActiveFocus()
                                        onTextEdited: {
                                            w.set("upc", text)
                                            const combined = [text.trim(), (w.draft.altupc ?? "").trim()].filter(Boolean).join(", ")
                                            w.set("barcodes", combined)
                                        }
                                    }
                                    Label {
                                        readonly property var st: parent.verifyGs1(upcField.text)
                                        visible: st.msg !== ""
                                        text: st.msg
                                        color: st.ok ? "#7ee2a8" : "#ff6369"
                                        font.pixelSize: 13
                                    }
                                }
                                Label { text: qsTr("Alt UPC"); Layout.preferredWidth: 110 }
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 2
                                    TextField {
                                        id: altUpcField
                                        objectName: "builderAltUpc"
                                        Layout.fillWidth: true
                                        text: w.draft.altupc ?? ""
                                        placeholderText: qsTr("Secondary / alternate UPC(s), comma-separated")
                                        inputMethodHints: Qt.ImhNoPredictiveText
                                        onTextEdited: {
                                            w.set("altupc", text)
                                            const combined = [(w.draft.upc ?? "").trim(), text.trim()].filter(Boolean).join(", ")
                                            w.set("barcodes", combined)
                                        }
                                    }
                                    Label {
                                        readonly property string firstAlt: ((altUpcField.text ?? "").split(",")[0] ?? "").trim()
                                        readonly property var st: upcField.parent.verifyGs1(firstAlt)
                                        visible: st.msg !== ""
                                        text: st.msg
                                        color: st.ok ? "#7ee2a8" : "#ff6369"
                                        font.pixelSize: 13
                                    }
                                }
                                Label { text: qsTr("Kitchen time"); Layout.preferredWidth: 110 }
                                TextField {
                                    objectName: "builderPrepMinutes"
                                    Layout.fillWidth: true
                                    text: w.draft.prepMinutes ?? ""
                                    placeholderText: qsTr("Minutes; empty: learned from the kitchen")
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    onTextEdited: w.set("prepMinutes", text)
                                }
                                Label { text: qsTr("Takeout price"); Layout.preferredWidth: 110 }
                                TextField {
                                    objectName: "builderTakeoutPrice"
                                    Layout.fillWidth: true
                                    text: w.draft.takeoutPrice ?? ""
                                    placeholderText: qsTr("Empty: the same")
                                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                                    onTextEdited: w.set("takeoutPrice", text)
                                }
                                Repeater {
                                    model: w.periods
                                    delegate: RowLayout {
                                        required property var modelData
                                        Layout.columnSpan: 2
                                        Layout.fillWidth: true
                                        spacing: 10
                                        Label { text: qsTr("At %1").arg(modelData.name); Layout.preferredWidth: 110; elide: Text.ElideRight }
                                        TextField {
                                            objectName: "builderPeriodPrice-" + modelData.id
                                            Layout.fillWidth: true
                                            text: (w.draft.periodPrices ?? {})[modelData.id] ?? ""
                                            placeholderText: qsTr("Empty: the same")
                                            inputMethodHints: Qt.ImhFormattedNumbersOnly
                                            onTextEdited: w.setPeriodPrice(modelData.id, text)
                                        }
                                    }
                                }
                                Label { text: qsTr("Before it"); Layout.preferredWidth: 110 }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Repeater {
                                        model: [{ id: "", name: qsTr("Nothing") }, { id: "space", name: qsTr("A space") },
                                                { id: "row", name: qsTr("A new row") }]
                                        delegate: TouchButton {
                                            required property var modelData
                                            objectName: "builderBreak-" + (modelData.id || "none")
                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 1
                                            font.pixelSize: 14
                                            checkable: true
                                            checked: (w.draft.breakBefore ?? "") === modelData.id
                                            highlighted: checked
                                            text: modelData.name
                                            onClicked: w.set("breakBefore", modelData.id)
                                        }
                                    }
                                }
                                Label { text: qsTr("Button color"); Layout.columnSpan: 2 }
                                ColorPicker {
                                    objectName: "builderButtonColor"
                                    Layout.columnSpan: 2
                                    Layout.fillWidth: true
                                    pos: w.pos
                                    noneText: qsTr("Category's")
                                    color: w.draft.buttonColor ?? ""
                                    onPicked: c => w.set("buttonColor", c)
                                }
                                Label { text: qsTr("Kitchen ticket"); Layout.preferredWidth: 110 }
                                ComboBox {
                                    objectName: "builderItemPrinter"
                                    Layout.fillWidth: true
                                    model: w.printers.map(p => p.name)
                                    currentIndex: w.printers.findIndex(p => p.id === w.draft.printer)
                                    onActivated: i => w.set("printer", w.printers[i].id)
                                }
                                Label { text: qsTr("Made at"); Layout.preferredWidth: 110 }
                                ComboBox {
                                    Layout.fillWidth: true
                                    readonly property var opts: [{ id: "", name: qsTr("(anywhere)") }].concat(w.stations)
                                    model: opts.map(s => s.name)
                                    currentIndex: Math.max(0, opts.findIndex(s => s.id === (w.draft.station ?? "")))
                                    onActivated: i => w.set("station", opts[i].id)
                                }
                                Label { text: qsTr("Tax"); Layout.preferredWidth: 110 }
                                ComboBox {
                                    objectName: "builderItemTax"
                                    Layout.fillWidth: true
                                    model: w.taxes.map(t => t.name)
                                    currentIndex: Math.max(0, w.taxes.findIndex(t => t.id === (w.draft.taxClass || "food")))
                                    onActivated: i => w.set("taxClass", w.taxes[i].id)
                                }
                            }

                        }

                        // --- a choice group ---
                        ColumnLayout {
                            visible: w.editingGroup
                            Layout.fillWidth: true
                            spacing: 10
                            Label { text: w.draft.id ? qsTr("Choice group") : qsTr("New choice group"); font.pixelSize: 22; font.bold: true }
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 10
                                rowSpacing: 8
                                Label { text: qsTr("Name") }
                                TextField {
                                    objectName: "builderGroupName"
                                    Layout.fillWidth: true
                                    text: w.draft.name ?? ""
                                    placeholderText: qsTr("e.g. Salsa, Size, Toppings")
                                    onTextEdited: w.set("name", text)
                                }
                                Label { text: qsTr("Guests pick") }
                                Flow {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Repeater {
                                        model: [{ kind: "one", text: qsTr("One") }, { kind: "upTo", text: qsTr("Up to…") },
                                                { kind: "any", text: qsTr("Any number") }]
                                        delegate: TouchButton {
                                            required property var modelData
                                            objectName: "builderKind-" + modelData.kind
                                            text: modelData.text
                                            highlighted: w.draft.kind === modelData.kind
                                            onClicked: w.set("kind", modelData.kind)
                                        }
                                    }
                                    SpinBox {
                                        visible: w.draft.kind === "upTo"
                                        from: 2; to: 20
                                        value: Number(w.draft.upTo) || 3
                                        onValueModified: w.set("upTo", value)
                                    }
                                }
                                Label { text: qsTr("Required") }
                                Switch {
                                    objectName: "builderRequired"
                                    checked: w.draft.required ?? false
                                    onToggled: w.set("required", checked)
                                }
                                Label { text: qsTr("Light, Extra, On the side") }
                                Switch {
                                    checked: w.draft.askHow ?? false
                                    onToggled: w.set("askHow", checked)
                                }
                            }
                            Label {
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                opacity: 0.7
                                font.pixelSize: 14
                                text: qsTr("Required: the order can't go without a choice. Light, Extra, On the side: guests can ask for a choice that way (dressing on the side), not for temperatures or sizes.")
                            }
                            Label { text: qsTr("Options"); font.pixelSize: 18; font.bold: true }
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                Label { Layout.fillWidth: true; text: qsTr("Name"); opacity: 0.7; font.pixelSize: 13 }
                                Label { Layout.preferredWidth: 90; text: qsTr("Adds"); opacity: 0.7; font.pixelSize: 13 }
                                Label { Layout.preferredWidth: 110; text: qsTr("Comes on it"); opacity: 0.7; font.pixelSize: 13 }
                                Item { Layout.preferredWidth: 3 * 52 + 12 }
                            }
                            // Counted: typing changes the draft, not the rows.
                            Repeater {
                                model: (w.draft.options ?? []).length
                                delegate: RowLayout {
                                    id: optionRow
                                    required property int index
                                    readonly property var option: (w.draft.options ?? [])[index] ?? ({})
                                    Layout.fillWidth: true
                                    spacing: 6
                                    TextField {
                                        objectName: "builderOption-" + optionRow.index
                                        Layout.fillWidth: true
                                        text: optionRow.option.name ?? ""
                                        placeholderText: qsTr("e.g. Pico de gallo")
                                        onTextEdited: w.setOption(optionRow.index, "name", text)
                                    }
                                    TextField {
                                        objectName: "builderOptionPrice-" + optionRow.index
                                        Layout.preferredWidth: 90
                                        text: optionRow.option.price ?? ""
                                        placeholderText: "0.00"
                                        inputMethodHints: Qt.ImhFormattedNumbersOnly
                                        onTextEdited: w.setOption(optionRow.index, "price", text)
                                    }
                                    Switch {
                                        Layout.preferredWidth: 110
                                        checked: optionRow.option.included ?? false
                                        onToggled: w.setOption(optionRow.index, "included", checked)
                                    }
                                    TouchButton { Layout.preferredWidth: 52; text: "▲"; enabled: optionRow.index > 0; onClicked: w.moveOption(optionRow.index, -1) }
                                    TouchButton {
                                        Layout.preferredWidth: 52
                                        text: "▼"
                                        enabled: optionRow.index < (w.draft.options ?? []).length - 1
                                        onClicked: w.moveOption(optionRow.index, 1)
                                    }
                                    TouchButton {
                                        Layout.preferredWidth: 52
                                        text: "✕"
                                        onClicked: {
                                            const d = w.copy(w.draft)
                                            d.options.splice(optionRow.index, 1)
                                            w.draft = d
                                        }
                                    }
                                }
                            }
                            TouchButton {
                                objectName: "builderAddOption"
                                text: qsTr("+ Option")
                                onClicked: {
                                    const d = w.copy(w.draft)
                                    d.options.push({ name: "", price: "", included: false })
                                    w.draft = d
                                }
                            }
                            // An option can cost more on a bigger size (extra cheese on a Large).
                            ColumnLayout {
                                visible: w.sizeNames.length > 0 && (w.draft.options ?? []).some(o => (o.name ?? "").trim() !== "")
                                Layout.fillWidth: true
                                spacing: 6
                                Label { text: qsTr("Prices by size"); font.pixelSize: 18; font.bold: true }
                                Label {
                                    Layout.fillWidth: true
                                    wrapMode: Text.WordWrap
                                    opacity: 0.7
                                    font.pixelSize: 14
                                    text: qsTr("On an item with sizes. Empty: the price above.")
                                }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Item { Layout.fillWidth: true }
                                    Repeater {
                                        model: w.sizeNames
                                        delegate: Label {
                                            required property string modelData
                                            Layout.preferredWidth: 84
                                            text: modelData
                                            opacity: 0.7
                                            font.pixelSize: 13
                                            elide: Text.ElideRight
                                        }
                                    }
                                }
                                // Counted: typing changes the draft, not the rows.
                                Repeater {
                                    model: (w.draft.options ?? []).length
                                    delegate: RowLayout {
                                        id: sizedRow
                                        required property int index
                                        readonly property var option: (w.draft.options ?? [])[index] ?? ({})
                                        visible: (option.name ?? "").trim() !== "" && !option.included
                                        Layout.fillWidth: true
                                        spacing: 6
                                        Label { Layout.fillWidth: true; text: sizedRow.option.name ?? ""; elide: Text.ElideRight }
                                        Repeater {
                                            model: w.sizeNames
                                            delegate: TextField {
                                                required property string modelData
                                                objectName: "builderSizePrice-" + sizedRow.index + "-" + modelData
                                                Layout.preferredWidth: 84
                                                text: (sizedRow.option.sizePrices ?? {})[modelData.toLowerCase()] ?? ""
                                                placeholderText: sizedRow.option.price || "0.00"
                                                inputMethodHints: Qt.ImhFormattedNumbersOnly
                                                onTextEdited: w.setSizePrice(sizedRow.index, modelData, text)
                                            }
                                        }
                                    }
                                }
                            }
                            Label {
                                visible: !!w.editedGroup
                                Layout.fillWidth: true
                                wrapMode: Text.WordWrap
                                opacity: 0.7
                                font.pixelSize: 14
                                text: w.editedGroup ? (w.editedGroup.usedBy.length
                                                       ? qsTr("Asked for by: %1").arg(w.editedGroup.usedBy.join(", "))
                                                       : qsTr("No item asks for it yet: choose it on an item's card."))
                                                    : ""
                            }
                        }

                        // --- a category ---
                        ColumnLayout {
                            visible: w.editingCategory
                            Layout.fillWidth: true
                            spacing: 10
                            Label { text: w.draft.id ? qsTr("Category") : qsTr("New category"); font.pixelSize: 22; font.bold: true }
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 10
                                rowSpacing: 8
                                Label { text: qsTr("Name") }
                                TextField {
                                    objectName: "builderCategoryName"
                                    Layout.fillWidth: true
                                    text: w.draft.name ?? ""
                                    placeholderText: qsTr("e.g. Tacos")
                                    onTextEdited: w.set("name", text)
                                }
                                // Its kind: the Menu Builder mode it's in. Moved, its items go with it.
                                Label { text: qsTr("Kind") }
                                RowLayout {
                                    objectName: "builderCategoryKind"
                                    Layout.fillWidth: true
                                    spacing: 6
                                    Repeater {
                                        model: [{ id: "retail", name: qsTr("🏷️ Retail"), color: "#1f5f3a" },
                                                { id: "hospitality", name: qsTr("🍽️ Hospitality"), color: "#3a2e5f" },
                                                { id: "event", name: qsTr("🎟️ Event"), color: "#5e2b6b" }]
                                        delegate: TouchButton {
                                            required property var modelData
                                            objectName: "builderCategoryKind-" + modelData.id
                                            Layout.fillWidth: true
                                            font.bold: (w.draft.scope ?? "") === modelData.id
                                            palette.button: (w.draft.scope ?? "") === modelData.id ? modelData.color : "#222933"
                                            text: modelData.name
                                            onClicked: {
                                                const d = w.copy(w.draft)
                                                d.scope = modelData.id
                                                // Retail is the Retail screen's only; hospitality is on the menus.
                                                if (modelData.id !== "event") d.retailOnly = modelData.id === "retail"
                                                w.draft = d
                                            }
                                        }
                                    }
                                }
                                Label { text: qsTr("Color"); Layout.columnSpan: 2 }
                                ColorPicker {
                                    objectName: "builderCategoryColor"
                                    Layout.columnSpan: 2
                                    Layout.fillWidth: true
                                    pos: w.pos
                                    color: w.draft.color ?? ""
                                    onPicked: c => w.set("color", c)
                                }
                                Label { text: qsTr("On the menu") }
                                Flow {
                                    Layout.fillWidth: true
                                    spacing: 6
                                    TouchButton {
                                        checkable: true
                                        checked: (w.draft.periods ?? []).length === 0
                                        highlighted: checked
                                        text: qsTr("All day")
                                        onClicked: w.set("periods", [])
                                    }
                                    Repeater {
                                        model: w.periods
                                        delegate: TouchButton {
                                            required property var modelData
                                            checkable: true
                                            checked: (w.draft.periods ?? []).includes(modelData.id)
                                            highlighted: checked
                                            text: modelData.name
                                            onClicked: w.toggleIn("periods", modelData.id)
                                        }
                                    }
                                }
                            }
                            // How its items look on the order screen.
                            Label { text: qsTr("Its buttons on the order screen"); font.pixelSize: 16; font.bold: true }
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 10
                                rowSpacing: 8
                                Label { text: qsTr("Size") }
                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 4
                                    Repeater {
                                        model: [{ id: "", name: qsTr("Fit") }, { id: "small", name: qsTr("Small") },
                                                { id: "medium", name: qsTr("Medium") }, { id: "large", name: qsTr("Large") }]
                                        delegate: TouchButton {
                                            required property var modelData
                                            objectName: "builderButtonSize-" + (modelData.id || "fit")
                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 1
                                            font.pixelSize: 15
                                            checkable: true
                                            checked: (w.draft.buttonSize ?? "") === modelData.id
                                            highlighted: checked
                                            text: modelData.name
                                            onClicked: w.set("buttonSize", modelData.id)
                                        }
                                    }
                                }
                                Label {
                                    Layout.columnSpan: 2
                                    Layout.fillWidth: true
                                    wrapMode: Text.WordWrap
                                    opacity: 0.7
                                    font.pixelSize: 13
                                    text: (w.draft.buttonSize ?? "") === "" ? qsTr("Fit: as big as they can be with all of them showing.")
                                        : qsTr("Many small ones for drinks, a few large ones for plates; more scroll.")
                                }
                                Label { text: qsTr("Photos") }
                                Switch {
                                    objectName: "builderCategoryPhotos"
                                    checked: w.draft.photos === true
                                    onToggled: w.set("photos", checked)
                                }
                                Label { text: qsTr("Shades") }
                                Switch {
                                    objectName: "builderCategoryShades"
                                    checked: w.draft.shades === true
                                    onToggled: w.set("shades", checked)
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("Its items take shades of its color, each a little different (an item's own color still wins).")
                                }
                                Label { text: qsTr("Prices") }
                                Switch {
                                    objectName: "builderCategoryPrices"
                                    checked: w.draft.hidePrice !== true
                                    onToggled: w.set("hidePrice", !checked)
                                }
                                Label { text: qsTr("🚫 No discounts") }
                                Switch {
                                    objectName: "builderCategoryNoDiscount"
                                    checked: w.draft.noDiscount === true
                                    onToggled: w.set("noDiscount", checked)
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("None of its items can be discounted or comped (cigarettes): set on all of them when saved.")
                                }
                                Label { text: qsTr("Preferential pricing applies") }
                                Switch {
                                    objectName: "builderCategoryPreferential"
                                    checked: w.draft.preferential === true
                                    onToggled: w.set("preferential", checked)
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("Customers with a preferential discount get it on this category's items by themselves (never on No discounts items).")
                                }
                                // (Retail categories always are, hospitality ones never: an event's either.)
                                Label { text: qsTr("🏷 Retail screen only"); visible: w.draft.scope === "event" }
                                Switch {
                                    objectName: "builderCategoryRetailOnly"
                                    visible: w.draft.scope === "event"
                                    checked: w.draft.retailOnly === true
                                    onToggled: w.set("retailOnly", checked)
                                    ToolTip.visible: hovered
                                    ToolTip.text: qsTr("Sold on the Retail screen only (scanned or looked up): left off the bar and restaurant menus.")
                                }
                            }
                            Label { text: qsTr("New items in it start with"); font.pixelSize: 16; font.bold: true }
                            GridLayout {
                                Layout.fillWidth: true
                                columns: 2
                                columnSpacing: 10
                                rowSpacing: 8
                                Label { text: qsTr("Kitchen ticket") }
                                ComboBox {
                                    Layout.fillWidth: true
                                    model: w.printers.map(p => p.name)
                                    currentIndex: w.printers.findIndex(p => p.id === w.draft.printer)
                                    onActivated: i => w.set("printer", w.printers[i].id)
                                }
                                Label { text: qsTr("Made at") }
                                ComboBox {
                                    Layout.fillWidth: true
                                    readonly property var opts: [{ id: "", name: qsTr("(anywhere)") }].concat(w.stations)
                                    model: opts.map(s => s.name)
                                    currentIndex: Math.max(0, opts.findIndex(s => s.id === (w.draft.station ?? "")))
                                    onActivated: i => w.set("station", opts[i].id)
                                }
                                Label { text: qsTr("Tax") }
                                ComboBox {
                                    Layout.fillWidth: true
                                    model: w.taxes.map(t => t.name)
                                    currentIndex: Math.max(0, w.taxes.findIndex(t => t.id === (w.draft.taxClass || "food")))
                                    onActivated: i => w.set("taxClass", w.taxes[i].id)
                                }
                            }

                        }
                    }
                }
                TouchScrollBar {
                    id: cardBar
                    objectName: "builderCardBar"
                    visible: cardFlick.visible && policy !== ScrollBar.AlwaysOff
                    anchors { right: cardFlick.right; top: cardFlick.top; bottom: cardFlick.bottom }
                }
                // Save and the rest: always in view, under the card.
                ColumnLayout {
                    id: cardButtons
                    anchors { left: parent.left; right: parent.right; bottom: parent.bottom; margins: 14 }
                    visible: w.editingItem || w.editingCategory || w.editingGroup
                    height: visible ? implicitHeight : 0
                    Label {
                        objectName: "builderCardPriceBookNote"
                        visible: w.editingItem && w.priceBookLocked
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: qsTr("Price book changes need an admin: Save asks for an admin's PIN (Sold Out alone doesn't).")
                        color: "#f5b940"
                        font.pixelSize: 13
                    }
                    Label {
                        objectName: "builderNotSaved"
                        visible: w.unsaved()
                        text: qsTr("● Not saved yet")
                        color: "#f5b940"
                        font.pixelSize: 14
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: w.editingGroup
                        spacing: 8
                        TouchButton {
                            objectName: "builderSaveGroup"
                            Layout.fillWidth: true
                            highlighted: true
                            text: w.draft.id ? qsTr("Save") : qsTr("Add Choice Group")
                            enabled: (w.draft.name ?? "").trim() !== ""
                            onClicked: w.saveGroupCard()
                        }
                        TouchButton {
                            objectName: "builderBackToItem"
                            visible: !!w.returnToItem
                            text: qsTr("‹ %1").arg(w.returnToItem ? (w.returnToItem.name || qsTr("New item")) : "")
                            onClicked: w.backToItem("")
                        }
                        TouchButton {
                            visible: !!w.draft.id
                            text: qsTr("Remove…")
                            onClicked: removeGroupDialog.open()
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: w.editingItem
                        spacing: 8
                        TouchButton {
                            objectName: "builderSave"
                            Layout.fillWidth: true
                            highlighted: true
                            text: w.draft.id ? qsTr("Save") : qsTr("Add to the Menu")
                            enabled: (w.draft.name ?? "").trim() !== ""
                            onClicked: w.saveItem()
                        }
                        TouchButton {
                            objectName: "builderDuplicate"
                            visible: !!w.draft.id
                            text: qsTr("Duplicate")
                            onClicked: {
                                w.idsBefore = w.allItems.map(i => i.id)
                                w.pos.duplicateMenuItem(w.draft.id)
                            }
                        }
                        TouchButton {
                            objectName: "builderRemove"
                            visible: !!w.draft.id
                            text: qsTr("Remove…")
                            onClicked: removeDialog.open()
                        }
                        TouchButton {
                            visible: !!w.draft.id
                            text: qsTr("More…")
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Every setting: delivery price, recipe, by weight, discounts…")
                            onClicked: {
                                const b = w
                                b.leave(() => b.zone.controller.jumpTo("admin-menu"))
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: w.editingCategory
                        spacing: 8
                        TouchButton {
                            objectName: "builderSaveCategory"
                            Layout.fillWidth: true
                            highlighted: true
                            text: w.draft.id ? qsTr("Save") : qsTr("Add Category")
                            enabled: (w.draft.name ?? "").trim() !== ""
                            onClicked: w.saveCategoryCard()
                        }
                        TouchButton {
                            visible: !!w.draft.id
                            text: qsTr("Remove")
                            enabled: !!w.category && w.category.count === 0
                            ToolTip.visible: hovered && !enabled
                            ToolTip.text: qsTr("Move or remove its items first.")
                            onClicked: {
                                w.pos.deleteCategory(w.draft.id)
                                w.editingCategory = false
                            }
                        }
                    }
                }
            }
        }
    }

    // Many at once: "Carne Asada 3.50" a line, or "Tacos: Carne Asada 3.50, Al Pastor 3.25".
    // A spreadsheet saved as CSV (a USB stick, this computer): read here,
    // shown, then added.
    FileDialog {
        id: importFile
        title: qsTr("A menu saved as CSV")
        nameFilters: [qsTr("Menus and spreadsheets saved as CSV (*.csv *.tsv *.txt *.json)"), qsTr("All files (*)")]
        onAccepted: {
            importDialog.read = w.zone.controller.readMenuFile(selectedFile)
            importDialog.open()
        }
    }
    MenuBuilderImport {
        id: importDialog
        menu: w
    }
    MenuBuilderCheck {
        id: checkDialog
        menu: w
    }
    MenuBuilderStarter {
        id: templateDialog
        menu: w
    }
    Rectangle {
        id: ghost
        objectName: "builderGhost"
        property string text
        visible: w.dragId !== ""
        z: 100
        width: 200 * w.zoom
        height: 72 * w.zoom
        radius: 10
        opacity: 0.9
        border.color: "#f5b940"
        border.width: 3
        Label {
            anchors.centerIn: parent
            width: parent.width - 12
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            text: ghost.text
            color: StoreColors.ink(ghost.color)
            font.pixelSize: 17 * w.zoom
            font.bold: true
        }
    }

    MenuBuilderSeveral {
        id: severalDialog
        menu: w
    }
    MenuBuilderPrices {
        id: pricesDialog
        menu: w
    }
    MenuBuilderLike {
        id: likeDialog
        menu: w
    }
    MenuBuilderAddItem {
        id: addKindDialog
        menu: w
    }
    MenuBuilderPrint {
        id: printDialog
        menu: w
    }
    MenuBuilderTheme {
        id: themeDialog
        menu: w
    }
    MenuBuilderSizes {
        id: sizesDialog
        menu: w
    }
    MenuBuilderPicture {
        id: pictureDialog
        menu: w
    }
    Popup {
        id: moveSeveral
        objectName: "builderMoveSeveral"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(parent ? parent.width - 32 : 520, 520)
        modal: true
        padding: 16
        contentItem: ColumnLayout {
            spacing: 6
            Label { text: qsTr("Move %n item(s) to", "", w.selected.length); font.pixelSize: 20; font.bold: true }
            Repeater {
                model: w.categories
                delegate: TouchButton {
                    required property var modelData
                    objectName: "builderMoveTo-" + modelData.id
                    Layout.fillWidth: true
                    text: modelData.name
                    palette.button: modelData.color || "#343c49"
                    palette.buttonText: StoreColors.ink(modelData.color || "#343c49")
                    onClicked: {
                        // Closed first: the move rebuilds these buttons (this one too).
                        const id = modelData.id, b = w
                        moveSeveral.close()
                        b.changeSelected({ family: id })
                    }
                }
            }
            TouchButton { Layout.fillWidth: true; text: qsTr("Cancel"); onClicked: moveSeveral.close() }
        }
    }
    Popup {
        id: colorSeveral
        objectName: "builderColorSeveral"
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(parent ? parent.width - 32 : 600, 600)
        modal: true
        padding: 16
        contentItem: ColorPicker {
            pos: w.pos
            noneText: qsTr("Category's")
            onPicked: c => {
                colorSeveral.close()
                w.changeSelected({ buttonColor: c })
            }
        }
    }
    Dialog {
        id: removeSeveral
        objectName: "builderRemoveSeveral"
        title: qsTr("Remove %n item(s) from the menu?", "", w.selected.length)
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Yes | Dialog.Cancel
        onAboutToShow: DialogWords.apply(this)
        Label { text: qsTr("They come off every menu screen. Checks they're already on keep them.") }
        onAccepted: {
            const ids = w.selected
            w.pos.removeMenuItems(ids)
            for (const id of ids)
                w.zone.controller.removeItemButtons(id)
            w.selected = []
        }
    }

    // A category moved to another kind (Retail, Hospitality, Event): its items' marks change with it.
    Dialog {
        id: moveKindDialog
        objectName: "builderMoveKind"
        property int count: 0
        property bool asked: false
        readonly property string kind: w.draft.scope === "retail" ? qsTr("Retail")
                                     : w.draft.scope === "event" ? qsTr("Event") : qsTr("Hospitality")
        title: qsTr("Move %1 items to %2?").arg(Number(count).toLocaleString(Qt.locale(), "f", 0)).arg(kind)
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Yes | Dialog.Cancel
        onAboutToShow: DialogWords.apply(this)
        Label {
            width: 460
            wrapMode: Text.WordWrap
            text: qsTr("%1 and its items show in the %2 mode of Menu Builder from now on.").arg(w.draft.name ?? "").arg(moveKindDialog.kind)
        }
        onAccepted: {
            asked = true
            w.saveCategoryCard()
        }
    }

    // Leaving a card with changes: save them, drop them, or stay.
    Dialog {
        id: leaveDialog
        objectName: "builderLeaveDialog"
        property var then: null
        padding: 20
        font.pixelSize: 18
        title: qsTr("Save the changes to %1?").arg((w.draft.name ?? "").trim() || qsTr("this card"))
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        RowLayout {
            spacing: 8
            TouchButton {
                objectName: "builderLeaveSave"
                highlighted: true
                text: qsTr("Save")
                onClicked: {
                    const then = leaveDialog.then
                    leaveDialog.close()
                    w.saveCard()
                    w.waitingFor = ""; w.waitingForCategory = ""; w.waitingForGroup = ""
                    if (!w.unsaved() && then) then()   // not if the save was refused
                }
            }
            TouchButton {
                objectName: "builderLeaveDiscard"
                text: qsTr("Don't Save")
                onClicked: {
                    const then = leaveDialog.then
                    leaveDialog.close()
                    if (then) then()
                }
            }
            TouchButton { text: qsTr("Keep Editing"); onClicked: leaveDialog.close() }
        }
    }

    Dialog {
        id: removeGroupDialog
        title: qsTr("Remove %1?").arg(w.draft.name ?? "")
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Yes | Dialog.Cancel
        onAboutToShow: DialogWords.apply(this)
        Label {
            text: w.editedGroup && w.editedGroup.usedBy.length
                  ? qsTr("%1 stop asking for it.").arg(w.editedGroup.usedBy.join(", ")) : qsTr("No item asks for it.")
            wrapMode: Text.WordWrap
            width: 420
        }
        onAccepted: {
            w.pos.deleteChoiceGroup(w.draft.id)
            w.editingGroup = false
        }
    }

    Dialog {
        id: removeDialog
        title: qsTr("Remove %1 from the menu?").arg(w.draft.name ?? "")
        parent: Overlay.overlay
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Yes | Dialog.Cancel
        onAboutToShow: DialogWords.apply(this)
        Label { text: qsTr("It comes off every menu screen. Checks it's already on keep it.") }
        onAccepted: {
            w.pos.deleteMenuItemCard(w.draft.id)
            w.zone.controller.removeItemButtons(w.draft.id)
            w.editingItem = false
            w.stage = "items"
        }
    }

    // Full-Screen Mode Chooser when opening Menu Builder
    Rectangle {
        id: scopeChooser
        objectName: "builderScopeChooser"
        visible: w.choosingScope
        anchors.fill: parent
        z: 500
        color: "#14171c"
        MouseArea { anchors.fill: parent }

        ColumnLayout {
            anchors.centerIn: parent
            width: Math.min(parent.width - 48, 820)
            spacing: 22

            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("Choose Menu Builder Mode")
                font.pixelSize: 30
                font.bold: true
            }
            Label {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                opacity: 0.75
                font.pixelSize: 17
                text: qsTr("Select which catalog you want to manage right now. You can switch between Hospitality and Retail at any time.")
            }

                        RowLayout {
                Layout.fillWidth: true
                spacing: 16

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    implicitHeight: 220
                    radius: 12
                    color: "#1a355e"
                    border.color: "#3b77cc"
                    border.width: 2
                    ColumnLayout {
                        anchors.fill: parent; anchors.margins: 18; spacing: 8
                        Label { text: "🍽️"; font.pixelSize: 34; Layout.alignment: Qt.AlignHCenter }
                        Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; text: qsTr("Hospitality (F&B)"); font.pixelSize: 18; font.bold: true; color: "#ffffff" }
                        Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap; opacity: 0.85; font.pixelSize: 12; color: "#ffffff"; text: qsTr("Menu items, bar drinks, modifiers, choice groups, kitchen routing & prep times.") }
                    }
                    MouseArea { objectName: "builderModeHospitality"; anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: { w.builderScope = "hospitality"; w.choosingScope = false } }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    implicitHeight: 220
                    radius: 12
                    color: "#0d4d43"
                    border.color: "#1ba893"
                    border.width: 2
                    ColumnLayout {
                        anchors.fill: parent; anchors.margins: 18; spacing: 8
                        Label { text: "🏷️"; font.pixelSize: 34; Layout.alignment: Qt.AlignHCenter }
                        Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; text: qsTr("Retail Inventory"); font.pixelSize: 18; font.bold: true; color: "#ffffff" }
                        Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap; opacity: 0.85; font.pixelSize: 12; color: "#ffffff"; text: qsTr("Cigars, goods, UPC/EAN barcodes, unit cost, margin % & Parent/Child box costing.") }
                    }
                    MouseArea { objectName: "builderModeRetail"; anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: { w.builderScope = "retail"; w.choosingScope = false } }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredWidth: 1
                    implicitHeight: 220
                    radius: 12
                    color: "#461b57"
                    border.color: "#9938be"
                    border.width: 2
                    ColumnLayout {
                        anchors.fill: parent; anchors.margins: 18; spacing: 8
                        Label { text: "🎟️"; font.pixelSize: 34; Layout.alignment: Qt.AlignHCenter }
                        Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; text: qsTr("Events & Admissions"); font.pixelSize: 18; font.bold: true; color: "#ffffff" }
                        Label { Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap; opacity: 0.85; font.pixelSize: 12; color: "#ffffff"; text: qsTr("Tastings, admissions, ticket pricing, seating reservations, and cover charges.") }
                    }
                    MouseArea { objectName: "builderModeEvent"; anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: { w.builderScope = "event"; w.choosingScope = false } }
                }
            }
        }
    }
}
