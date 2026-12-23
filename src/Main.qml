import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1000
    height: 820
    minimumWidth: 760
    minimumHeight: 600
    visible: true
    title: qsTr("Torman — Tor VPN")
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool typing: bridgeInput.activeFocus
    readonly property int cardRadius: Math.max(14, theme.radius)
    readonly property int controlRadius: Math.max(8, theme.radius)
    readonly property string stateText: backend.state === "connecting" ? qsTr("Connecting")
                                       : backend.state === "on" ? qsTr("ON")
                                       : backend.state === "error" ? qsTr("ERROR")
                                       : qsTr("OFF")

    function colorOf(key, fallback) {
        var value = theme.colors[key]
        return (value !== undefined && value !== null) ? value : fallback
    }
    readonly property color secondary: colorOf("light_foreground", colorOf("muted", theme.foreground))
    function stateColor(s) {
        if (s === "on")
            return colorOf("green", theme.accent)
        if (s === "error")
            return colorOf("red", theme.accent)
        if (s === "connecting")
            return theme.accent
        return colorOf("muted", theme.foreground)
    }
    function noticeText(code, detail, _language) {
        if (!code)
            return ""
        var text
        switch (code) {
        case "empty_bridges":
            text = qsTr("Paste at least one bridge line.")
            break
        case "invalid_bridge":
            text = qsTr("Invalid bridge line: %1").arg(detail)
            break
        case "no_new_bridges":
            text = qsTr("Those bridges are already saved; bridge use is enabled.")
            break
        case "bridges_added":
            text = qsTr("Added bridges: %1").arg(detail)
            break
        case "bridge_removed":
            text = qsTr("Bridge removed.")
            break
        case "bridges_cleared":
            text = qsTr("All saved bridges removed. Apply the changes to update Tor.")
            break
        case "bridges_applied":
            text = qsTr("Bridges applied to Tor.")
            break
        case "bridges_saved":
            text = qsTr("Bridge settings saved for the next connection.")
            break
        case "no_bridges":
            text = qsTr("Bridges are enabled, but no bridges are configured.")
            break
        case "unsupported_transport":
            text = qsTr("The helper for transport %1 is not installed.").arg(detail)
            break
        case "moat_requesting":
            text = qsTr("Requesting bridges from Moat…")
            break
        case "moat_failed":
            text = qsTr("Could not get bridges: %1").arg(detail)
            break
        case "moat_empty":
            text = qsTr("Moat returned no new usable bridges.")
            break
        case "newnym_requested":
            text = qsTr("New circuit requested.")
            break
        case "newnym_failed":
            text = qsTr("Could not request a new circuit: %1").arg(detail)
            break
        case "daemon_offline":
            text = qsTr("The Torman daemon is not running.")
            break
        case "daemon_timeout":
            text = qsTr("The Torman daemon did not answer.")
            break
        case "save_failed":
            text = qsTr("Could not save settings: %1").arg(detail)
            break
        case "logs_copied":
            text = qsTr("Log copied to clipboard.")
            break
        case "apply_failed":
            text = qsTr("Could not apply bridges: %1").arg(detail)
            break
        case "bootstrap_failed":
            text = qsTr("Tor could not bootstrap: %1").arg(detail)
            break
        case "control_failed":
            text = qsTr("Tor control connection failed: %1").arg(detail)
            break
        case "start_failed":
            text = qsTr("Could not start Tor VPN: %1").arg(detail)
            break
        case "stop_failed":
            text = qsTr("Could not stop Tor VPN: %1").arg(detail)
            break
        case "firewall_failed":
            text = qsTr("Could not configure the kill switch: %1").arg(detail)
            break
        case "tor_stopped":
            text = qsTr("Tor stopped unexpectedly.")
            break
        case "daemon_error":
            text = qsTr("Daemon error: %1").arg(detail)
            break
        case "not_connected":
            text = qsTr("Tor is not connected.")
            break
        case "unknown_command":
            text = qsTr("Unknown command: %1").arg(detail)
            break
        default:
            text = detail ? qsTr("%1: %2").arg(code).arg(detail) : code
        }
        return text
    }

    component PrimaryButton: Button {
        id: primary
        contentItem: Label {
            text: primary.text
            font: primary.font
            color: theme.accentForeground
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            implicitWidth: 88
            implicitHeight: 40
            radius: win.controlRadius
            color: theme.accent
            opacity: primary.enabled ? 1 : 0.5
        }
    }

    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Ctrl+W"; onActivated: win.close() }
    Shortcut { sequence: "Ctrl+T"; onActivated: backend.toggle() }
    Shortcut { sequence: "Ctrl+N"; enabled: backend.state === "on"; onActivated: backend.newIdentity() }
    Shortcut { sequence: "Ctrl+1"; onActivated: tabs.currentIndex = 0 }
    Shortcut { sequence: "Ctrl+2"; onActivated: tabs.currentIndex = 1 }
    Shortcut { sequence: "Ctrl+3"; onActivated: tabs.currentIndex = 2 }
    Shortcut { sequence: "Ctrl+Return"; onActivated: backend.applyBridges() }
    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: help.opened ? help.close() : help.open() }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 18
            spacing: 12

            // Status header: one glance tells whether traffic is protected.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: headerColumn.implicitHeight + 32
                color: colorOf("lighter_background", Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06))
                radius: win.cardRadius
                border.color: colorOf("selection", theme.background)
                border.width: 1

                ColumnLayout {
                    id: headerColumn
                    anchors.fill: parent
                    anchors.margins: 16
                    spacing: 10

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        Rectangle {
                            Layout.preferredWidth: 14
                            Layout.preferredHeight: 14
                            radius: 7
                            color: win.stateColor(backend.state)
                        }

                        Label {
                            objectName: "headerState"
                            text: win.stateText
                            color: win.stateColor(backend.state)
                            font.pixelSize: 26
                            font.bold: true
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0
                            Label {
                                objectName: "headerPhase"
                                Layout.fillWidth: true
                                text: backend.phase
                                textFormat: Text.PlainText
                                color: win.secondary
                                elide: Text.ElideRight
                            }
                            Label {
                                Layout.fillWidth: true
                                text: backend.useBridges
                                      ? qsTr("Using %1 bridges").arg(backend.bridges.length)
                                      : qsTr("Bridges off (%1 saved)").arg(backend.bridges.length)
                                color: win.secondary
                                elide: Text.ElideRight
                            }
                        }

                        Label {
                            objectName: "progressPercent"
                            text: Math.round(backend.progress) + "%"
                            color: win.stateColor(backend.state)
                            font.pixelSize: 18
                            font.bold: true
                        }

                        Button {
                            objectName: "newCircuitButton"
                            Material.roundedScale: Material.MediumScale
                            text: qsTr("New circuit")
                            enabled: backend.state === "on"
                            onClicked: backend.newIdentity()
                        }

                        PrimaryButton {
                            objectName: "toggleButton"
                            text: backend.state === "off" ? qsTr("Turn on VPN") : qsTr("Turn off VPN")
                            highlighted: backend.state === "off"
                            onClicked: backend.toggle()
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 10
                        radius: 5
                        color: win.colorOf("selection", theme.background)

                        Rectangle {
                            objectName: "progressBar"
                            width: parent.width * Math.max(0, Math.min(100, backend.progress)) / 100
                            height: parent.height
                            radius: 5
                            color: win.stateColor(backend.state)
                            visible: backend.progress > 0
                        }
                    }

                    Label {
                        objectName: "errorLabel"
                        Layout.fillWidth: true
                        visible: backend.state === "error"
                        text: backend.state === "error"
                              ? win.noticeText(backend.errorCode, backend.errorDetail, translator.language)
                              : ""
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: win.colorOf("red", theme.foreground)
                    }

                    Label {
                        objectName: "directTrafficWarning"
                        Layout.fillWidth: true
                        text: qsTr("Direct UDP and IPv6 can expose your normal IP address.")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: win.colorOf("yellow", theme.foreground)
                    }

                    Label {
                        Layout.fillWidth: true
                        visible: !backend.daemonConnected
                        text: qsTr("The Torman daemon is not connected. Start the torman user service.")
                        textFormat: Text.PlainText
                        wrapMode: Text.Wrap
                        color: win.colorOf("yellow", theme.foreground)
                    }
                }
            }

            TabBar {
                id: tabs
                objectName: "tabs"
                Layout.fillWidth: true
                currentIndex: 0

                TabButton {
                    objectName: "bridgesTab"
                    text: qsTr("Bridges")
                }
                TabButton {
                    objectName: "logTab"
                    text: qsTr("Log")
                }
                TabButton {
                    objectName: "settingsTab"
                    text: qsTr("Settings")
                }
            }

            StackLayout {
                id: pages
                objectName: "pages"
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: tabs.currentIndex

                // ── Bridges ──────────────────────────────────────────────
                Item {
                    ScrollView {
                        id: bridgesScroll
                        anchors.fill: parent
                        clip: true
                        contentWidth: availableWidth

                        ColumnLayout {
                            width: bridgesScroll.availableWidth
                            height: Math.max(bridgesScroll.availableHeight, implicitHeight)
                            spacing: 12

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: bridgeOptions.implicitHeight + 32
                                color: win.colorOf("lighter_background", Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06))
                                radius: win.cardRadius
                                border.color: win.colorOf("selection", theme.background)
                                border.width: 1

                                ColumnLayout {
                                    id: bridgeOptions
                                    anchors.fill: parent
                                    anchors.margins: 16
                                    spacing: 12

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 12

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 2
                                            Label {
                                                text: qsTr("Use bridges")
                                                font.bold: true
                                            }
                                            Label {
                                                Layout.fillWidth: true
                                                text: qsTr("Route Tor through bridges instead of connecting directly.")
                                                textFormat: Text.PlainText
                                                wrapMode: Text.Wrap
                                                color: win.secondary
                                            }
                                        }

                                        Switch {
                                            id: useBridgesSwitch
                                            objectName: "useBridgesSwitch"
                                            checked: backend.useBridges
                                            onToggled: backend.setUseBridges(checked)
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 10

                                        Label { text: qsTr("Transport") }

                                        ComboBox {
                                            id: transportBox
                                            Material.roundedScale: Material.MediumScale
                                            objectName: "transportCombo"
                                            Layout.preferredWidth: 190
                                            model: backend.moatTransports
                                        }

                                        Button {
                                            objectName: "fetchMoatButton"
                                            Material.roundedScale: Material.MediumScale
                                            text: backend.moatBusy ? qsTr("Requesting…") : qsTr("Get bridges")
                                            enabled: !backend.moatBusy
                                            onClicked: backend.fetchMoat(transportBox.currentText)
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Fetched through the Tor Moat bridge service.")
                                            textFormat: Text.PlainText
                                            elide: Text.ElideRight
                                            color: win.secondary
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                objectName: "addBridgesPanel"
                                Layout.fillWidth: true
                                Layout.preferredHeight: addColumn.implicitHeight + 32
                                color: win.colorOf("lighter_background", Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06))
                                radius: win.cardRadius
                                border.color: win.colorOf("selection", theme.background)
                                border.width: 1

                                ColumnLayout {
                                    id: addColumn
                                    anchors.fill: parent
                                    anchors.margins: 16
                                    spacing: 12

                                    Label {
                                        text: qsTr("Add bridges")
                                        font.bold: true
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("Paste one bridge per line. The “Bridge ” prefix is optional. Supported transports: obfs4, meek_lite, webtunnel, snowflake, vanilla.")
                                        textFormat: Text.PlainText
                                        wrapMode: Text.Wrap
                                        color: win.secondary
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 88
                                        color: win.colorOf("selection", theme.background)
                                        radius: win.controlRadius

                                        ScrollView {
                                            id: addScroll
                                            anchors.fill: parent
                                            anchors.margins: 6
                                            clip: true
                                            contentWidth: availableWidth

                                            TextArea {
                                                id: bridgeInput
                                                objectName: "bridgeInput"
                                                width: addScroll.availableWidth
                                                textFormat: TextEdit.PlainText
                                                wrapMode: TextEdit.WrapAnywhere
                                                selectByMouse: true
                                                color: theme.foreground
                                                font.family: "monospace"
                                                font.pixelSize: 12
                                                background: null
                                            }
                                        }

                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 10

                                        Button {
                                            objectName: "addBridgesButton"
                                            Material.roundedScale: Material.MediumScale
                                            text: qsTr("Add to list")
                                            onClicked: {
                                                if (backend.addBridges(bridgeInput.text))
                                                    bridgeInput.text = ""
                                            }
                                        }

                                        PrimaryButton {
                                            objectName: "applyBridgesButton"
                                            text: qsTr("Apply bridges")
                                            highlighted: true
                                            onClicked: {
                                                if (bridgeInput.text.trim().length > 0) {
                                                    if (!backend.addBridges(bridgeInput.text))
                                                        return
                                                    bridgeInput.text = ""
                                                }
                                                backend.applyBridges()
                                            }
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Applies saved bridges to Tor without restarting the service.")
                                            textFormat: Text.PlainText
                                            wrapMode: Text.Wrap
                                            color: win.secondary
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                objectName: "savedBridgesPanel"
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Layout.minimumHeight: 190
                                Layout.preferredHeight: 190
                                color: win.colorOf("lighter_background", Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06))
                                radius: win.cardRadius
                                border.color: win.colorOf("selection", theme.background)
                                border.width: 1

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: 16
                                    spacing: 12

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 12
                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Saved bridges")
                                            font.bold: true
                                        }
                                        Button {
                                            objectName: "clearBridgesButton"
                                            Material.roundedScale: Material.MediumScale
                                            text: qsTr("Remove all")
                                            enabled: backend.bridges.length > 0
                                            onClicked: clearBridgesDialog.open()
                                        }
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        color: win.colorOf("selection", theme.background)
                                        radius: win.controlRadius

                                        ListView {
                                            id: bridgeList
                                            objectName: "bridgeList"
                                            anchors.fill: parent
                                            anchors.margins: 6
                                            clip: true
                                            spacing: 4
                                            model: backend.bridges

                                            delegate: Rectangle {
                                                required property string modelData
                                                required property int index
                                                width: ListView.view.width
                                                height: 36
                                                radius: win.controlRadius
                                                color: win.colorOf("lighter_background", theme.background)

                                                Label {
                                                    anchors.left: parent.left
                                                    anchors.leftMargin: 8
                                                    anchors.right: removeBridgeButton.left
                                                    anchors.rightMargin: 8
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    text: parent.modelData
                                                    textFormat: Text.PlainText
                                                    elide: Text.ElideMiddle
                                                    color: theme.foreground
                                                    font.family: "monospace"
                                                    font.pixelSize: 12
                                                }

                                                Button {
                                                    id: removeBridgeButton
                                                    Material.roundedScale: Material.MediumScale
                                                    anchors.right: parent.right
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    flat: true
                                                    text: qsTr("Remove")
                                                    onClicked: backend.removeBridge(parent.index)
                                                }
                                            }
                                            ScrollBar.vertical: ScrollBar {}
                                        }

                                        Label {
                                            anchors.centerIn: parent
                                            width: parent.width - 32
                                            visible: backend.bridges.length === 0
                                            horizontalAlignment: Text.AlignHCenter
                                            wrapMode: Text.Wrap
                                            text: qsTr("No bridges yet. Paste bridge lines above or fetch them with Moat.")
                                            textFormat: Text.PlainText
                                            color: win.secondary
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                visible: backend.noticeCode.length > 0
                                Layout.preferredHeight: noticeRow.implicitHeight + 20
                                color: "transparent"
                                radius: win.cardRadius
                                border.width: 1
                                border.color: backend.noticeIsError
                                              ? win.colorOf("red", theme.foreground)
                                              : win.colorOf("green", theme.accent)

                                RowLayout {
                                    id: noticeRow
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 10

                                    Label {
                                        objectName: "noticeLabel"
                                        Layout.fillWidth: true
                                        text: win.noticeText(backend.noticeCode, backend.noticeDetail, translator.language)
                                        textFormat: Text.PlainText
                                        wrapMode: Text.Wrap
                                        color: backend.noticeIsError
                                               ? win.colorOf("red", theme.foreground)
                                               : theme.foreground
                                    }

                                    Button {
                                        flat: true
                                        text: qsTr("Dismiss")
                                        onClicked: backend.dismissNotice()
                                    }
                                }
                            }
                        }
                    }
                }

                // ── Log ─────────────────────────────────────────────────
                Item {
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 10

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 10

                            Label {
                                text: qsTr("Tor log")
                                font.pixelSize: 16
                                font.bold: true
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Live output from the Tor process (last 500 lines).")
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: win.secondary
                            }
                            Button {
                                objectName: "copyLogsButton"
                                text: qsTr("Copy")
                                onClicked: backend.copyLogs()
                            }
                            Button {
                                objectName: "clearLogsButton"
                                text: qsTr("Clear")
                                onClicked: backend.clearLogs()
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            color: win.colorOf("selection", theme.background)
                            radius: win.cardRadius
                            border.color: win.colorOf("selection", theme.background)
                            border.width: 1

                            ListView {
                                id: logList
                                objectName: "logList"
                                anchors.fill: parent
                                anchors.margins: 8
                                clip: true
                                spacing: 2
                                model: backend.logs

                                delegate: Text {
                                    required property var modelData
                                    width: logList.width - 16
                                    text: modelData.time + "  " + modelData.level + "  " + modelData.text
                                    textFormat: Text.PlainText
                                    wrapMode: Text.WrapAnywhere
                                    font.family: "monospace"
                                    font.pixelSize: 12
                                    color: modelData.level === "ERR"
                                           ? win.colorOf("red", theme.foreground)
                                           : modelData.level === "WARN"
                                             ? win.colorOf("yellow", theme.foreground)
                                             : modelData.level === "NOTICE"
                                               ? theme.foreground
                                               : win.secondary
                                }

                                onCountChanged: positionViewAtEnd()
                                ScrollBar.vertical: ScrollBar {}
                            }

                            Label {
                                anchors.centerIn: parent
                                width: parent.width - 40
                                visible: backend.logs.length === 0
                                horizontalAlignment: Text.AlignHCenter
                                wrapMode: Text.Wrap
                                text: qsTr("No log lines yet. Turn on the VPN to see Tor's output here.")
                                textFormat: Text.PlainText
                                color: win.secondary
                            }
                        }
                    }
                }

                // ── Settings ────────────────────────────────────────────
                Item {
                    ScrollView {
                        id: settingsScroll
                        anchors.fill: parent
                        clip: true
                        contentWidth: availableWidth

                        ColumnLayout {
                            width: settingsScroll.availableWidth
                            spacing: 12

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: networkColumn.implicitHeight + 32
                                color: win.colorOf("lighter_background", Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06))
                                radius: win.cardRadius
                                border.color: win.colorOf("selection", theme.background)
                                border.width: 1

                                ColumnLayout {
                                    id: networkColumn
                                    anchors.fill: parent
                                    anchors.margins: 16
                                    spacing: 8
                                    Label {
                                        text: qsTr("Network")
                                        font.bold: true
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Allow direct access to private IPv4 networks")
                                            textFormat: Text.PlainText
                                            wrapMode: Text.Wrap
                                        }
                                        Switch {
                                            objectName: "allowLocalNetworkSwitch"
                                            checked: backend.allowLocalNetwork
                                            onToggled: backend.setAllowLocalNetwork(checked)
                                        }
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("Allows direct access to 10/8, 172.16/12 and 192.168/16. Changes take effect after turning off and reconnecting.")
                                        textFormat: Text.PlainText
                                        wrapMode: Text.Wrap
                                        color: win.secondary
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Allow UDP directly")
                                            textFormat: Text.PlainText
                                            wrapMode: Text.Wrap
                                        }
                                        Switch {
                                            objectName: "allowDirectUdpSwitch"
                                            checked: backend.allowDirectUdp
                                            onToggled: backend.setAllowDirectUdp(checked)
                                        }
                                    }
                                    RowLayout {
                                        Layout.fillWidth: true
                                        Label {
                                            Layout.fillWidth: true
                                            text: qsTr("Allow IPv6 directly")
                                            textFormat: Text.PlainText
                                            wrapMode: Text.Wrap
                                        }
                                        Switch {
                                            objectName: "allowDirectIpv6Switch"
                                            checked: backend.allowDirectIpv6
                                            onToggled: backend.setAllowDirectIpv6(checked)
                                        }
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("Direct traffic bypasses Tor and reveals your normal IP. UDP DNS over IPv4 is redirected to Tor except for local network traffic. Reconnect to apply changes.")
                                        textFormat: Text.PlainText
                                        wrapMode: Text.Wrap
                                        color: win.colorOf("yellow", theme.foreground)
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: languageColumn.implicitHeight + 32
                                color: win.colorOf("lighter_background", Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06))
                                radius: win.cardRadius
                                border.color: win.colorOf("selection", theme.background)
                                border.width: 1

                                ColumnLayout {
                                    id: languageColumn
                                    anchors.fill: parent
                                    anchors.margins: 16
                                    spacing: 8

                                    Label {
                                        text: qsTr("Language")
                                        font.bold: true
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("Interface language. “System” follows Omarchy’s language setting.")
                                        textFormat: Text.PlainText
                                        wrapMode: Text.Wrap
                                        color: win.secondary
                                    }
                                    ComboBox {
                                        id: languageBox
                                        Material.roundedScale: Material.MediumScale
                                        objectName: "languageCombo"
                                        Layout.preferredWidth: 280
                                        model: [qsTr("System (Omarchy)"), qsTr("Русский"), qsTr("English")]
                                        function syncSelection() {
                                            currentIndex = backend.languageSetting === "ru" ? 1
                                                         : backend.languageSetting === "en" ? 2 : 0
                                        }
                                        Component.onCompleted: syncSelection()
                                        onModelChanged: Qt.callLater(syncSelection)
                                        Connections {
                                            target: backend
                                            function onLanguageChanged() { Qt.callLater(languageBox.syncSelection) }
                                        }
                                        onActivated: function(index) {
                                            backend.setLanguage(index === 1 ? "ru" : index === 2 ? "en" : "auto")
                                        }
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: aboutColumn.implicitHeight + 32
                                color: win.colorOf("lighter_background", Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06))
                                radius: win.cardRadius
                                border.color: win.colorOf("selection", theme.background)
                                border.width: 1

                                ColumnLayout {
                                    id: aboutColumn
                                    anchors.fill: parent
                                    anchors.margins: 16
                                    spacing: 8

                                    Label {
                                        text: qsTr("About")
                                        font.bold: true
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("Torman %1 — Tor VPN manager for Omarchy").arg(Qt.application.version)
                                        textFormat: Text.PlainText
                                        wrapMode: Text.Wrap
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("Daemon: %1").arg(backend.daemonConnected ? qsTr("connected") : qsTr("not connected"))
                                        textFormat: Text.PlainText
                                        color: win.secondary
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: qsTr("Settings: %1").arg(backend.configPath)
                                        textFormat: Text.PlainText
                                        wrapMode: Text.WrapAnywhere
                                        color: win.secondary
                                        font.pixelSize: 12
                                    }
                                    RowLayout {
                                        spacing: 10
                                        Button {
                                            text: qsTr("Reconnect")
                                            onClicked: backend.refresh()
                                        }
                                        PrimaryButton {
                                            text: qsTr("Show shortcuts")
                                            onClicked: help.open()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: clearBridgesDialog
        objectName: "clearBridgesDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        title: qsTr("Remove all bridges?")
        width: Math.min(win.width - 48, 480)
        padding: 20
        background: Rectangle {
            color: theme.background
            border.color: win.colorOf("selection", theme.foreground)
            radius: win.cardRadius
        }
        contentItem: Label {
            text: qsTr("This removes all saved bridges. Tor is not changed until you apply the settings.")
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
        }
        footer: DialogButtonBox {
            Button {
                text: qsTr("Cancel")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
            Button {
                text: qsTr("Remove all")
                DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole
            }
        }
        onAccepted: backend.clearBridges()
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: win.colorOf("selection", theme.foreground)
            radius: win.cardRadius
        }

        ColumnLayout {
            spacing: 8
            focus: true
            Keys.onPressed: function(event) {
                if (event.key === Qt.Key_F1 || event.key === Qt.Key_Question || event.text === "?") {
                    help.close()
                    event.accepted = true
                }
            }
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Keyboard shortcuts")
                font.pixelSize: 18
                font.bold: true
            }

            Repeater {
                model: [
                    { keys: "Ctrl+T", action: qsTr("Turn the VPN on or off") },
                    { keys: "Ctrl+N", action: qsTr("Request a new circuit") },
                    { keys: "Ctrl+Enter", action: qsTr("Apply saved bridges") },
                    { keys: "Ctrl+1 / 2 / 3", action: qsTr("Switch between Bridges, Log and Settings") },
                    { keys: "F1 / ?", action: qsTr("Show or hide these shortcuts") },
                    { keys: "Ctrl+W", action: qsTr("Close the window") },
                    { keys: "Ctrl+Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 120
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label {
                        Layout.fillWidth: true
                        text: modelData.action
                        textFormat: Text.PlainText
                    }
                }
            }

            Button {
                Layout.alignment: Qt.AlignRight
                text: qsTr("Close")
                onClicked: help.close()
            }
        }
    }
}
