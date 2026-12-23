import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui

BarWidget {
  id: root
  moduleName: "kv.tor-manager"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  readonly property string home: Quickshell.env("HOME") || ""
  readonly property string tormanPath: home + "/.local/bin/torman"

  // off | connecting | on | error
  readonly property string vpnState: stateValue
  property string stateValue: "off"
  property int progress: 0
  property string phase: ""
  property string errorDetail: ""
  property bool popupOpen: false
  property bool pendingPoll: false

  readonly property string barText: {
    if (root.vpnState === "connecting") {
      var p = Math.max(0, Math.min(100, Math.round(root.progress)))
      var filled = Math.round(p * 8 / 100)
      var bar = ""
      for (var i = 0; i < 8; ++i)
        bar += i < filled ? "█" : "░"
      return "🧅 " + bar + " " + p + "%"
    }
    if (root.vpnState === "on") return "🧅 ON"
    if (root.vpnState === "error") return "🧅 ERROR"
    return "🧅 OFF"
  }

  readonly property string tooltipText: {
    if (root.vpnState === "on") return strings.t("tooltipOn")
    if (root.vpnState === "connecting") return strings.t("tooltipConnecting")
    if (root.vpnState === "error") return strings.t("tooltipError")
    return strings.t("tooltipOff")
  }

  readonly property string stateLabel: {
    if (root.vpnState === "on") return strings.t("on")
    if (root.vpnState === "connecting") return strings.t("connecting")
    if (root.vpnState === "error") return strings.t("error")
    return strings.t("off")
  }

  function close() { popupOpen = false }

  function poll() {
    if (!root.tormanPath || statusProc.running) {
      if (statusProc.running) root.pendingPoll = true
      return
    }
    statusProc.running = true
  }

  function applyStatusLine(line) {
    try {
      var data = JSON.parse(String(line))
      var next = String(data.state || "off")
      if (next !== "off" && next !== "connecting" && next !== "on" && next !== "error") next = "off"
      root.stateValue = next
      var p = Number(data.progress)
      root.progress = isFinite(p) ? Math.max(0, Math.min(100, Math.round(p))) : 0
      root.phase = String(data.phase || "").slice(0, 200)
      var detail = String(data.detail || "")
      root.errorDetail = (String(data.errorCode || "") + " " + detail).replace(/^\s+|\s+$/g, "").slice(0, 300)
    } catch (e) {
      // A partial or failed probe leaves the last known state in place.
    }
  }

  function toggle() {
    if (toggleProc.running) return
    toggleProc.running = true
  }

  function newCircuit() {
    if (newnymProc.running) return
    newnymProc.running = true
  }

  function openWindow() {
    if (!root.bar) return
    root.popupOpen = false
    root.bar.run(Util.shellQuote(root.tormanPath) + " open")
  }

  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: root.barText
    tooltipText: root.tooltipText
    active: root.vpnState === "on" || root.vpnState === "connecting"
    activeColor: Commons.Color.accent
    onPressed: function(mouseButton) {
      if (mouseButton === Qt.RightButton) {
        root.popupOpen = !root.popupOpen
      } else if (mouseButton === Qt.LeftButton) {
        root.popupOpen = false
        root.toggle()
      }
    }
  }

  Process {
    id: statusProc
    command: [root.tormanPath, "status", "--json"]
    stdout: SplitParser {
      onRead: function(line) { root.applyStatusLine(line) }
    }
    onExited: function(exitCode, exitStatus) {
      if (root.pendingPoll) {
        root.pendingPoll = false
        Qt.callLater(root.poll)
      }
    }
  }

  Process {
    id: toggleProc
    command: [root.tormanPath, "toggle"]
    onExited: function(exitCode, exitStatus) { root.poll() }
  }

  Process {
    id: newnymProc
    command: [root.tormanPath, "newnym"]
    onExited: function(exitCode, exitStatus) { root.poll() }
  }

  Process {
    id: quitProc
    command: [root.tormanPath, "quit"]
    onExited: function(exitCode, exitStatus) { root.poll() }
  }

  // The widget has no push channel from the daemon, so it refreshes while the
  // bar shows it: often during a connection, slowly when idle.
  Timer {
    interval: root.vpnState === "connecting" || root.popupOpen ? 1000 : 2500
    repeat: true
    running: root.visible
    triggeredOnStart: true
    onTriggered: root.poll()
  }

  Commons.Translations {
    id: strings
    directory: Qt.resolvedUrl("i18n")
  }

  PopupCard {
    id: popup
    anchorItem: root
    bar: root.bar
    owner: root
    open: root.popupOpen
    contentWidth: popup.fittedContentWidth(Style.space(320))
    contentHeight: popup.fittedContentHeight(panel.implicitHeight)

    Column {
      id: panel
      width: parent.width
      spacing: Style.space(8)

      Text {
        textFormat: Text.PlainText
        text: strings.t("title")
        color: Commons.Color.popups.text
        font.family: Style.font.family
        font.pixelSize: Style.font.subtitle
        font.bold: true
      }

      Row {
        spacing: Style.space(6)
        Text {
          textFormat: Text.PlainText
          text: root.stateLabel
          color: root.vpnState === "on"
                   ? Commons.Color.accent
                   : Commons.Color.popups.text
          font.family: Style.font.family
          font.pixelSize: Style.font.body
          font.bold: true
        }
        Text {
          visible: root.vpnState === "connecting"
          textFormat: Text.PlainText
          text: root.progress + "%"
          color: Commons.Color.popups.text
          font.family: Style.font.family
          font.pixelSize: Style.font.body
        }
      }

      Rectangle {
        visible: root.vpnState === "connecting"
        width: panel.width
        height: Style.space(6)
        radius: height / 2
        color: Commons.Color.muted

        Rectangle {
          width: parent.width * Math.max(0, Math.min(100, root.progress)) / 100
          height: parent.height
          radius: height / 2
          color: Commons.Color.accent
        }
      }

      Text {
        visible: root.phase.length > 0 && root.vpnState !== "error"
        width: panel.width
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        text: root.phase
        color: Commons.Color.popups.text
        font.family: Style.font.family
        font.pixelSize: Style.font.body
        opacity: 0.85
      }

      Text {
        visible: root.vpnState === "error"
        width: panel.width
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
        text: root.errorDetail.length > 0
              ? strings.t("errorPrefix").replace("%1", root.errorDetail)
              : strings.t("error")
        color: Commons.Color.popups.text
        font.family: Style.font.family
        font.pixelSize: Style.font.body
      }

      Button {
        width: panel.width
        bordered: true
        text: root.vpnState === "off" ? strings.t("turnOn") : strings.t("turnOff")
        onClicked: root.toggle()
      }

      Button {
        width: panel.width
        bordered: true
        text: strings.t("newCircuit")
        enabled: root.vpnState === "on"
        opacity: enabled ? 1 : 0.45
        onClicked: root.newCircuit()
      }

      Button {
        width: panel.width
        bordered: true
        text: strings.t("openWindow")
        onClicked: root.openWindow()
      }

      Button {
        width: panel.width
        bordered: true
        text: strings.t("quitApp")
        enabled: !quitProc.running
        onClicked: quitProc.running = true
      }
    }
  }
}
