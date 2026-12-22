import QtQuick
import QtQuick.Controls.Fusion
import QtQuick.Layouts

// Reports on screen: pick a report and a day (today is live; closed days
// show what was saved at End of Day). props.report picks the first report.
Item {
    id: w
    property ZoneItem zone
    readonly property PosService pos: zone ? zone.pos : null
    readonly property string face: zone.st.font ?? "DejaVu Sans"
    readonly property color ink: zone.st.textColor ?? "white"
    // Upright (a phone): bigger, and the choices in fewer columns.
    readonly property bool narrow: zone ? zone.narrow : false
    readonly property real unit: narrow ? Math.max(12, Math.min(40, w.width * 0.038))
                                        : Math.max(12, Math.min(26, w.width * 0.022))
    // Two rows of names, or more when the longest (in this language) would
    // have to shrink to fit its key.
    readonly property int reportColumns: {
        if (narrow)
            return 4
        const gap = w.unit * 0.3
        for (let rows = 2; rows < 5; ++rows) {
            const cols = Math.ceil(reportIds.length / rows)
            if ((w.width - w.unit * 1.2 - (cols - 1) * gap) / cols >= longestName.width + 14)
                return cols
        }
        return Math.ceil(reportIds.length / 5)
    }
    TextMetrics {
        id: longestName
        font.pixelSize: Math.max(10, w.keyH * 0.36)
        font.bold: true
        text: w.reportIds.reduce((a, r) => r.label.length > a.length ? r.label : a, "")
    }
    readonly property real keyH: Math.max(w.unit * 2.2, w.zone ? w.zone.touch(46) : 0)

    readonly property var reportIds: [
        { id: "eod", label: qsTr("End of Day") },
        { id: "sales", label: qsTr("Sales") }, { id: "items", label: qsTr("Items") },
        { id: "categories", label: qsTr("Categories") }, { id: "gp", label: qsTr("Gross Profit") }, { id: "hourly", label: qsTr("By Hour") },
        { id: "servers", label: qsTr("Servers") }, { id: "employee_items", label: qsTr("By Employee") },
        { id: "tips", label: qsTr("Tips") },
        { id: "labor", label: qsTr("Labor") },
        { id: "timeclock", label: qsTr("Time Clock") },
        { id: "drawer", label: qsTr("Drawer") }, { id: "expenses", label: qsTr("Expenses") }, { id: "purchases", label: qsTr("Purchases") }, { id: "stock", label: qsTr("Stock") }, { id: "audit", label: qsTr("Audit") },
        { id: "exceptions", label: qsTr("Exceptions") }, { id: "losswatch", label: qsTr("Loss Watch") }, { id: "changes", label: qsTr("Changes") }, { id: "deposit", label: qsTr("Deposit") }, { id: "customers", label: qsTr("Customers") },
        { id: "royalty", label: qsTr("Royalty") }, { id: "accounting", label: qsTr("Accounting") },
        { id: "accounts", label: qsTr("Gift Cards") },
        { id: "kitchen", label: qsTr("Kitchen") },
        { id: "foodcost", label: qsTr("Food Cost") },
        { id: "barvariance", label: qsTr("Bar Variance") }, { id: "kegs", label: qsTr("Kegs") }, { id: "transfers", label: qsTr("Transfers") },
        { id: "retailpurchases", label: qsTr("Retail Purchases") }, { id: "retailcostdiffs", label: qsTr("Retail Cost Diffs") },
        { id: "engineering", label: qsTr("Menu Mix") },
        { id: "coach", label: qsTr("Profit Coach") },
        { id: "forecast", label: qsTr("Forecast") },
        { id: "turns", label: qsTr("Turns") },
        { id: "checklists", label: qsTr("Checklists") },
        { id: "drivers", label: qsTr("Drivers") },
        { id: "scandata", label: qsTr("Scan Data") },
        { id: "buydowns", label: qsTr("Buydowns") },
        { id: "service", label: qsTr("Responsible Service") },
    ]
    property string reportId: zone && zone.props && zone.props.report ? zone.props.report : "sales"
    // Sent from elsewhere (the Dashboard's tips: See Who Gave Them): that report.
    Component.onCompleted: {
        const sent = zone && zone.controller ? zone.controller.take("reportOpen") : undefined
        if (sent && reportIds.some(r => r.id === sent)) reportId = sent
    }
    // Sales by Employee and Item: only items whose name, UPC or category has this text.
    property string itemFilter: ""
    readonly property bool isEmployeeItems: reportId === "employee_items"
    // Buydowns: every one that gave something, or one by name ("buydowns|sonoma"); the same filter field.
    readonly property bool isBuydowns: reportId === "buydowns"
    // Time Clock (the ILSA printout's layout): everyone, or one employee (their id).
    readonly property bool isTimeClock: reportId === "timeclock"
    property string timeClockEmployee: ""
    // What is asked of the server: "employee_items|cohiba" / "timeclock|78" carries the filter.
    readonly property string requestId: (isEmployeeItems || isBuydowns) && itemFilter.trim() !== ""
                                        ? reportId + "|" + itemFilter.trim()
                                        : isTimeClock && timeClockEmployee !== "" ? "timeclock|" + timeClockEmployee : reportId
    readonly property bool isGiftCardReport: reportId === "accounts" || reportId.indexOf("gc_") === 0
    readonly property var gcModes: [
        { id: "accounts", label: qsTr("Summary") },
        { id: "gc_activated", label: qsTr("Activated Cards") },
        { id: "gc_balances", label: qsTr("Active Balances (>$0)") },
        { id: "gc_inactive", label: qsTr("Inactive Cards") },
        { id: "gc_tx", label: qsTr("Transactions (Staff / Buyer / Recipient)") }
    ]
    readonly property var colWeights: [0.105, 0.045, 0.14, 0.15, 0.15, 0.11, 0.16, 0.07]
    property int dayIndex: 0
    readonly property var days: pos ? pos.days : []
    readonly property var day: days[Math.min(dayIndex, days.length - 1)] ?? { id: 0, label: "" }
    // "day" (one business day, above), or several: week, lastWeek, month,
    // lastMonth, year, custom - read from the saved checks, maybe beside
    // the same days a year before.
    property string period: "day"
    property bool compare: false
    property string fromDate: ""
    property string toDate: ""
    readonly property var periods: [
        { id: "day", label: qsTr("Day") }, { id: "week", label: qsTr("This Week") },
        { id: "lastWeek", label: qsTr("Last Week") }, { id: "month", label: qsTr("This Month") },
        { id: "lastMonth", label: qsTr("Last Month") }, { id: "year", label: qsTr("This Year") },
        { id: "custom", label: qsTr("Dates…") },
    ]
    readonly property var range: pos ? pos.rangeReport : ({})
    // Dates…: From and To start on the days shown just before (Last Month's, say), else this month
    // so far; never blank boxes under an older report's heading (owner's photo 2026-11-09).
    function startCustom() {
        if (fromDate !== "" && toDate !== "")
            return
        const now = new Date()
        const iso = d => Qt.formatDate(d, "yyyy-MM-dd")
        fromDate = range.from ?? iso(new Date(now.getFullYear(), now.getMonth(), 1))
        toDate = range.to ?? iso(now)
    }
    // The report on the screen is for the dates in From and To (it was asked for them), or it
    // isn't shown: heading and boxes never disagree.
    readonly property bool customInStep: {
        const a = fromDate < toDate ? fromDate : toDate, b = fromDate < toDate ? toDate : fromDate
        return range.period === "custom" && range.from === a && range.to === b
    }
    // The forecast: a coming day (0 today ... 6), from past weeks.
    readonly property bool forecasting: reportId === "forecast"
    // Tobacco scan data (Altria): a Sunday-Saturday week, last week first; its file is checked, then saved.
    readonly property bool scanData: reportId === "scandata"
    property string scanWeek: ""   // its Saturday, yyyy-MM-dd; empty: last week
    function scanWeekStep(days) {
        const base = w.range.id === "scandata" && w.range.weekEnding ? w.range.weekEnding : ""
        if (base === "") return
        const p = base.split("-")
        const d = new Date(Number(p[0]), Number(p[1]) - 1, Number(p[2]) + days)
        w.scanWeek = Qt.formatDate(d, "yyyy-MM-dd")
        w.refresh()
    }
    property int forecastDay: 1
    // By Employee with the ILSA history too: ILSA cashiers tied to these employees (Reports > ILSA
    // History > Cashiers), over the same days (pos_legacy.cpp).
    property bool withIlsa: false
    readonly property bool ilsaEmployees: isEmployeeItems && withIlsa
    function refresh() {
        if (ilsaEmployees && pos) {
            pos.requestLegacyReport("employees", period === "day" ? "day:" + day.id : period === "custom" ? fromDate : period,
                                    toDate, "vt|" + itemFilter.trim())
            return
        }
        if (forecasting && pos) {
            pos.requestForecast(forecastDay)
            return
        }
        if (scanData && pos) {
            pos.requestScanData(scanWeek)
            return
        }
        if (period === "day" || !pos)
            return
        if (period === "custom" && (fromDate === "" || toDate === ""))
            return
        pos.requestRangeReport(requestId, period, fromDate, toDate, compare)
    }
    // Time Clock starts on last week (the pay week, Sunday to Sunday by default), as payroll is done.
    // Asked a moment later, once requestId and the rest worked out from reportId have changed too: asked
    // right here they can still be the last report's (over dates, every button showed the one touched
    // before it; owner's video 2026-12-22).
    onReportIdChanged: {
        if (reportId === "timeclock" && period === "day")
            Qt.callLater(() => { w.period = "lastWeek" })   // refreshes
        else
            Qt.callLater(refresh)
    }
    onTimeClockEmployeeChanged: if (isTimeClock) Qt.callLater(refresh)
    onPeriodChanged: refresh()
    onCompareChanged: refresh()
    onWithIlsaChanged: Qt.callLater(refresh)
    onDayIndexChanged: if (ilsaEmployees) Qt.callLater(refresh)
    onForecastDayChanged: refresh()
    readonly property var report: {
        if (!pos) return ({ rows: [] })
        // The profit coach: the last 4 weeks, whatever day or dates are picked (again when it's worked out).
        if (reportId === "coach") {
            const c = pos.coach
            if (!c || pos.queryRevision < 0) return ({ rows: [] })
            return pos.report("coach", 0)
        }
        if (ilsaEmployees)
            return range.id === "ilsa-employees" && range.report ? range.report
                 : ({ title: range.loading ? qsTr("Reading the checks…") : "", rows: [] })
        if (forecasting)
            return range.id === "forecast" && range.report ? range.report
                 : ({ title: range.loading ? qsTr("Reading the checks…") : "", rows: [] })
        if (scanData)
            return range.id === "scandata" && range.report ? range.report
                 : ({ title: range.loading ? qsTr("Reading the checks…") : "", rows: [] })
        if (period === "custom" && !customInStep)
            return ({ title: "", rows: [] })
        if (period !== "day")
            return range.report ?? ({ title: range.loading ? qsTr("Reading the checks…") : "", rows: [] })
        // Live: again when checks close, the drawer changes, or (remote
        // terminals) the server's answer arrives. Compared, not just read:
        // an unused read is compiled away.
        if (!pos.day || !pos.drawer || pos.queryRevision < 0) return ({ rows: [] })
        return pos.report(requestId, day.id)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: w.unit * 0.6
        spacing: w.unit * 0.5

        // Two rows or more (on a phone, four columns), so each name has room to be read.
        GridLayout {
            readonly property int keyRows: Math.ceil(w.reportIds.length / w.reportColumns)
            Layout.fillWidth: true
            Layout.preferredHeight: keyRows * w.keyH + (keyRows - 1) * w.unit * 0.3
            Layout.minimumHeight: Layout.preferredHeight
            Layout.fillHeight: false   // nested layouts fill by default
            columns: w.reportColumns
            rowSpacing: w.unit * 0.3
            columnSpacing: w.unit * 0.3
            Repeater {
                model: w.reportIds
                delegate: WidgetKey {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    text: modelData.label
                    fontScale: 0.36
                    baseColor: (w.reportId === modelData.id || (modelData.id === "accounts" && w.isGiftCardReport)) ? "#2f6fd6" : "#343c49"
                    onClicked: w.reportId = modelData.id
                }
            }
        }

        // Gift Cards 5-button submenu row
        GridLayout {
            visible: w.isGiftCardReport
            Layout.fillWidth: true
            Layout.preferredHeight: w.keyH
            Layout.minimumHeight: w.keyH
            Layout.maximumHeight: w.keyH
            Layout.fillHeight: false
            columns: 5
            rowSpacing: w.unit * 0.3
            columnSpacing: w.unit * 0.3
            Repeater {
                model: w.gcModes
                delegate: WidgetKey {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    text: modelData.label
                    fontScale: 0.33
                    baseColor: w.reportId === modelData.id ? "#1f8a4c" : "#2b3340"
                    onClicked: w.reportId = modelData.id
                }
            }
        }

        // The forecast's day: today and the six after.
        GridLayout {
            visible: w.forecasting
            Layout.fillWidth: true
            readonly property int keyRows: w.narrow ? 2 : 1
            Layout.preferredHeight: keyRows * w.keyH + (keyRows - 1) * w.unit * 0.3
            Layout.minimumHeight: Layout.preferredHeight
            Layout.fillHeight: false
            columns: w.narrow ? 4 : 7
            rowSpacing: w.unit * 0.3
            columnSpacing: w.unit * 0.3
            Repeater {
                model: 7
                delegate: WidgetKey {
                    required property int index
                    objectName: "forecastDay-" + index
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    text: index === 0 ? qsTr("Today") : index === 1 ? qsTr("Tomorrow")
                        : new Date(Date.now() + index * 86400000).toLocaleDateString(Qt.locale(), "ddd d")
                    fontScale: 0.34
                    baseColor: w.forecastDay === index ? "#2f6fd6" : "#343c49"
                    onClicked: w.forecastDay = index
                }
            }
        }

        // Scan Data: the week, and the file (saved only when its checks pass, or Save Anyway).
        RowLayout {
            visible: w.scanData
            Layout.fillWidth: true
            Layout.preferredHeight: w.keyH
            Layout.fillHeight: false
            spacing: w.unit * 0.3
            readonly property bool here: w.range.id === "scandata" && !w.range.loading
            WidgetKey {
                objectName: "scanWeekBack"
                Layout.preferredWidth: w.unit * 3
                Layout.fillHeight: true
                text: "◀"
                onClicked: w.scanWeekStep(-7)
            }
            Text {
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: (w.range.id === "scandata" ? (w.range.label ?? "") : "")
                      + (parent.here ? "  ·  " + qsTr("%1 records, %2 errors, %3 warnings").arg(w.range.records ?? 0)
                                                    .arg(w.range.errors ?? 0).arg(w.range.warnings ?? 0) : "")
                color: w.ink
                font.family: w.face
                font.pixelSize: w.unit * 0.9
                elide: Text.ElideRight
            }
            WidgetKey {
                objectName: "scanWeekNext"
                Layout.preferredWidth: w.unit * 3
                Layout.fillHeight: true
                text: "▶"
                onClicked: w.scanWeekStep(7)
            }
            WidgetKey {
                objectName: "scanFill"
                Layout.preferredWidth: w.unit * 7
                Layout.fillHeight: true
                text: qsTr("Fill in Makers")
                fontScale: 0.32
                onClicked: { w.pos.fillScanMakers(false); Qt.callLater(w.refresh) }
            }
            WidgetKey {
                objectName: "scanSave"
                Layout.preferredWidth: w.unit * 6
                Layout.fillHeight: true
                text: qsTr("Save File")
                fontScale: 0.34
                baseColor: parent.here && w.range.settingsReady && (w.range.errors ?? 1) === 0 ? "#1f8a4c" : "#343c49"
                onClicked: w.pos.saveScanData(false)
            }
            WidgetKey {
                // Only past errors in the sales, never past unset store settings (the server refuses those).
                objectName: "scanSaveAnyway"
                visible: parent.here && w.range.settingsReady === true && (w.range.errors ?? 0) > 0
                Layout.preferredWidth: w.unit * 7
                Layout.fillHeight: true
                text: qsTr("Save Anyway")
                fontScale: 0.32
                baseColor: "#8a2f2f"
                onClicked: w.pos.saveScanData(true)
            }
        }

        // Which days.
        GridLayout {
            visible: !w.forecasting && !w.scanData
            Layout.fillWidth: true
            readonly property int keyRows: w.narrow ? Math.ceil((w.periods.length + 1) / 4) : 1
            Layout.preferredHeight: keyRows * w.keyH + (keyRows - 1) * w.unit * 0.3
            Layout.minimumHeight: Layout.preferredHeight
            Layout.fillHeight: false
            columns: w.narrow ? 4 : 99
            rowSpacing: w.unit * 0.3
            columnSpacing: w.unit * 0.3
            Repeater {
                model: w.periods
                delegate: WidgetKey {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    text: modelData.label
                    fontScale: 0.34
                    baseColor: w.period === modelData.id ? "#2f6fd6" : "#343c49"
                    onClicked: {
                        if (modelData.id === "custom")
                            w.startCustom()
                        w.period = modelData.id
                    }
                }
            }
            WidgetKey {
                visible: w.period !== "day"
                Layout.preferredWidth: w.unit * 7
                Layout.fillHeight: true
                text: qsTr("vs Last Year")
                fontScale: 0.34
                baseColor: w.compare ? "#1f8a4c" : "#343c49"
                onClicked: w.compare = !w.compare
            }
        }

        // Sales by Employee and Item: an item, a category or any text (Enter or Show).
        RowLayout {
            visible: w.isEmployeeItems || w.isBuydowns
            Layout.fillWidth: true
            Layout.fillHeight: false
            spacing: w.unit * 0.4
            Text { text: w.isBuydowns ? qsTr("One buydown (its name or ID)") : qsTr("Item, category or text"); color: w.ink; font.family: w.face; font.pixelSize: w.unit * 0.8 }
            TextField {
                id: itemFilterField
                objectName: "employeeItemsFilter"
                Layout.fillWidth: true
                placeholderText: w.isBuydowns ? qsTr("all buydowns") : qsTr("all items")
                onAccepted: { w.itemFilter = text; w.refresh() }
            }
            WidgetKey {
                Layout.preferredWidth: w.unit * 5
                Layout.preferredHeight: Math.max(w.unit * 2, w.zone ? w.zone.touch(46) : 0)
                text: qsTr("Show")
                fontScale: 0.34
                onClicked: { w.itemFilter = itemFilterField.text; w.refresh() }
            }
            WidgetKey {
                Layout.preferredWidth: w.unit * 5
                Layout.preferredHeight: Math.max(w.unit * 2, w.zone ? w.zone.touch(46) : 0)
                text: qsTr("Clear")
                fontScale: 0.34
                onClicked: { itemFilterField.text = ""; w.itemFilter = ""; w.refresh() }
            }
            WidgetKey {
                objectName: "employeeItemsIlsa"
                visible: w.isEmployeeItems
                Layout.preferredWidth: w.unit * 8
                Layout.preferredHeight: Math.max(w.unit * 2, w.zone ? w.zone.touch(46) : 0)
                text: qsTr("+ ILSA history")
                fontScale: 0.32
                baseColor: w.withIlsa ? "#1f8a4c" : "#343c49"
                onClicked: w.withIlsa = !w.withIlsa
            }
        }

        // Time Clock: everyone, or one person.
        RowLayout {
            visible: w.isTimeClock
            Layout.fillWidth: true
            Layout.preferredHeight: w.keyH
            Layout.fillHeight: false
            spacing: w.unit * 0.4
            Text { text: qsTr("Employee"); color: w.ink; font.family: w.face; font.pixelSize: w.unit * 0.9 }
            ComboBox {
                id: timeClockWho
                objectName: "timeClockEmployee"
                Layout.fillWidth: true
                Layout.maximumWidth: w.unit * 18
                Layout.fillHeight: true
                font.pixelSize: w.unit * 0.8
                readonly property var opts: [{ value: "", text: qsTr("All employees") }]
                    .concat((w.pos ? w.pos.staff : []).map(e => ({ value: e.id, text: e.name })))
                model: opts
                textRole: "text"
                valueRole: "value"
                currentIndex: Math.max(0, opts.findIndex(o => o.value === w.timeClockEmployee))
                onActivated: index => w.timeClockEmployee = opts[index].value
            }
            Item { Layout.fillWidth: true }
        }

        // Dates… : from and to, chosen on the calendar (DateField); shown as soon as both are.
        RowLayout {
            visible: w.period === "custom"
            Layout.fillWidth: true
            Layout.preferredHeight: w.keyH
            Layout.fillHeight: false
            spacing: w.unit * 0.4
            Text { text: qsTr("From"); color: w.ink; font.family: w.face; font.pixelSize: w.unit * 0.9 }
            DateField {
                objectName: "reportFrom"
                Layout.fillWidth: true
                Layout.maximumWidth: w.unit * 14
                Layout.fillHeight: true
                value: w.fromDate
                title: qsTr("Report from")
                onPicked: v => { w.fromDate = v; w.refresh() }
            }
            Text { text: qsTr("to"); color: w.ink; font.family: w.face; font.pixelSize: w.unit * 0.9 }
            DateField {
                objectName: "reportTo"
                Layout.fillWidth: true
                Layout.maximumWidth: w.unit * 14
                Layout.fillHeight: true
                value: w.toDate
                title: qsTr("Report to")
                onPicked: v => { w.toDate = v; w.refresh() }
            }
            WidgetKey {
                objectName: "reportShow"
                Layout.preferredWidth: w.unit * 5
                Layout.fillHeight: true
                text: qsTr("Show")
                fontScale: 0.34
                onClicked: w.refresh()
            }
            Item { Layout.fillWidth: true }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.max(w.unit * 2.4, w.zone ? w.zone.touch(46) : 0)
            Layout.fillHeight: false
            spacing: w.unit * 0.3
            Text {
                visible: (w.period !== "day" || w.forecasting) && !w.scanData
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: w.period === "custom" && !w.forecasting && !w.ilsaEmployees && !w.customInStep
                      ? qsTr("Choose the days, then Show")
                      : (w.range.label ?? "") + (w.range.loading ? "  ·  " + qsTr("reading…")
                                               : w.range.checks !== undefined ? "  ·  " + qsTr("%1 checks").arg(w.range.checks) : "")
                color: w.ink
                font.family: w.face
                font.pixelSize: w.unit
                elide: Text.ElideRight
            }
            WidgetKey {
                visible: w.period === "day" && !w.forecasting && !w.scanData
                Layout.preferredWidth: w.unit * 3
                Layout.fillHeight: true
                text: "◀"
                baseColor: w.dayIndex < w.days.length - 1 ? "#343c49" : "#23282f"
                onClicked: if (w.dayIndex < w.days.length - 1) w.dayIndex++
            }
            Text {
                visible: w.period === "day" && !w.forecasting && !w.scanData
                Layout.fillWidth: true
                horizontalAlignment: Text.AlignHCenter
                text: w.day.label
                color: w.ink
                font.family: w.face
                font.pixelSize: w.unit
                elide: Text.ElideRight
            }
            WidgetKey {
                visible: w.period === "day" && !w.forecasting && !w.scanData
                Layout.preferredWidth: w.unit * 3
                Layout.fillHeight: true
                text: "▶"
                baseColor: w.dayIndex > 0 ? "#343c49" : "#23282f"
                onClicked: if (w.dayIndex > 0) w.dayIndex--
            }
            WidgetKey {
                // Time Clock over days too: the one shown, two lines a punch on receipt paper (-1).
                visible: (w.period === "day" || w.forecasting || w.isTimeClock) && !w.scanData
                Layout.preferredWidth: w.unit * 5
                Layout.fillHeight: true
                text: qsTr("Print")
                fontScale: 0.36
                onClicked: w.zone.controller.printReport(w.requestId, w.isTimeClock && w.period !== "day" ? -1 : w.day.id, w.report.title ?? "")
            }
            WidgetKey {
                Layout.preferredWidth: w.unit * 4
                Layout.fillHeight: true
                text: "CSV"
                fontScale: 0.36
                onClicked: w.zone.controller.exportReport(w.report, "csv")
            }
            WidgetKey {
                Layout.preferredWidth: w.unit * 4
                Layout.fillHeight: true
                text: "PDF"
                fontScale: 0.36
                onClicked: w.zone.controller.exportReport(w.report, "pdf")
            }
            WidgetKey {
                // Today's sales and drawers on paper, nothing reset.
                visible: w.period === "day" && w.dayIndex === 0 && !w.scanData
                Layout.preferredWidth: w.unit * 6
                Layout.fillHeight: true
                text: qsTr("X Report")
                fontScale: 0.36
                onClicked: w.pos.xReport()
            }
        }

        Text {
            text: w.report.title ?? ""
            color: w.ink
            font.family: w.face
            font.pixelSize: w.unit * 1.4
            font.bold: true
        }

        // Column headings (reports with more than one value column)
        RowLayout {
            id: hdrRow
            visible: (w.report.columns ?? []).length > 2
            Layout.fillWidth: true
            Layout.rightMargin: 28
            Layout.fillHeight: false
            spacing: 6
            Repeater {
                model: w.report.columns ?? []
                delegate: Text {
                    required property string modelData
                    required property int index
                    readonly property int colCount: (w.report.columns ?? []).length
                    readonly property bool wide: colCount >= 6
                    readonly property string colName: (w.report.columns ?? [])[index] ?? ""
                    readonly property bool isCardCol: wide && colName === "Card #"
                    readonly property bool isPinCol: wide && colName === "PIN"
                    readonly property bool isName14Col: wide && (colName === "First Name" || colName === "Last Name")
                    readonly property bool isAmtCol: wide && index === colCount - 1
                    // Time Clock: Begin and End (dates and times) share the room, left; the hours narrow.
                    readonly property bool tc: w.report.id === "timeclock" && colCount >= 4
                    Layout.fillWidth: tc ? index < 2 : wide ? (!isCardCol && !isPinCol && !isName14Col && !isAmtCol) : (index === 0)
                    Layout.minimumWidth: isCardCol ? w.unit * 7.2 : (isPinCol ? w.unit * 2.8 : (isName14Col ? w.unit * 5.8 : 0))
                    Layout.preferredWidth: tc ? (index < 2 ? -1 : w.unit * 6.5) : isCardCol ? w.unit * 7.4 : (isPinCol ? w.unit * 3.0 : (isName14Col ? w.unit * 6.2 : (isAmtCol ? w.unit * 4.6 : (wide ? w.width * 0.14 : (index === 0 ? -1 : w.unit * 7)))))
                    Layout.maximumWidth: isCardCol ? w.unit * 7.4 : (isPinCol ? w.unit * 3.0 : (isName14Col ? w.unit * 6.2 : (isAmtCol ? w.unit * 4.6 : 9999)))
                    horizontalAlignment: (tc && index < 2) || (wide && index < colCount - 1) || index === 0 ? Text.AlignLeft : Text.AlignRight
                    text: modelData
                    color: "#90cdf4"
                    font.family: w.face
                    font.bold: true
                    font.pixelSize: wide ? w.unit * 0.78 : w.unit * 0.8
                    elide: Text.ElideRight
                }
            }
        }

        ListView {
            id: rows
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            ScrollBar.vertical: TouchScrollBar { id: rowsBar }
            model: w.report.rows ?? []
            delegate: Item {
                id: row
                required property var modelData
                readonly property bool section: modelData.kind === "section"
                readonly property bool total: modelData.kind === "total"
                width: ListView.view.width - Math.max(28, rowsBar.room + 14)
                height: (section ? w.unit * 2.4 : w.unit * 1.65)

                Rectangle {
                    visible: row.total
                    anchors.top: parent.top
                    width: parent.width
                    height: 1
                    color: "#3a4250"
                }
                RowLayout {
                    id: cellRow
                    anchors.fill: parent
                    anchors.topMargin: row.section ? w.unit * 0.8 : 0
                    spacing: 6
                    Repeater {
                        model: row.modelData.cells
                        delegate: Text {
                            required property string modelData
                            required property int index
                            readonly property int colCount: (row.modelData.cells ?? []).length
                            readonly property bool wide: colCount >= 6
                    readonly property string colName: (w.report.columns ?? [])[index] ?? ""
                    readonly property bool isCardCol: wide && colName === "Card #"
                    readonly property bool isPinCol: wide && colName === "PIN"
                    readonly property bool isName14Col: wide && (colName === "First Name" || colName === "Last Name")
                    readonly property bool isAmtCol: wide && index === colCount - 1
                    // Time Clock: Begin and End (dates and times) share the room, left; the hours narrow.
                    readonly property bool tc: w.report.id === "timeclock" && colCount >= 4
                    Layout.fillWidth: tc ? index < 2 : wide ? (!isCardCol && !isPinCol && !isName14Col && !isAmtCol) : (index === 0)
                    Layout.minimumWidth: isCardCol ? w.unit * 7.2 : (isPinCol ? w.unit * 2.8 : (isName14Col ? w.unit * 5.8 : 0))
                    Layout.preferredWidth: tc ? (index < 2 ? -1 : w.unit * 6.5) : isCardCol ? w.unit * 7.4 : (isPinCol ? w.unit * 3.0 : (isName14Col ? w.unit * 6.2 : (isAmtCol ? w.unit * 4.6 : (wide ? w.width * 0.14 : (index === 0 ? -1 : w.unit * 7)))))
                    Layout.maximumWidth: isCardCol ? w.unit * 7.4 : (isPinCol ? w.unit * 3.0 : (isName14Col ? w.unit * 6.2 : (isAmtCol ? w.unit * 4.6 : 9999)))
                            horizontalAlignment: (tc && index < 2) || (wide && index < colCount - 1) || index === 0 ? Text.AlignLeft : Text.AlignRight
                            text: modelData
                            color: row.modelData.kind === "note" ? "#8a94a6" : w.ink
                            font.family: w.face
                            font.pixelSize: row.section ? w.unit * 1.05 : (wide ? w.unit * 0.78 : w.unit)
                            font.bold: row.section || row.total
                            font.italic: row.modelData.kind === "note"
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }
}
