import QtQuick
import QtQuick.Controls.Fusion
import QtQuick.Dialogs
import QtQuick.Layouts

// One editable property, rendered by schema type. Pure view: the owner feeds
// value/mixed/isSet/resolved and handles commit()/reset().
ColumnLayout {
    id: fe

    required property var field
    property EditorController editor
    // For pictures: the store's picture library.
    property PosService pos
    // The screen's controller: the guest screen's pictures from Dropbox (rows with field.addPicture).
    property LayoutController controller: null
    property var pages: []   // page choices when there's no editor: [{value, text}]
    // At least this tall (a phone: a finger's size); 0: as the style makes them.
    property real minHeight: 0
    property var value
    property bool mixed: false
    property bool isSet: value !== undefined
    property var resolved
    // What a value not set here is called ("inherited"; Store Settings > Billboards: "default").
    property string inheritedText: qsTr("inherited")
    property bool readOnly: false
    // Settings forms: edited but not saved yet; and, in search results, the
    // section the setting is in.
    property bool changed: false
    property string section: ""
    // Manager settings forms (fingers): numbers with big - and +, switches,
    // lists as rows; short ones on the same line as their name.
    property bool touch: false
    readonly property bool inline: touch && ["int", "bool", "money", "percent", "number"].includes(type)
    readonly property Component editorComponent: {
        switch (fe.type) {
        case "text": return textArea
        case "int": return touch ? stepper : spin
        case "bool": return touch ? onOff : check
        case "enum": return combo
        case "color": return colorField
        case "texture": return textureCombo
        case "font": return fontCombo
        case "page": return pageCombo
        case "pageList": return pageList
        case "money": return numberField
        case "percent": return numberField
        case "number": return numberField
        case "pin": return pinField
        case "password": return passwordField
        case "image": return imagePicker
        case "rows": return rowsField
        case "info": return infoText
        case "date": return dateField
        case "datetime": return dateField
        case "time": return dateField
        default: return textField
        }
    }

    signal commit(var newValue)
    signal reset()

    readonly property string type: field.type
    readonly property bool inheritable: field.inheritable === true
    readonly property real scaleBy: field.scale ?? 1
    // What to show when nothing is set here: the inherited value.
    readonly property var shown: mixed ? undefined : (isSet ? value : (resolved ?? field.default))

    spacing: 2
    Layout.fillWidth: true

    Label {
        visible: fe.section !== ""
        text: fe.section
        color: EditorStyle.accent
        font.pixelSize: 11
        font.bold: true
    }
    RowLayout {
        Layout.fillWidth: true
        Label {
            text: fe.field.label
            color: fe.inline ? palette.windowText : EditorStyle.muted
            font.pixelSize: fe.inline ? 14 : 12
            Layout.fillWidth: true
            elide: fe.inline ? Text.ElideNone : Text.ElideRight
            wrapMode: fe.inline ? Text.WordWrap : Text.NoWrap
        }
        Label {
            visible: fe.changed
            text: qsTr("changed")
            color: EditorStyle.warning
            font.pixelSize: 11
            font.bold: true
        }
        Label {
            visible: fe.mixed
            text: qsTr("mixed")
            color: EditorStyle.warning
            font.pixelSize: 11
        }
        Label {
            visible: fe.inheritable && !fe.isSet && !fe.mixed
            text: fe.inheritedText
            color: EditorStyle.muted
            font.pixelSize: 11
            font.italic: true
        }
        ToolButton {
            visible: fe.inheritable && fe.isSet
            text: "↺"
            implicitHeight: 20
            implicitWidth: 24
            ToolTip.visible: hovered
            ToolTip.text: qsTr("Reset to inherited")
            onClicked: fe.reset()
        }
        Loader {
            active: fe.inline
            visible: active
            Layout.minimumHeight: active ? fe.minHeight : 0
            sourceComponent: fe.inline ? fe.editorComponent : null
        }
    }

    Loader {
        active: !fe.inline
        visible: active
        Layout.minimumHeight: active ? fe.minHeight : 0
        Layout.fillWidth: true
        sourceComponent: fe.inline ? null : fe.editorComponent
    }

    Label {
        visible: !!fe.field.hint
        text: fe.field.hint ?? ""
        color: EditorStyle.muted
        font.pixelSize: 11
        wrapMode: Text.WordWrap
        Layout.fillWidth: true
    }

    // A picture: one of the store's, the store logo, or a file from this computer.
    Component {
        id: imagePicker
        RowLayout {
            spacing: 6
            readonly property var library: fe.pos ? fe.pos.storeImages.filter(p => p.kind !== "font") : []
            readonly property string current: fe.mixed || !fe.isSet || fe.value == null ? "" : String(fe.value)
            readonly property var opts: {
                const o = [{ ref: "", name: fe.inheritable && !fe.isSet ? qsTr("(inherit)") : qsTr("(none)") },
                           { ref: "logo:", name: qsTr("The store logo") }]
                for (const p of library)
                    o.push({ ref: p.ref, name: p.name })
                if (current !== "" && !o.some(x => x.ref === current))
                    o.push({ ref: current, name: current })   // a path or resource set earlier
                return o
            }
            Rectangle {
                objectName: "imagePreview"
                implicitWidth: 56
                implicitHeight: 40
                color: "#10141a"
                border.color: EditorStyle.muted
                radius: 4
                Image {
                    anchors.fill: parent
                    anchors.margins: 2
                    fillMode: Image.PreserveAspectFit
                    asynchronous: true
                    source: {
                        const ref = parent.parent.current || (fe.resolved ?? "")
                        return fe.pos ? (fe.pos.imageRevision < 0 ? undefined : fe.pos.imageUrl(ref)) : ref
                    }
                }
            }
            ComboBox {
                Layout.minimumHeight: fe.minHeight
                objectName: "imageChoice"
                Layout.fillWidth: true
                enabled: !fe.readOnly
                model: parent.opts.map(o => o.name)
                currentIndex: fe.mixed ? -1 : Math.max(0, parent.opts.findIndex(o => o.ref === parent.current))
                displayText: fe.mixed ? qsTr("(mixed)") : currentText
                onActivated: index => {
                    const ref = parent.opts[index].ref
                    if (ref === "" && fe.inheritable) fe.reset()
                    else fe.commit(ref)
                }
            }
            Button {
                Layout.minimumHeight: fe.minHeight
                objectName: "imageAdd"
                text: qsTr("Add Picture…")
                enabled: !fe.readOnly && !!fe.pos
                onClicked: pictureFile.choose()
            }
            PicturePicker {
                id: pictureFile
                pos: fe.pos
                title: qsTr("A picture for the store")
                onPicked: (path) => {
                    const ref = fe.pos.addImageFile(path)
                    if (ref !== "")
                        fe.commit(ref)
                }
            }
        }
    }

    Component {
        id: textField
        TextField {
            id: tfInput
            Layout.minimumHeight: fe.minHeight
            text: fe.mixed || !fe.isSet || fe.value == null ? "" : String(fe.value)
            placeholderText: fe.mixed ? qsTr("(mixed)") : (fe.resolved !== undefined ? String(fe.resolved) : "")
            selectByMouse: true
            readOnly: fe.readOnly
            property double lastKeyMs: 0
            property int fastStreak: 0
            property string lockedUpc: ""
            Component.onCompleted: {
                if (fe.field && fe.field.key === "upc")
                    tfInput.lockedUpc = String(fe.value ?? "").trim()
            }
            Connections {
                target: fe
                function onValueChanged() {
                    if (fe.field && fe.field.key === "upc" && !tfInput.activeFocus)
                        tfInput.lockedUpc = String(fe.value ?? "").trim()
                }
            }
            Keys.onPressed: (event) => {
                if (fe.field && fe.field.key === "upc") {
                    const now = Date.now()
                    const dt = now - tfInput.lastKeyMs
                    tfInput.lastKeyMs = now
                    if (dt < 55 && event.text && event.text.length > 0)
                        tfInput.fastStreak += 1
                    else if (dt >= 55)
                        tfInput.fastStreak = 0

                    // If UPC was already populated, do NOT accept the keystroke here so Main.qml catches the scan
                    // and jumps to the scanned item!
                    if (tfInput.lockedUpc !== "" && (tfInput.fastStreak >= 2 || event.key === Qt.Key_Return || event.key === Qt.Key_Enter)) {
                        tfInput.text = tfInput.lockedUpc
                        event.accepted = false
                        return
                    }
                }
            }
            onTextEdited: {
                if (fe.field && fe.field.key === "upc") {
                    if (tfInput.lockedUpc !== "" && tfInput.fastStreak >= 2) {
                        tfInput.text = tfInput.lockedUpc
                        return
                    }
                    // If the user manually cleared the UPC field via Backspace, unlock it for scanning
                    if (tfInput.text.trim() === "")
                        tfInput.lockedUpc = ""
                }
                if (text !== (fe.isSet && fe.value != null ? String(fe.value) : ""))
                    fe.commit(text)
            }
            onAccepted: {
                if (fe.field && fe.field.key === "upc" && tfInput.lockedUpc !== "" && tfInput.fastStreak >= 2) {
                    tfInput.text = tfInput.lockedUpc
                    return
                }
                if (text !== (fe.isSet && fe.value != null ? String(fe.value) : ""))
                    fe.commit(text.trim())
                if (fe.field && fe.field.key === "upc" && text.trim() !== "")
                    tfInput.lockedUpc = text.trim()
            }
            onEditingFinished: {
                if (text !== (fe.isSet && fe.value != null ? String(fe.value) : ""))
                    fe.commit(text.trim())
                if (fe.field && fe.field.key === "upc")
                    tfInput.lockedUpc = text.trim()
            }
        }
    }

    Component {
        id: textArea
        TextArea {
            text: fe.mixed ? "" : (fe.value ?? "")
            placeholderText: fe.mixed ? qsTr("(mixed)") : ""
            wrapMode: TextEdit.Wrap
            selectByMouse: true
            onActiveFocusChanged: if (!activeFocus && text !== (fe.value ?? "")) fe.commit(text)
        }
    }

    Component {
        id: spin
        SpinBox {
            Layout.minimumHeight: fe.minHeight
            from: (fe.field.min ?? -99999)
            to: (fe.field.max ?? 99999)
            editable: true
            value: fe.shown !== undefined ? Math.round(Number(fe.shown) * fe.scaleBy) : 0
            opacity: fe.isSet || fe.mixed ? 1 : 0.6
            onValueModified: fe.commit(fe.scaleBy === 1 ? value : value / fe.scaleBy)
        }
    }

    Component {
        id: check
        CheckBox {
            tristate: fe.mixed
            checkState: fe.mixed ? Qt.PartiallyChecked : (fe.shown === true ? Qt.Checked : Qt.Unchecked)
            text: qsTr("Yes")
            onClicked: fe.commit(checkState === Qt.Checked)
        }
    }

    Component {
        id: combo
        ComboBox {
            Layout.minimumHeight: fe.minHeight
            readonly property var opts: (fe.inheritable ? [{ value: "__inherit__", text: qsTr("(inherit)") }] : [])
                                        .concat(fe.field.options ?? [])
            model: opts
            textRole: "text"
            valueRole: "value"
            currentIndex: {
                if (fe.mixed) return -1
                if (fe.inheritable && !fe.isSet) return 0
                return Math.max(0, opts.findIndex(o => o.value === fe.value))
            }
            displayText: fe.mixed ? qsTr("(mixed)") : currentText
            onActivated: index => {
                const v = opts[index].value
                if (v === "__inherit__") fe.reset()
                else fe.commit(v)
            }
        }
    }

    Component {
        id: colorField
        RowLayout {
            spacing: 6
            Rectangle {
                implicitWidth: fe.touch ? 44 : 32
                implicitHeight: fe.touch ? 40 : 28
                radius: 4
                color: fe.shown ?? "transparent"
                border.color: EditorStyle.border
                opacity: fe.isSet ? 1 : 0.6
                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: colorDialog.open()
                }
            }
            TextField {
                Layout.minimumHeight: fe.minHeight
                Layout.fillWidth: true
                // value and isSet update separately; never hand undefined to text.
                readonly property string current: fe.mixed || !fe.isSet || fe.value == null ? "" : String(fe.value)
                text: current
                placeholderText: fe.mixed ? qsTr("(mixed)") : (fe.resolved ?? fe.field.emptyText ?? "#rrggbb")
                selectByMouse: true
                onEditingFinished: {
                    if (text === current) return
                    if (text === "") fe.reset()
                    else fe.commit(text)
                }
            }
            // The store's colors, by touch (the same as the Menu Builder's).
            Popup {
                id: colorDialog
                objectName: "fieldColorPopup"
                parent: Overlay.overlay
                anchors.centerIn: parent
                width: Math.min(parent ? parent.width - 32 : 600, 600)
                modal: true
                padding: 16
                contentItem: ColorPicker {
                    pos: fe.pos
                    noneText: fe.inheritable ? qsTr("(inherit)") : (fe.field.emptyText ?? "")
                    color: fe.isSet && !fe.mixed && fe.value ? String(fe.value) : ""
                    onPicked: c => {
                        if (c === "") fe.reset()
                        else fe.commit(c)
                        colorDialog.close()
                    }
                }
            }
        }
    }

    Component {
        id: textureCombo
        ComboBox {
            Layout.minimumHeight: fe.minHeight
            readonly property var opts: (fe.inheritable ? [qsTr("(inherit)")] : []).concat([qsTr("(none)")])
                                        .concat(fe.editor ? fe.editor.textures : [])
            model: opts
            currentIndex: {
                if (fe.mixed) return -1
                if (fe.inheritable && !fe.isSet) return 0
                if (!fe.value) return fe.inheritable ? 1 : 0
                return Math.max(0, opts.indexOf(fe.value))
            }
            displayText: fe.mixed ? qsTr("(mixed)") : currentText
            onActivated: index => {
                const first = fe.inheritable ? 1 : 0
                if (fe.inheritable && index === 0) fe.reset()
                else if (index === first) fe.commit("")
                else fe.commit(opts[index])
            }
        }
    }

    // A font: this screen's and the store's (Add Font… brings one in for every screen).
    Component {
        id: fontCombo
        RowLayout {
            spacing: 6
            ComboBox {
                Layout.minimumHeight: fe.minHeight
                objectName: "fontChoice"
                Layout.fillWidth: true
                // Again when the store's fonts change.
                readonly property var opts: [qsTr("(inherit)")].concat(fe.pos ? (fe.pos.imageRevision < 0 ? undefined : Qt.fontFamilies())
                                                                              : Qt.fontFamilies())
                model: opts
                currentIndex: fe.mixed ? -1 : (!fe.isSet ? 0 : Math.max(0, opts.indexOf(fe.value)))
                displayText: fe.mixed ? qsTr("(mixed)") : (!fe.isSet && fe.resolved ? fe.resolved + qsTr(" (inherited)") : currentText)
                onActivated: index => index === 0 ? fe.reset() : fe.commit(opts[index])
                font.family: currentIndex > 0 ? currentText : Qt.application.font.family   // what it looks like
            }
            Button {
                Layout.minimumHeight: fe.minHeight
                objectName: "fontAdd"
                visible: !!fe.pos
                text: qsTr("Add Font…")
                onClicked: fontFile.open()
            }
            FileDialog {
                id: fontFile
                title: qsTr("A font for the store")
                nameFilters: [qsTr("Fonts (*.ttf *.otf)")]
                onAccepted: fe.pos.addImageFile(selectedFile.toString())
            }
        }
    }

    Component {
        id: pageCombo
        ComboBox {
            Layout.minimumHeight: fe.minHeight
            // From the editor, or the owner's list (admin forms); field.emptyText names "none".
            readonly property var opts: {
                const list = fe.editor ? (fe.editor.revision >= 0 ? fe.editor.pageOptions() : []) : fe.pages   // compared: new pages show
                return list.map((o, i) => i === 0 && o.value === "" && fe.field.emptyText
                                ? { value: "", text: fe.field.emptyText } : o)
            }
            model: opts
            textRole: "text"
            valueRole: "value"
            currentIndex: fe.mixed ? -1 : Math.max(0, opts.findIndex(o => o.value === (fe.value ?? "")))
            displayText: fe.mixed ? qsTr("(mixed)") : currentText
            onActivated: index => fe.commit(opts[index].value)
        }
    }

    // Money (dollars.cents) and percent: decimal entry, committed as a number.
    Component {
        id: numberField
        TextField {
            Layout.minimumHeight: fe.minHeight
            id: numField
            readonly property int decimals: fe.type === "money" ? 2 : 3
            // Money with its cents; a percent as typed (18, 4.5), not 18.000.
            text: fe.mixed || fe.value === undefined ? ""
                : fe.type === "money" ? Number(fe.value).toFixed(2) : String(parseFloat(Number(fe.value).toFixed(decimals)))
            implicitWidth: fe.inline ? 150 : 200
            horizontalAlignment: fe.inline ? Text.AlignRight : Text.AlignLeft
            placeholderText: fe.mixed ? qsTr("(mixed)") : "0"
            readOnly: fe.readOnly
            selectByMouse: true
            inputMethodHints: Qt.ImhFormattedNumbersOnly
            validator: DoubleValidator { bottom: 0; decimals: numField.decimals; notation: DoubleValidator.StandardNotation }
            onEditingFinished: {
                const v = Number(text === "" ? 0 : text)
                if (!isNaN(v) && v !== Number(fe.value)) fe.commit(v)
            }
        }
    }

    // A date ("2026-11-01"), a date and time ("2026-10-09 7:00 PM") or a time: on the calendar,
    // not typed. Empty allowed unless the field says required (field.required).
    Component {
        id: dateField
        DateField {
            Layout.fillWidth: true
            Layout.maximumWidth: 420
            Layout.minimumHeight: Math.max(fe.minHeight, 52)
            implicitHeight: 52
            mode: fe.type
            value: fe.mixed || fe.value == null ? "" : String(fe.value)
            placeholder: fe.mixed ? qsTr("(mixed)") : fe.type === "time" ? qsTr("Choose a time") : qsTr("Choose a date")
            title: fe.field.label ?? ""
            allowClear: fe.field.required !== true
            readOnly: fe.readOnly
            onPicked: v => { if (v !== String(fe.value ?? "")) fe.commit(v) }
        }
    }

    // Write-only PIN: shows dots, never the stored value.
    Component {
        id: pinField
        TextField {
            Layout.minimumHeight: fe.minHeight
            text: fe.value ?? ""
            echoMode: TextInput.Password
            placeholderText: fe.field.hint ?? ""
            inputMethodHints: Qt.ImhDigitsOnly
            validator: RegularExpressionValidator { regularExpression: /[0-9]{0,8}/ }
            onEditingFinished: if (text !== (fe.value ?? "")) fe.commit(text)
        }
    }

    Component {
        id: passwordField
        TextField {
            Layout.minimumHeight: fe.minHeight
            text: fe.value ?? ""
            echoMode: TextInput.Password
            selectByMouse: true
            onEditingFinished: if (text !== (fe.value ?? "")) fe.commit(text)
        }
    }

    Component {
        id: pageList
        TextField {
            Layout.minimumHeight: fe.minHeight
            // An Array, or Qt's list from C++ (not an Array from Qt 6.12 on).
            readonly property var shown: fe.value !== null && typeof fe.value === "object" && typeof fe.value.length === "number"
                                       ? Array.from(fe.value) : []
            text: shown.join(", ")
            placeholderText: qsTr("page-id, page-id, ...")
            selectByMouse: true
            onEditingFinished: {
                const ids = text.split(",").map(s => s.trim()).filter(s => s.length > 0)
                if (ids.join(",") !== shown.join(","))
                    fe.commit(ids)
            }
        }
    }
    // A whole number by touch: big - and +, the number typed in between.
    // field.zeroText names 0 ("Never"); field.step (1).
    Component {
        id: stepper
        RowLayout {
            spacing: 4
            readonly property int lo: fe.field.min ?? 0
            readonly property int hi: fe.field.max ?? 99999
            readonly property int step: fe.field.step ?? 1
            readonly property int v: fe.shown !== undefined && fe.shown !== null && fe.shown !== "" ? Math.round(Number(fe.shown)) : lo
            function set(n) {
                n = Math.max(lo, Math.min(hi, n))
                if (n !== v) fe.commit(n)
            }
            Button {
                Layout.minimumHeight: fe.minHeight
                objectName: "stepDown"
                text: "−"
                font.pixelSize: 20
                implicitWidth: 48
                implicitHeight: 44
                autoRepeat: true
                enabled: !fe.readOnly && parent.v > parent.lo
                onClicked: parent.set(parent.v % parent.step ? parent.v - parent.v % parent.step : parent.v - parent.step)
            }
            TextField {
                Layout.minimumHeight: fe.minHeight
                id: stepValue
                objectName: "stepValue"
                implicitWidth: 112
                implicitHeight: 44
                horizontalAlignment: Text.AlignHCenter
                font.pixelSize: 16
                readOnly: fe.readOnly
                inputMethodHints: Qt.ImhDigitsOnly
                validator: IntValidator { bottom: 0; top: 99999 }
                readonly property string shownText: parent.v === 0 && fe.field.zeroText ? fe.field.zeroText : String(parent.v)
                text: activeFocus ? String(parent.v) : shownText
                onActiveFocusChanged: if (activeFocus) { text = String(parent.v); selectAll() }
                onEditingFinished: {
                    if (text !== "") parent.set(parseInt(text))
                    text = Qt.binding(() => activeFocus ? String(parent.v) : shownText)
                }
            }
            Button {
                Layout.minimumHeight: fe.minHeight
                objectName: "stepUp"
                text: "+"
                font.pixelSize: 20
                implicitWidth: 48
                implicitHeight: 44
                autoRepeat: true
                enabled: !fe.readOnly && parent.v < parent.hi
                onClicked: parent.set(parent.v - parent.v % parent.step + parent.step)
            }
        }
    }

    // Read only: something to know (Store Settings -> About).
    Component {
        id: infoText
        Label {
            objectName: "infoText"
            text: fe.value == null ? "" : String(fe.value)
            wrapMode: Text.Wrap   // between words; a long folder path anywhere
            textFormat: Text.PlainText
            font.pixelSize: 14
        }
    }

    // On or off by touch.
    Component {
        id: onOff
        Switch {
            objectName: "onOff"
            checked: fe.shown === true
            enabled: !fe.readOnly
            text: checked ? qsTr("On") : qsTr("Off")
            implicitHeight: 44
            onToggled: fe.commit(checked)
        }
    }

    // A list kept as text, edited as rows: field.columns [{label, type: text |
    // int | number | money | enum, options, width}]; each line read with
    // field.pattern (a regex, one group a column) and written with field.format
    // ("%1 = %2"); lines split by field.split (a regex, default a new line) and
    // joined with field.join. field.max rows; field.addText on the add button.
    // field.addPicture: a second button's text, for a guest screen picture from
    // Dropbox (controller.addGuestPicture); a row "image:..." then shows the
    // picture and its name, a row "video:..." its name and a Sound switch.
    Component {
        id: rowsField
        ColumnLayout {
            id: rowsBox
            spacing: 4
            readonly property var cols: fe.field.columns ?? [{ label: "", type: "text" }]
            readonly property string current: fe.mixed || fe.value == null ? "" : String(fe.value)
            property var rows: []
            // Too narrow for every column side by side (4 or more columns): each row becomes a card, two
            // fields a line, each with its own name over it, instead of squeezing the fields unreadable.
            readonly property bool stacked: cols.length > 3
                && width < cols.reduce((t, c) => t + (c.width || 160) + 4, 0) + 60
            function parse(text) {
                const split = new RegExp(fe.field.split ?? "\\n")
                const pattern = fe.field.pattern ? new RegExp(fe.field.pattern, "i") : null
                const out = []
                for (const line of text.split(split)) {
                    if (line.trim() === "") continue
                    const m = pattern ? line.match(pattern) : null
                    out.push(cols.map((c, i) => m ? (m[i + 1] ?? "").trim() : (i === 0 ? line.trim() : "")))
                }
                return out
            }
            function write(list) {
                const format = fe.field.format ?? "%1"
                // Only whole rows: one still being filled in waits on the screen.
                return list.filter(r => r.every(x => String(x).trim() !== ""))
                           .map(r => r.reduce((t, x, i) => t.split("%" + (i + 1)).join(String(x).trim()), format))
                           .join(fe.field.join ?? "\n")
            }
            function load() { if (write(rows) !== current) rows = parse(current) }
            function save() { const t = write(rows); if (t !== current) fe.commit(t) }
            Component.onCompleted: load()
            onCurrentChanged: load()

            // Column names over the rows (more than one column).
            RowLayout {
                visible: rowsBox.cols.length > 1 && rowsBox.rows.length > 0 && !rowsBox.stacked
                Layout.fillWidth: true
                spacing: 4
                Repeater {
                    model: rowsBox.cols
                    Label {
                        required property var modelData
                        text: modelData.label ?? ""
                        color: EditorStyle.muted
                        font.pixelSize: 11
                        // Every column shares the row: its width is what it gets when there's room, and it
                        // shrinks (to 60) on a narrow screen instead of pushing the last columns out of view.
                        Layout.fillWidth: true
                        Layout.preferredWidth: modelData.width || 160
                        Layout.minimumWidth: 60
                        elide: Text.ElideRight
                    }
                }
                Item { implicitWidth: 44 }
            }
            Repeater {
                model: rowsBox.rows.length
                GridLayout {
                    id: rowLine
                    required property int index
                    Layout.fillWidth: true
                    // Side by side; or (stacked) a card of two fields a line, a line under each row.
                    columns: rowsBox.stacked ? 2 : -1
                    columnSpacing: 4
                    rowSpacing: 4
                    Layout.bottomMargin: rowsBox.stacked ? 10 : 0
                    Repeater {
                        model: rowsBox.cols
                        ColumnLayout {
                            id: cell
                            required property var modelData
                            required property int index
                            readonly property int row: rowLine.index
                            readonly property string cellValue: (rowsBox.rows[row] ?? [])[index] ?? ""
                            function put(v) {
                                rowsBox.rows[row][index] = String(v)
                                rowsBox.save()
                            }
                            spacing: 2
                            Layout.fillWidth: true
                            Layout.preferredWidth: rowsBox.stacked ? 100 : (modelData.width || 160)
                            Layout.minimumWidth: 60
                            // Stacked: the field's name over it (the column names row is hidden).
                            Label {
                                visible: rowsBox.stacked
                                text: cell.modelData.label ?? ""
                                color: EditorStyle.muted
                                font.pixelSize: 11
                                Layout.fillWidth: true
                                elide: Text.ElideRight
                            }
                          Loader {
                            Layout.fillWidth: true
                            sourceComponent: cell.modelData.type === "enum" ? cellCombo
                                           : fe.field.addPicture && cell.cellValue.startsWith("image:") ? cellPicture
                                           : fe.field.addPicture && cell.cellValue.startsWith("video:") ? cellVideo : cellText
                            // A video ("video:/home/pi/Pictures/Guest Screen/sale.mp4", "#sound" at the end
                            // when it plays with its sound; guestslides.hh): its name and a Sound switch.
                            Component {
                                id: cellVideo
                                RowLayout {
                                    id: videoRow
                                    objectName: "rowVideo"
                                    spacing: 8
                                    readonly property bool sound: cell.cellValue.endsWith("#sound")
                                    Rectangle {
                                        implicitWidth: 78
                                        implicitHeight: 44
                                        color: "#10141a"
                                        border.color: EditorStyle.muted
                                        radius: 4
                                        Label {
                                            anchors.centerIn: parent
                                            text: "▶ " + qsTr("Video")
                                            color: EditorStyle.text
                                            font.pixelSize: 13
                                        }
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: cell.cellValue.slice(6).replace(/#sound$/, "").split("/").pop()
                                        elide: Text.ElideMiddle
                                        color: EditorStyle.text
                                    }
                                    // Its sound on the guest monitor's speakers (muted while a check is open).
                                    Switch {
                                        objectName: "rowVideoSound"
                                        Layout.minimumHeight: Math.max(fe.minHeight, 64)
                                        implicitHeight: 64
                                        text: qsTr("Sound")
                                        checked: videoRow.sound
                                        enabled: !fe.readOnly && !!fe.controller
                                        onToggled: {
                                            cell.put(fe.controller.guestVideoSound(cell.cellValue, checked))
                                            rowsBox.rows = rowsBox.rows.slice()   // this row's line as it is now
                                        }
                                    }
                                }
                            }
                            // A picture: small, with its name ("image:store:guest-sale.jpg" -> guest-sale.jpg).
                            Component {
                                id: cellPicture
                                RowLayout {
                                    id: picRow
                                    objectName: "rowPicture"
                                    spacing: 8
                                    readonly property string ref: cell.cellValue.slice(6)
                                    Rectangle {
                                        implicitWidth: 78
                                        implicitHeight: 44
                                        color: "#10141a"
                                        border.color: EditorStyle.muted
                                        radius: 4
                                        Image {
                                            anchors.fill: parent
                                            anchors.margins: 2
                                            fillMode: Image.PreserveAspectFit
                                            asynchronous: true
                                            sourceSize.width: 156
                                            sourceSize.height: 88
                                            source: {
                                                const ref = picRow.ref
                                                return fe.pos ? (fe.pos.imageRevision < 0 ? undefined : fe.pos.imageUrl(ref)) : ref
                                            }
                                        }
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: picRow.ref.replace(/^store:/, "").split("/").pop()
                                        elide: Text.ElideMiddle
                                        color: EditorStyle.text
                                    }
                                }
                            }
                            Component {
                                id: cellText
                                TextField {
                                    Layout.minimumHeight: fe.minHeight
                                    objectName: "rowCell"
                                    implicitHeight: 44
                                    text: cell.cellValue
                                    placeholderText: cell.modelData.placeholder ?? ""
                                    readOnly: fe.readOnly
                                    horizontalAlignment: cell.modelData.type === "text" || cell.modelData.type === "string" || !cell.modelData.type ? Text.AlignLeft : Text.AlignRight
                                    inputMethodHints: cell.modelData.type === "int" ? Qt.ImhDigitsOnly
                                                    : cell.modelData.type === "number" || cell.modelData.type === "money" ? Qt.ImhFormattedNumbersOnly : Qt.ImhNone
                                    onEditingFinished: if (text !== cell.cellValue) cell.put(cell.modelData.type === "money" && text !== "" ? Number(text).toFixed(2) : text)
                                }
                            }
                            Component {
                                id: cellCombo
                                ComboBox {
                                    Layout.minimumHeight: fe.minHeight
                                    implicitHeight: 44
                                    model: cell.modelData.options ?? []
                                    textRole: "text"
                                    valueRole: "value"
                                    enabled: !fe.readOnly
                                    currentIndex: Math.max(0, (cell.modelData.options ?? []).findIndex(o => String(o.value).toLowerCase() === cell.cellValue.toLowerCase()))
                                    onActivated: i => cell.put(cell.modelData.options[i].value)
                                }
                            }
                          }
                        }
                    }
                    // field.reorder: a row moved up (the order they're shown in).
                    Button {
                        Layout.minimumHeight: fe.minHeight
                        objectName: "rowUp"
                        visible: fe.field.reorder === true
                        text: "▲"
                        implicitWidth: 44
                        implicitHeight: 44
                        enabled: !fe.readOnly && rowLine.index > 0
                        onClicked: {
                            const r = rowsBox.rows.slice()
                            const moved = r.splice(rowLine.index, 1)[0]
                            r.splice(rowLine.index - 1, 0, moved)
                            rowsBox.rows = r
                            rowsBox.save()
                        }
                    }
                    Button {
                        Layout.minimumHeight: fe.minHeight
                        objectName: "rowDown"
                        visible: fe.field.reorder === true
                        text: "▼"
                        implicitWidth: 44
                        implicitHeight: 44
                        enabled: !fe.readOnly && rowLine.index < rowsBox.rows.length - 1
                        onClicked: {
                            const r = rowsBox.rows.slice()
                            const moved = r.splice(rowLine.index, 1)[0]
                            r.splice(rowLine.index + 1, 0, moved)
                            rowsBox.rows = r
                            rowsBox.save()
                        }
                    }
                    Button {
                        Layout.minimumHeight: fe.minHeight
                        objectName: "rowRemove"
                        text: "✕"
                        implicitWidth: 44
                        implicitHeight: 44
                        enabled: !fe.readOnly
                        onClicked: {
                            const box = rowsBox   // (by name it's gone once this row's button is)
                            const r = box.rows.slice()
                            r.splice(rowLine.index, 1)
                            // The change goes to the form first: taking the last row away takes this button
                            // away too, and nothing after that runs (owner 2026-12-16: a video removed with
                            // ✕ left Save grayed out).
                            const t = box.write(r)
                            if (t !== box.current)
                                fe.commit(t)
                            box.rows = r
                        }
                    }
                }
            }
            Button {
                Layout.minimumHeight: fe.minHeight
                objectName: "rowAdd"
                visible: !fe.readOnly && (!fe.field.max || rowsBox.rows.length < fe.field.max)
                text: fe.field.addText ?? qsTr("+ Add")
                implicitHeight: 44
                onClicked: {
                    // A new row: an enum starts on its first choice (one not
                    // in another row yet, for a column marked unique).
                    rowsBox.rows = rowsBox.rows.concat([rowsBox.cols.map((c, i) => {
                        if (c.type !== "enum" || !c.options || !c.options.length) return ""
                        const free = c.unique ? c.options.find(o => !rowsBox.rows.some(r => String(r[i]).toLowerCase() === String(o.value)))
                                              : null
                        return String((free ?? c.options[0]).value)
                    })])
                }
            }
            // A picture for the guest screen, from Dropbox: kept by the store and saved on the list
            // at once (addGuestPicture); here too, so this form's Save keeps it.
            Button {
                Layout.minimumHeight: fe.minHeight
                objectName: "rowAddPicture"
                visible: !!fe.field.addPicture && !!fe.controller && !fe.readOnly
                         && (!fe.field.max || rowsBox.rows.length < fe.field.max)
                text: fe.field.addPicture ?? ""
                implicitHeight: 44
                onClicked: if (guestPictures.item) guestPictures.item.picker.open()
            }
            // Only made for the list that has the button (closed until it's touched).
            Loader {
                id: guestPictures
                active: !!fe.field.addPicture && !!fe.controller
                sourceComponent: Item {
                    property alias picker: guestPicker
                    GuestPicturePicker {
                        id: guestPicker
                        controller: fe.controller
                        onPicked: (path) => {
                            const line = fe.controller ? fe.controller.addGuestPicture(path, fe.field.guestList !== false) : ""
                            if (line === "" || rowsBox.rows.some(r => r[0] === line))
                                return
                            rowsBox.rows = rowsBox.rows.concat([[line]])
                            rowsBox.save()
                        }
                    }
                }
            }
        }
    }
}
