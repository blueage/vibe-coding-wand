import QtQuick 2.7
import QtWebSockets 1.0
import QtMultimedia 5.9

Rectangle {
    id: root
    // Native EGLFS portrait canvas (170x320). Weston wrapper overrides to 320x170 + rotation 90.
    width: 170
    height: 320
    color: "#000000"

    property int portraitRotation: 0
    Component.onCompleted: console.log("TR205 UI geometry " + width + "x" + height +
        " rotation=" + portraitRotation)

    FontLoader { id: fontSansReg; source: "file:///usr/share/fonts/notosanssc_regular.otf" }
    FontLoader { id: fontSansBold; source: "file:///usr/share/fonts/notosanssc_bold.otf" }
    FontLoader { id: fontEmojiReg; source: "file:///opt/factorytest/fonts/NotoEmoji.ttf" }
    readonly property string familySans: fontSansReg.status === FontLoader.Ready ? fontSansReg.name : "sans-serif"
    readonly property string familyBold: fontSansBold.status === FontLoader.Ready ? fontSansBold.name : familySans
    readonly property string familyEmoji: fontEmojiReg.status === FontLoader.Ready ? fontEmojiReg.name : "Noto Emoji"

    readonly property color colBg: "#000000"
    readonly property color colCard: "#11161F"
    readonly property color colCardHi: "#1A2230"
    readonly property color colBorder: "#202736"
    readonly property color colText: "#E6ECF5"
    readonly property color colMuted: "#7E8A9E"
    readonly property color colGreen: "#2ECC8F"
    readonly property color colGreenBg: "#123326"
    readonly property color colCyan: "#00B8FC"
    readonly property color colCyanBg: "#0D1E2B"
    readonly property color colAmber: "#F5B841"
    readonly property color colRed: "#EB5757"
    readonly property color colRedBg: "#381519"

    property string page: "home"
    property string wifiParent: "settings"
    property bool wsConnected: false
    property bool adbOn: false
    property bool adbBusy: false
    property bool aboutVideoFull: false
    property bool powerConfirm: false
    property bool poweringOff: false
    property string powerMsg: ""
    property bool locked: false
    property string lockTime: ""
    property string lockDate: ""
    property int autoSleepSec: 0

    // Hermes voice assistant
    property bool hermesBusy: false
    property string hermesState: "idle"
    property string hermesStatus: ""
    property string hermesRecognized: ""
    property string hermesReply: ""
    property string hermesError: ""
    property string hermesReasoning: ""
    property string hermesThinkTail: ""
    property string hermesThinkStatus: ""
    property bool hermesNetReady: false
    property bool hermesNewTurn: false
    property bool hermesLocked: false
    property bool hermesHoldLong: false
    property real hermesThinkX: 0
    property real hermesGlowTime: 0
    readonly property bool hermesShowReply: root.hermesError.length === 0 && root.hermesReply.length > 0
    readonly property bool hermesShowActivity: !root.hermesShowReply &&
        (root.hermesState === "thinking" || root.hermesState === "streaming")
    property string hermesToolLog: ""
    property string hermesReplyPending: ""
    property int volumeLevel: 50
    property bool volumeToast: false

    // Test states: idle / pending / pass / fail
    property string keysState: "idle"
    property string switchState: "idle"
    property string touchState: "idle"
    property string ledState: "idle"
    property string camState: "idle"
    property string micState: "idle"
    property string spkState: "idle"
    property string btState: "idle"
    property string wifiState: "idle"

    readonly property int passCount:
        (keysState === "pass" ? 1 : 0) +
        (switchState === "pass" ? 1 : 0) +
        (touchState === "pass" ? 1 : 0) +
        (ledState === "pass" ? 1 : 0) +
        (camState === "pass" ? 1 : 0) +
        (micState === "pass" ? 1 : 0) +
        (spkState === "pass" ? 1 : 0) +
        (btState === "pass" ? 1 : 0) +
        (wifiState === "pass" ? 1 : 0)

    readonly property bool allPass: passCount === 9

    // Key test state
    property bool kUpDown: false
    property bool kDownDown: false
    property bool kPwrDown: false
    property bool kUpSeenDown: false
    property bool kUpSeenUp: false
    property bool kDownSeenDown: false
    property bool kDownSeenUp: false
    property bool kPwrSeenDown: false
    property bool kPwrSeenUp: false

    // Microswitch state
    property bool swDown: false
    property bool swSeenDown: false
    property bool swSeenUp: false

    // Touch state
    property real touchX: -1
    property real touchY: -1
    property real lastTouchX: -1
    property real lastTouchY: -1

    // LED state
    property int ledBrightness: 0

    // Camera state
    property bool camRunning: false
    property int camFrames: 0
    property real camFps: 0
    property int camCapW: 0
    property int camCapH: 0
    property int camMean: 0
    property string camErr: ""
    property bool camToggle: false

    // Mic state
    property real micLevel: 0
    property real micRms: 0
    property int micHits: 0
    property bool micRunning: false
    property bool speakerPlaying: false
    property string audioMsg: ""

    // Bluetooth state
    property bool btReady: false
    property bool btScanning: false
    property string btAddr: ""
    property string btName: "TR205-Factory"
    property string btMsg: ""
    property var btDevices: []

    // WiFi state (management page)
    property bool wifiScanning: false
    property string wifiMac: ""
    property string wifiMsg: ""
    property var wifiNets: []
    property var wifiSavedNets: []
    property var wifiOtherNets: []
    property string wifiCurrentSsid: ""
    property string wifiConnectState: "idle"
    property string wifiConnectSsid: ""
    property string wifiConnectMsg: ""
    property bool wifiConnectSaved: false
    property bool wifiConnectSecure: false
    property bool wifiPassOpen: false
    property string wifiPassSsid: ""
    property string wifiPassText: ""
    property string wifiPassPage: "abc"
    property string wifiPassError: ""

    // Battery / charger state (shown in the top status bar)
    property int batCapacity: -1
    property string batStatus: ""
    property bool usbOnline: false
    property bool acOnline: false
    readonly property bool batCharging: root.usbOnline || root.acOnline || root.batStatus === "Charging"
    readonly property color batColor: root.batCapacity < 0
        ? root.colMuted
        : (root.batCharging ? root.colGreen
            : (root.batCapacity <= 15 ? root.colRed : root.colText))
    property bool wifiConnected: false
    property string wifiIp: ""

    function stateOf(which) {
        if (which === "keys") return keysState;
        if (which === "switch") return switchState;
        if (which === "touch") return touchState;
        if (which === "led") return ledState;
        if (which === "camera") return camState;
        if (which === "mic") return micState;
        if (which === "speaker") return spkState;
        if (which === "bt") return btState;
        if (which === "wifi") return wifiState;
        if (which === "hermes") return root.hermesState === "idle" ? "idle" : "hermes";
        return "idle";
    }

    function setState(which, val) {
        if (which === "keys") keysState = val;
        else if (which === "switch") switchState = val;
        else if (which === "touch") touchState = val;
        else if (which === "led") ledState = val;
        else if (which === "camera") camState = val;
        else if (which === "mic") micState = val;
        else if (which === "speaker") spkState = val;
        else if (which === "bt") btState = val;
        else if (which === "wifi") wifiState = val;
    }

    function colorFor(st) {
        if (st === "pass") return colGreen;
        if (st === "fail") return colRed;
        if (st === "pending") return colAmber;
        if (st === "hermes") return colCyan;
        return "#596273";
    }

    function itemColorFor(st) {
        if (st === "pass") return colGreenBg;
        if (st === "fail") return colRedBg;
        if (st === "pending") return "#2A2513";
        if (st === "hermes") return colCyanBg;
        return colCard;
    }

    function labelFor(st) {
        if (st === "pass") return "通过";
        if (st === "fail") return "失败";
        if (st === "pending") return "检测中";
        if (st === "hermes") return "对话";
        return "未测";
    }

    function resetPageState(which) {
        setState(which, "idle");
    }

    function hermesFlushReplyPending() {
        if (root.hermesReplyPending.length > 0) {
            root.hermesReply += root.hermesReplyPending;
            root.hermesReplyPending = "";
            hermesScrollTimer.restart();
        }
    }

    function hermesTail(s, n) {
        if (!s) return "";
        var t = String(s).replace(/\s+/g, " ").trim();
        if (t.length <= n) return t;
        return "…" + t.substring(t.length - n);
    }

    function hermesFinishBusy() {
        root.hermesBusy = false;
        root.hermesLocked = false;
        root.hermesHoldLong = false;
        root.hermesRecognized = "";
        root.hermesStatus = "";
        if (ws.status === WebSocket.Open) root.syncLockEnable(root.page);
    }

    function hermesClearOutput() {
        root.hermesRecognized = "";
        root.hermesReply = "";
        root.hermesError = "";
        root.hermesReasoning = "";
        root.hermesThinkTail = "";
        root.hermesThinkStatus = "";
        root.hermesToolLog = "";
        root.hermesReplyPending = "";
        hermesReplyFlushTimer.stop();
        root.hermesThinkX = 0;
        root.hermesLocked = false;
        root.hermesHoldLong = false;
    }

    function hermesStartHold() {
        if (root.hermesBusy) return;
        if (root.hermesState === "thinking" || root.hermesState === "streaming" || root.hermesState === "recording") return;
        if (!root.hermesNetReady) {
            root.hermesStatus = "网络准备中，请稍候...";
            return;
        }
        root.hermesNewTurn = true;
        root.hermesClearOutput();
        root.hermesBusy = true;
        root.hermesState = "recording";
        root.hermesStatus = "正在录音...";
        hermesBodyFlick.contentY = 0;
        root.wsSend({"type": "lock_enable", "enabled": 0});
        root.wsSend({"type": "hermes_record_start"});
    }

    function hermesStopRecording() {
        if (root.hermesState !== "recording") return;
        root.hermesLocked = false;
        root.hermesHoldLong = false;
        root.hermesState = "thinking";
        root.hermesStatus = "正在识别并发送给 Jarvis...";
        root.wsSend({"type": "hermes_record_stop"});
    }

    function hermesCancelRecording() {
        if (root.hermesState !== "recording") return;
        root.wsSend({"type": "hermes_record_cancel"});
        root.hermesBusy = false;
        root.hermesLocked = false;
        root.hermesHoldLong = false;
        root.hermesStatus = "";
        root.hermesNewTurn = false;
        root.hermesState = root.hermesReply.length > 0 ? "done" : (root.hermesError.length > 0 ? "error" : "idle");
        if (ws.status === WebSocket.Open) root.syncLockEnable(root.page);
    }

    function hermesEscHtml(t) {
        var e = String(t).replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
        var re = /((?:[\u00A9\u00AE\u203C\u2049\u2122\u2139\u2194-\u21AA\u231A-\u231B\u2328\u23CF\u23E9-\u23F3\u23F8-\u23FA\u24C2\u25AA-\u25AB\u25B6\u25C0\u25FB-\u25FE\u2600-\u27BF\u2934-\u2935\u2B05-\u2B55\u3030\u303D\u3297\u3299\uFE0F\u200D]|[\uD800-\uDBFF][\uDC00-\uDFFF])(?:[ \uFE0F\u200D]*(?:[\u00A9\u00AE\u203C\u2049\u2122\u2139\u2194-\u21AA\u231A-\u231B\u2328\u23CF\u23E9-\u23F3\u23F8-\u23FA\u24C2\u25AA-\u25AB\u25B6\u25C0\u25FB-\u25FE\u2600-\u27BF\u2934-\u2935\u2B05-\u2B55\u3030\u303D\u3297\u3299\uFE0F\u200D]|[\uD800-\uDBFF][\uDC00-\uDFFF]))*[\uFE0F\u200D]*)/g;
        return e.replace(re, '<font face="' + root.familyEmoji + '">$1</font>');
    }

    function hermesEscLines(t) {
        return hermesEscHtml(t).replace(/\r?\n/g, "<br>");
    }

    function hermesThinkingRich() {
        var out = "";
        if (root.hermesRecognized.length > 0) {
            out += '<font color="#DCE7F7">' + hermesEscLines(root.hermesRecognized) + '</font>';
        }
        var act = "";
        if (root.hermesThinkStatus.length > 0) {
            act += '<font color="#F5B841">' + hermesEscLines(root.hermesThinkStatus) + '</font>';
        }
        if (root.hermesToolLog.length > 0) {
            if (act.length > 0) act += "<br>";
            act += '<font color="#8FD8FF">' + hermesEscLines(root.hermesToolLog) + '</font>';
        } else if (root.hermesThinkTail.length > 0) {
            if (act.length > 0) act += "<br>";
            act += '<font color="#F5B841">' + hermesEscLines(root.hermesThinkTail) + '</font>';
        }
        if (root.hermesReasoning.length > 0) {
            var rtail = root.hermesTail(root.hermesReasoning, 220);
            if (rtail.length > 0) {
                if (act.length > 0) act += "<br>";
                act += '<font color="#7E8A9E">' + hermesEscLines(rtail) + '</font>';
            }
        }
        if (act.length > 0) {
            if (out.length > 0) out += "<br><br>";
            out += act;
        }
        return out;
    }

    function hermesMdInline(t) {
        var parts = String(t).split("`");
        var out = "";
        for (var i = 0; i < parts.length; i++) {
            if (i % 2 === 0) {
                var x = hermesEscHtml(parts[i]);
                x = x.replace(/\[([^\]]+)\]\(([^)]+)\)/g, '<font color="#6CC8FF"><u>$1</u></font>');
                x = x.replace(/\*\*([^*]+)\*\*/g, "<b>$1</b>");
                x = x.replace(/__([^_]+)__/g, "<b>$1</b>");
                x = x.replace(/~~([^~]+)~~/g, "<s>$1</s>");
                x = x.replace(/(^|[^*])\*([^*\n]+)\*/g, "$1<i>$2</i>");
                x = x.replace(/(^|[^_])_([^_\n]+)_/g, "$1<i>$2</i>");
                out += x;
            } else {
                out += '<font face="monospace" color="#8FD8FF">' + hermesEscHtml(parts[i]) + '</font>';
            }
        }
        return out;
    }

    function hermesMdTableCells(line) {
        var t = String(line).replace(/^\s+/, "").replace(/\s+$/, "");
        if (t.charAt(0) === "|") t = t.substring(1);
        if (t.length > 0 && t.charAt(t.length - 1) === "|") t = t.substring(0, t.length - 1);
        var raw = t.split("|");
        var cells = [];
        for (var i = 0; i < raw.length; i++) {
            cells.push(raw[i].replace(/^\s+/, "").replace(/\s+$/, ""));
        }
        return cells;
    }

    function hermesMdTableSep(line) {
        var t = String(line).replace(/^\s+/, "").replace(/\s+$/, "");
        if (t.indexOf("-") < 0) return false;
        if (t.charAt(0) === "|") t = t.substring(1);
        if (t.length > 0 && t.charAt(t.length - 1) === "|") t = t.substring(0, t.length - 1);
        var parts = t.split("|");
        if (parts.length < 1) return false;
        for (var i = 0; i < parts.length; i++) {
            if (!/^\s*:?-{2,}:?\s*$/.test(parts[i])) return false;
        }
        return true;
    }

    function hermesMdToRich(md) {
        if (!md) return "";
        var lines = String(md).replace(/\r\n/g, "\n").replace(/\r/g, "\n").split("\n");
        var out = [];
        var inCode = false;
        var codeBuf = [];
        function flushCode(closed) {
            if (codeBuf.length === 0) return;
            var h = "";
            for (var j = 0; j < codeBuf.length; j++) {
                var cl = hermesEscHtml(codeBuf[j]).replace(/ /g, "&nbsp;");
                h += (j > 0 ? "<br>" : "") + cl;
            }
            out.push('<font face="monospace" color="#9AD8FF">' + h + '</font>');
            codeBuf = [];
        }
        for (var i = 0; i < lines.length; i++) {
            var line = lines[i];
            if (/^\s*```/.test(line)) {
                if (!inCode) {
                    inCode = true;
                    codeBuf = [];
                } else {
                    flushCode(true);
                    inCode = false;
                }
                continue;
            }
            if (inCode) {
                codeBuf.push(line);
                continue;
            }
            if (/^\s*$/.test(line)) {
                out.push("");
                continue;
            }
            if (line.indexOf("|") >= 0 && i + 1 < lines.length && hermesMdTableSep(lines[i + 1])) {
                var head = hermesMdTableCells(line);
                var tcols = head.length;
                var hline = "";
                for (var tc = 0; tc < tcols; tc++) {
                    if (tc > 0) hline += '<font color="#3A4658"> │ </font>';
                    hline += '<font color="#8FD8FF"><b>' + hermesMdInline(head[tc]) + "</b></font>";
                }
                out.push(hline);
                out.push('<font color="#3A4658">──────────</font>');
                var ri = i + 2;
                while (ri < lines.length && lines[ri].indexOf("|") >= 0 && !/^\s*$/.test(lines[ri])) {
                    var rc = hermesMdTableCells(lines[ri]);
                    var rline = "";
                    var ncol = Math.max(tcols, rc.length);
                    for (var ci = 0; ci < ncol; ci++) {
                        if (ci > 0) rline += '<font color="#3A4658"> │ </font>';
                        rline += hermesMdInline(ci < rc.length ? rc[ci] : "");
                    }
                    out.push(rline);
                    ri++;
                }
                i = ri - 1;
                continue;
            }
            var hm = line.match(/^\s*#{1,6}\s+(.*)$/);
            if (hm) {
                out.push('<font color="#8FD8FF"><b>' + hermesMdInline(hm[1]) + "</b></font>");
                continue;
            }
            if (/^\s*([-*_]\s*){3,}$/.test(line)) {
                out.push('<font color="#3A4658">──────────</font>');
                continue;
            }
            var bq = line.match(/^\s*>\s?(.*)$/);
            if (bq) {
                out.push('<font color="#9AAEC8">▎' + hermesMdInline(bq[1]) + "</font>");
                continue;
            }
            var ul = line.match(/^(\s*)[-*+]\s+(.*)$/);
            if (ul) {
                var ind = "";
                for (var k = 0; k < Math.floor(ul[1].length / 2); k++) ind += "&nbsp;&nbsp;";
                out.push(ind + "• " + hermesMdInline(ul[2]));
                continue;
            }
            var ol = line.match(/^(\s*)(\d+)\.\s+(.*)$/);
            if (ol) {
                var ind2 = "";
                for (var k2 = 0; k2 < Math.floor(ol[1].length / 2); k2++) ind2 += "&nbsp;&nbsp;";
                out.push(ind2 + ol[2] + ". " + hermesMdInline(ol[3]));
                continue;
            }
            out.push(hermesMdInline(line));
        }
        if (inCode) flushCode(false);
        return out.join("<br>");
    }

    function hermesThinkLine() {
        if (!root.hermesNetReady && root.hermesState !== "recording" &&
            root.hermesState !== "thinking" && root.hermesState !== "streaming")
            return "网络准备中，请稍候...";
        if (root.hermesState === "recording") {
            if (hermesHoldTouch.dragCancel) return "松开取消发送";
            if (root.hermesLocked) return "录音已锁定 · 点击发送 · 上划取消";
            if (root.hermesHoldLong) return "正在录音 · 松开发送 / 下划锁定 / 上划取消";
            return "正在录音... 松开发送 · 上划取消";
        }
        if (root.hermesState === "thinking" || root.hermesState === "streaming") {
            var t = root.hermesThinkTail.length > 0 ? root.hermesThinkTail : root.hermesThinkStatus;
            if (t.length > 0) return t;
            return root.hermesState === "streaming" ? "正在回复..." : "正在思考...";
        }
        if (root.hermesState === "error") return root.hermesError.length > 0 ? root.hermesError : "出错了";
        if (root.hermesState === "done") return "完成 · 按住说话";
        return "按住说话，松开发送 · 下划锁定 · 上划取消";
    }

    function wifiSplitNets(list) {
        var sav = [], oth = [];
        if (list) {
            for (var i = 0; i < list.length; i++) {
                var n = list[i];
                if (n.saved || n.connected) sav.push(n);
                else oth.push(n);
            }
        }
        root.wifiSavedNets = sav;
        root.wifiOtherNets = oth;
    }

    function wifiBars(sig) {
        var s = Number(sig || -100);
        if (s >= -55) return 4;
        if (s >= -67) return 3;
        if (s >= -78) return 2;
        return 1;
    }

    function wifiRefresh() {
        if (root.wifiScanning || root.wifiConnectState === "connecting") return;
        root.wifiState = "pending";
        root.wifiMsg = "正在扫描 WiFi...";
        root.wifiNets = [];
        root.wifiSavedNets = [];
        root.wifiOtherNets = [];
        root.wsSend({"type": "wifi_start"});
    }

    function wifiConnectNet(n) {
        if (!n || n.connected) return;
        if (root.wifiConnectState === "connecting" || root.wifiScanning) return;
        root.wifiConnectSsid = String(n.ssid || "");
        root.wifiConnectSaved = !!(n.saved || n.connected);
        root.wifiConnectSecure = !!n.secure;
        root.wifiConnectState = "connecting";
        root.wifiConnectMsg = "正在连接 " + n.ssid + "...";
        root.wifiPassError = "";
        root.wsSend({"type": "wifi_connect", "ssid": String(n.ssid || ""),
                     "password": "", "secure": root.wifiConnectSecure ? 1 : 0,
                     "saved": root.wifiConnectSaved ? 1 : 0});
    }

    function wifiDisconnectNet() {
        if (root.wifiConnectState === "connecting") return;
        root.wifiConnectState = "connecting";
        root.wifiConnectMsg = "正在断开...";
        root.wsSend({"type": "wifi_disconnect"});
    }

    function wifiForgetNet(n) {
        if (!n || !n.ssid || root.wifiConnectState === "connecting") return;
        root.wifiConnectSsid = String(n.ssid);
        root.wifiConnectState = "connecting";
        root.wifiConnectMsg = "正在忘记 " + n.ssid + "...";
        root.wsSend({"type": "wifi_forget", "ssid": String(n.ssid)});
    }

    function wifiSelectNet(n) {
        if (!n || n.connected) return;
        if (root.wifiConnectState === "connecting") return;
        if (n.saved || !n.secure) {
            root.wifiConnectNet(n);
        } else {
            root.wifiPassSsid = String(n.ssid || "");
            root.wifiPassText = "";
            root.wifiPassPage = "abc";
            root.wifiPassError = "";
            root.wifiPassOpen = true;
        }
    }

    function wifiPassDots() {
        var s = "";
        for (var i = 0; i < root.wifiPassText.length; i++) s += "*";
        return s;
    }

    function wifiKeyLabels() {
        var lo = ["q","w","e","r","t","y","u","i","o","p","a","s","d","f","g","h","j","k","l","z","x","c","v","b","n","m","-","_","@","."];
        if (root.wifiPassPage === "sym")
            return ["1","2","3","4","5","6","7","8","9","0","!","@","#","$","%","^","&","*","(",")","-","_","+","=",":",";","/","?",",","'"];
        if (root.wifiPassPage === "ABC") {
            var up = [];
            for (var i = 0; i < lo.length; i++) up.push(lo[i].toUpperCase());
            return up;
        }
        return lo;
    }

    function wifiPassAppend(ch) {
        if (root.wifiConnectState === "connecting") return;
        if (root.wifiPassText.length >= 64) return;
        root.wifiPassText += ch;
        root.wifiPassError = "";
    }

    function wifiPassBackspace() {
        if (root.wifiConnectState === "connecting") return;
        if (root.wifiPassText.length > 0)
            root.wifiPassText = root.wifiPassText.substring(0, root.wifiPassText.length - 1);
    }

    function wifiBottomLabel(k) {
        if (k === "case") return (root.wifiPassPage === "abc") ? "Aa" : "abc";
        if (k === "sym") return (root.wifiPassPage === "sym") ? "abc" : "123";
        if (k === "del") return "删";
        if (k === "space") return "空格";
        return "连接";
    }

    function wifiBottomAction(k) {
        if (root.wifiConnectState === "connecting") return;
        if (k === "case") {
            root.wifiPassPage = (root.wifiPassPage === "abc") ? "ABC" : "abc";
        } else if (k === "sym") {
            root.wifiPassPage = (root.wifiPassPage === "sym") ? "abc" : "sym";
        } else if (k === "del") {
            root.wifiPassBackspace();
        } else if (k === "space") {
            root.wifiPassAppend(" ");
        } else if (k === "ok") {
            root.wifiSubmitPassword();
        }
    }

    function wifiSubmitPassword() {
        if (root.wifiConnectState === "connecting") return;
        if (root.wifiPassText.length < 8) {
            root.wifiPassError = "密码至少 8 位";
            return;
        }
        root.wifiConnectSsid = root.wifiPassSsid;
        root.wifiConnectSaved = false;
        root.wifiConnectSecure = true;
        root.wifiConnectState = "connecting";
        root.wifiConnectMsg = "正在连接 " + root.wifiPassSsid + "...";
        root.wifiPassError = "";
        root.wsSend({"type": "wifi_connect", "ssid": root.wifiPassSsid,
                     "password": root.wifiPassText, "secure": 1, "saved": 0});
    }

    function wsSend(obj) {
        if (ws.status === WebSocket.Open) {
            ws.sendTextMessage(JSON.stringify(obj));
        }
    }

    function toggleAdb() {
        if (root.adbBusy) return;
        root.adbBusy = true;
        root.wsSend({"type": "adb_set", "enabled": root.adbOn ? 0 : 1});
    }

    function pad2(n) {
        return n < 10 ? ("0" + n) : ("" + n);
    }

    function updateClock() {
        var d = new Date();
        root.lockTime = pad2(d.getHours()) + ":" + pad2(d.getMinutes());
        var wd = ["日", "一", "二", "三", "四", "五", "六"][d.getDay()];
        root.lockDate = (d.getMonth() + 1) + "月" + d.getDate() + "日 星期" + wd;
    }

    function syncLockEnable(p) {
        wsSend({"type": "lock_enable", "enabled": (p === "keys" || p === "about" || root.hermesBusy) ? 0 : 1});
    }

    function setLocked(v, autoMs) {
        v = !!v;
        var was = root.locked;
        if (was !== v) {
            root.locked = v;
            console.log("TR205 locked=" + v);
        }
        if (!v) {
            root.autoSleepSec = 0;
            lockCountdown.stop();
            return;
        }
        if (!was) {
            root.powerConfirm = false;
            root.powerMsg = "";
            if (root.page === "camera" || root.page === "mic" || root.page === "about") root.openPage("home");
            root.updateClock();
        }
        var ms = Number(autoMs !== undefined ? autoMs : 0);
        if (ms > 0) {
            root.autoSleepSec = Math.ceil(ms / 1000);
            lockCountdown.restart();
        } else {
            root.autoSleepSec = 0;
            lockCountdown.stop();
        }
    }

    function goBack() {
        if (root.aboutVideoFull) {
            root.aboutVideoFull = false;
            return;
        }
        var p = root.page;
        if (p === "settings") root.openPage("home");
        else if (p === "factory" || p === "dev" || p === "about") root.openPage("settings");
        else if (p === "wifi") root.openPage(root.wifiParent);
        else if (p === "hermes") root.openPage("home");
        else root.openPage("factory");
    }

    function openPage(p) {
        if (p === "wifi" && (root.page === "settings" || root.page === "factory"))
            root.wifiParent = root.page;
        if (root.page === "about" && p !== "about") {
            root.aboutVideoFull = false;
            aboutVideo.pause();
        }
        if (root.page === "camera" && p !== "camera") wsSend({"type": "camera_stop"});
        if (root.page === "mic" && p !== "mic") wsSend({"type": "mic_stop"});
        if (root.page === "hermes" && p !== "hermes" && root.hermesState === "recording") {
            wsSend({"type": "hermes_record_stop"});
            root.hermesLocked = false;
            root.hermesHoldLong = false;
            root.hermesState = "thinking";
            root.hermesStatus = "正在识别并发送给 Hermes...";
        }
        if (root.page === "led" && p !== "led" && root.ledBrightness > 0) {
            wsSend({"type": "led", "brightness": 0});
        }
        root.page = p;
        if (p !== "wifi") root.wifiPassOpen = false;
        if (p === "hermes") {
            if (root.hermesState === "error" && !root.hermesBusy &&
                (root.hermesError.indexOf("网络") >= 0 ||
                 root.hermesError.indexOf("超时") >= 0 ||
                 root.hermesError.indexOf("连接") >= 0)) {
                root.hermesError = "";
                root.hermesState = root.hermesReply.length > 0 ? "done" : "idle";
                root.hermesStatus = "";
            }
            wsSend({"type": "hermes_net_check"});
        }
        root.syncLockEnable(p);

        if (p === "about") {
            root.aboutVideoFull = false;
            aboutVideo.play();
        } else if (p === "camera") {
            root.camState = "pending";
            root.camFrames = 0;
            root.camFps = 0;
            root.camErr = "";
            root.camToggle = false;
            camImg.source = "";
            wsSend({"type": "camera_start"});
        } else if (p === "mic") {
            root.micState = "pending";
            root.micHits = 0;
            root.micLevel = 0;
            root.micRms = 0;
            root.audioMsg = "";
            wsSend({"type": "mic_start"});
        } else if (p === "led") {
            if (root.ledState === "idle") root.ledState = "pending";
        } else if (p === "touch") {
            root.touchState = "pending";
            try { touchTrail.clear(); } catch (e) {}
            root.touchX = -1;
            root.touchY = -1;
            root.lastTouchX = -1;
            root.lastTouchY = -1;
        } else if (p === "switch") {
            root.swDown = false;
            root.swSeenDown = false;
            root.swSeenUp = false;
            if (root.switchState === "pass") root.switchState = "idle";
        } else if (p === "speaker") {
            if (root.spkState === "idle") root.spkState = "pending";
        } else if (p === "keys") {
            if (root.keysState === "pass") {
                // keep pass display, no reset needed
            }
        } else if (p === "bt") {
            if (root.btState !== "pass") root.btState = "pending";
            if (!root.btReady) root.btMsg = "正在初始化蓝牙...";
            wsSend({"type": "bt_start"});
        } else if (p === "wifi") {
            root.wifiConnectState = "idle";
            root.wifiConnectMsg = "";
            root.wifiConnectSsid = "";
            root.wifiPassOpen = false;
            root.wifiPassError = "";
            root.wifiRefresh();
        }
    }

    function resetKeysTest() {
        root.kUpDown = false; root.kDownDown = false; root.kPwrDown = false;
        root.kUpSeenDown = false; root.kUpSeenUp = false;
        root.kDownSeenDown = false; root.kDownSeenUp = false;
        root.kPwrSeenDown = false; root.kPwrSeenUp = false;
        root.keysState = "idle";
    }

    function resetSwitchTest() {
        root.swDown = false; root.swSeenDown = false; root.swSeenUp = false;
        root.switchState = "idle";
    }

    function resetMicTest() {
        root.micHits = 0;
        root.micState = "pending";
    }

    function addTouch(px, py) {
        try {
            if (touchTrail.count >= 32) touchTrail.remove(0);
            touchTrail.append({"px": px, "py": py});
        } catch (e) {}
    }

    function handleMessage(msg) {
        if (!msg || !msg.type) return;

        if (msg.type === "hello" || msg.type === "status") {
            root.adbOn = !!msg.adb;
            root.adbBusy = false;
            if (msg.led !== undefined) root.ledBrightness = Number(msg.led);
            if (msg.locked !== undefined) root.setLocked(!!msg.locked, msg.auto_sleep_ms);
            if (msg.wifi !== undefined) {
                root.wifiConnected = !!msg.wifi;
                root.wifiIp = (msg.wifi_ip !== undefined) ? String(msg.wifi_ip) : "";
            }
            if (msg.volume !== undefined) root.volumeLevel = Number(msg.volume);
            if (msg.hermes_net !== undefined) root.hermesNetReady = Number(msg.hermes_net) === 1;
            return;
        }

        if (msg.type === "hermes_net") {
            var hnrWas = root.hermesNetReady;
            root.hermesNetReady = Number(msg.ready) === 1;
            if (!root.hermesNetReady && root.hermesState === "idle")
                root.hermesStatus = "网络准备中...";
            if (root.hermesNetReady && !hnrWas && root.hermesState === "error" && !root.hermesBusy &&
                (root.hermesError.indexOf("网络") >= 0 ||
                 root.hermesError.indexOf("超时") >= 0 ||
                 root.hermesError.indexOf("连接") >= 0)) {
                root.hermesError = "";
                root.hermesState = root.hermesReply.length > 0 ? "done" : "idle";
                root.hermesStatus = "";
            }
            return;
        }

        if (msg.type === "volume") {
            root.volumeLevel = Number(msg.volume !== undefined ? msg.volume : 50);
            root.volumeToast = true;
            volumeToastTimer.restart();
            return;
        }

        if (msg.type === "wifi_link") {
            root.wifiConnected = !!msg.connected;
            root.wifiIp = (msg.ip !== undefined) ? String(msg.ip) : "";
            if (!root.wifiConnected) root.wifiCurrentSsid = "";
            return;
        }

        if (msg.type === "wifi_connect_status") {
            var wst = String(msg.state || "");
            var wss = String(msg.ssid || "");
            if (wss.length > 0) root.wifiConnectSsid = wss;
            root.wifiConnectState = wst;
            if (wst === "connecting") {
                root.wifiConnectMsg = "正在连接 " + wss + "...";
            } else if (wst === "ok") {
                var wip = String(msg.ip || "");
                root.wifiConnected = true;
                root.wifiIp = wip;
                root.wifiCurrentSsid = wss;
                root.wifiConnectMsg = "已连接 " + wss + (wip.length > 0 ? " · " + wip : "");
                root.wifiPassOpen = false;
                root.wifiPassError = "";
                root.wifiState = "pass";
                if (root.page === "wifi") root.wsSend({"type": "wifi_start"});
            } else if (wst === "fail") {
                var wem = String(msg.message || "连接失败");
                root.wifiConnectMsg = wem;
                if (root.wifiPassOpen) {
                    root.wifiPassError = wem;
                } else if (root.wifiConnectSaved && root.wifiConnectSecure && wss.length > 0) {
                    root.wifiPassSsid = wss;
                    root.wifiPassText = "";
                    root.wifiPassPage = "abc";
                    root.wifiPassError = wem;
                    root.wifiPassOpen = true;
                }
            } else if (wst === "disconnected") {
                root.wifiConnected = false;
                root.wifiIp = "";
                root.wifiCurrentSsid = "";
                root.wifiConnectState = "idle";
                root.wifiConnectMsg = String(msg.message || "已断开 WiFi");
                if (root.page === "wifi") root.wsSend({"type": "wifi_start"});
            }
            return;
        }

        if (msg.type === "wifi_forget_status") {
            var fst = String(msg.state || "");
            var fss = String(msg.ssid || "");
            root.wifiConnectState = (fst === "ok") ? "ok" : "fail";
            root.wifiConnectMsg = String(msg.message || (fst === "ok" ? "已忘记该网络" : "忘记网络失败"));
            if (fst === "ok") {
                if (root.wifiCurrentSsid === fss) {
                    root.wifiConnected = false;
                    root.wifiIp = "";
                    root.wifiCurrentSsid = "";
                }
                if (root.page === "wifi") root.wsSend({"type": "wifi_start"});
            }
            return;
        }

        if (msg.type === "lock_state") {
            root.setLocked(!!msg.locked, msg.auto_sleep_ms);
            return;
        }

        if (msg.type === "key") {
            var down = (msg.pressed === 1);
            if (msg.name === "vol_up") {
                root.kUpDown = down;
                if (down) root.kUpSeenDown = true; else root.kUpSeenUp = true;
            } else if (msg.name === "vol_down") {
                root.kDownDown = down;
                if (down) root.kDownSeenDown = true; else root.kDownSeenUp = true;
            } else if (msg.name === "power") {
                root.kPwrDown = down;
                if (down) root.kPwrSeenDown = true; else root.kPwrSeenUp = true;
            } else if (msg.name === "switch") {
                root.swDown = down;
                if (down) root.swSeenDown = true; else root.swSeenUp = true;
                if (root.swSeenDown && root.swSeenUp) root.switchState = "pass";
            }
            if (root.kUpSeenDown && root.kUpSeenUp &&
                root.kDownSeenDown && root.kDownSeenUp &&
                root.kPwrSeenDown && root.kPwrSeenUp) {
                root.keysState = "pass";
            }
            return;
        }

        if (msg.type === "led_state") {
            root.ledBrightness = Number(msg.brightness);
            if (root.ledState === "pending" && root.ledBrightness > 0) {
                // Operator still confirms visually on the LED page
            }
            return;
        }

        if (msg.type === "camera_status") {
            if (msg.running) {
                root.camRunning = true;
                root.camFrames = Number(msg.frames || 0);
                root.camFps = Number(msg.fps || 0);
                root.camCapW = Number(msg.cap_w || 0);
                root.camCapH = Number(msg.cap_h || 0);
                root.camMean = Number(msg.mean || 0);
                root.camErr = "";
                if (root.camFrames >= 5 && root.camState !== "pass") {
                    root.camState = "pass";
                }
            } else if (msg.ok) {
                root.camRunning = false;
            } else {
                root.camRunning = false;
                root.camErr = String(msg.error || "camera error");
                root.camState = "fail";
            }
            return;
        }

        if (msg.type === "mic_level") {
            root.micRms = Number(msg.rms || 0);
            root.micLevel = Math.max(0, Math.min(1, Number(msg.level || 0)));
            root.micRunning = true;
            if (root.micState !== "pass" && root.micLevel > 0.15) {
                root.micHits += 1;
                if (root.micHits >= 3) root.micState = "pass";
            }
            return;
        }

        if (msg.type === "mic_status") {
            root.micRunning = !!msg.running;
            if (!msg.running) root.micLevel = 0;
            return;
        }

        if (msg.type === "speaker_status") {
            root.speakerPlaying = !!msg.playing;
            if (msg.playing) {
                root.audioMsg = "正在播放...";
            } else if (msg.ok === false) {
                root.audioMsg = "播放失败（音频设备异常）";
                root.spkState = "fail";
            } else {
                root.audioMsg = "播放完成，请确认是否听到声音";
            }
            return;
        }

        if (msg.type === "playback_done") {
            if (msg.ok) root.audioMsg = "回放完成";
            else root.audioMsg = "回放失败";
            return;
        }

        if (msg.type === "bt_status") {
            if (msg.state === "init") {
                root.btMsg = (msg.message !== undefined) ? String(msg.message) : "正在初始化蓝牙...";
                if (root.btState !== "pass") root.btState = "pending";
            } else if (msg.state === "ready" && msg.ok) {
                root.btReady = !!msg.up;
                root.btAddr = (msg.addr !== undefined) ? String(msg.addr) : "";
                root.btName = (msg.name !== undefined) ? String(msg.name) : "TR205-Factory";
                root.btMsg = "";
                if (root.btReady) root.btState = "pass";
                else { root.btState = "fail"; root.btMsg = "蓝牙适配器未启动"; }
            } else {
                root.btReady = false;
                root.btMsg = (msg.error !== undefined) ? String(msg.error) : "蓝牙初始化失败";
                root.btState = "fail";
            }
            return;
        }

        if (msg.type === "bt_scan_result") {
            root.btScanning = !!msg.scanning;
            if (msg.scanning) {
                root.btMsg = "正在扫描附近设备...";
            } else if (msg.ok) {
                root.btDevices = msg.devices ? msg.devices : [];
                root.btMsg = root.btDevices.length > 0
                    ? ("发现 " + root.btDevices.length + " 台设备")
                    : "扫描完成，未发现设备";
            } else {
                root.btDevices = [];
                root.btMsg = (msg.error !== undefined) ? String(msg.error) : "扫描失败";
            }
            return;
        }

        if (msg.type === "wifi_status") {
            root.wifiScanning = !!msg.scanning;
            if (msg.mac !== undefined) root.wifiMac = String(msg.mac || "");
            if (msg.scanning) {
                root.wifiMsg = "正在扫描 WiFi...";
                if (root.wifiState !== "pass") root.wifiState = "pending";
            } else if (msg.ok) {
                if (msg.connected_ssid !== undefined)
                    root.wifiCurrentSsid = String(msg.connected_ssid || "");
                root.wifiNets = msg.networks ? msg.networks : [];
                root.wifiSplitNets(root.wifiNets);
                if (root.wifiNets.length > 0) {
                    root.wifiMsg = "发现 " + root.wifiNets.length + " 个网络";
                    root.wifiState = "pass";
                } else {
                    root.wifiMsg = "未发现 WiFi 网络";
                    root.wifiState = "fail";
                }
            } else {
                root.wifiNets = [];
                root.wifiSavedNets = [];
                root.wifiOtherNets = [];
                root.wifiMsg = (msg.error !== undefined) ? String(msg.error) : "WiFi 扫描失败";
                root.wifiState = "fail";
            }
            return;
        }

        if (msg.type === "hermes_event") {
            var hev = {};
            try {
                hev = JSON.parse(String(msg.raw !== undefined ? msg.raw : "{}"));
            } catch (e) {
                return;
            }
            if (!hev || !hev.event) return;
            if ((hev.event === "recognized" || hev.event === "question") && root.hermesNewTurn) {
                root.hermesNewTurn = false;
                root.hermesClearOutput();
            }
            if (hev.event === "partial") {
                var hl = (hev.text !== undefined && hev.text !== null) ? String(hev.text) : "";
                if (hl.length > 0) {
                    root.hermesRecognized = hl;
                    hermesScrollTimer.restart();
                    console.log("TR205 hermes partial len=" + hl.length + " state=" + root.hermesState);
                }
            } else if (hev.event === "recognized") {
                root.hermesLocked = false;
                root.hermesHoldLong = false;
                root.hermesRecognized = (hev.text !== undefined && hev.text !== null) ? String(hev.text) : "";
                root.hermesState = "thinking";
                root.hermesStatus = "Jarvis 思考中...";
                hermesBodyFlick.contentY = 0;
            } else if (hev.event === "question") {
                root.hermesLocked = false;
                root.hermesHoldLong = false;
                if (hev.text !== undefined && String(hev.text).length > 0) {
                    root.hermesRecognized = String(hev.text);
                }
                root.hermesState = "thinking";
                root.hermesStatus = "Jarvis 思考中...";
                hermesBodyFlick.contentY = 0;
            } else if (hev.event === "thinking") {
                var ht = (hev.text !== undefined && hev.text !== null) ? String(hev.text).trim() : "";
                if (ht.length > 0) {
                    root.hermesThinkStatus = ht;
                    if (root.hermesReasoning.length === 0) {
                        root.hermesThinkTail = ht;
                    }
                    hermesScrollTimer.restart();
                }
            } else if (hev.event === "reasoning") {
                var hd = (hev.delta !== undefined && hev.delta !== null) ? String(hev.delta) : "";
                if (hd.length > 0) {
                    root.hermesReasoning += hd;
                    root.hermesThinkTail = root.hermesTail(root.hermesReasoning, 60);
                    root.hermesState = "thinking";
                    hermesScrollTimer.restart();
                }
            } else if (hev.event === "tool") {
                var tname = String(hev.name || "工具");
                var tctx = String(hev.context || "");
                var tline = "";
                if (hev.phase === "start") {
                    tline = "• 工具 " + tname + (tctx.length > 0 ? "：" + tctx : "");
                } else if (hev.phase === "complete") {
                    if (hev.is_error) {
                        tline = "• 工具 " + tname + " 出错";
                    } else {
                        tline = "• 工具 " + tname + " 完成" + (tctx.length > 0 ? "：" + tctx : "");
                    }
                }
                if (tline.length > 0) {
                    var tl = root.hermesToolLog.length > 0
                             ? (root.hermesToolLog + "\n" + tline) : tline;
                    if (tl.length > 700) tl = "…" + tl.substring(tl.length - 700);
                    root.hermesToolLog = tl;
                    root.hermesThinkTail = tline;
                    hermesScrollTimer.restart();
                }
            } else if (hev.event === "reply_delta") {
                var rd = (hev.delta !== undefined && hev.delta !== null) ? String(hev.delta) : "";
                if (rd.length > 0) {
                    root.hermesReplyPending += rd;
                    root.hermesState = "streaming";
                    root.hermesStatus = "Jarvis 回复中...";
                    if (!hermesReplyFlushTimer.running)
                        hermesReplyFlushTimer.start();
                }
            } else if (hev.event === "done") {
                hermesReplyFlushTimer.stop();
                if (hev.ok === false) {
                    root.hermesError = (hev.message !== undefined) ? String(hev.message) : "Jarvis 出错";
                    root.hermesState = "error";
                    console.log("TR205 hermes_event error=" + root.hermesError);
                } else {
                    if (hev.reply !== undefined && hev.reply !== null && String(hev.reply).length > 0) {
                        root.hermesReply = String(hev.reply);
                        root.hermesReplyPending = "";
                    } else {
                        root.hermesFlushReplyPending();
                    }
                    root.hermesError = "";
                    root.hermesState = "done";
                    console.log("TR205 hermes_stream done recognized=" + root.hermesRecognized.length +
                                " reply=" + root.hermesReply.length + " reasoning=" + root.hermesReasoning.length);
                }
                hermesScrollTimer.restart();
                root.hermesFinishBusy();
            } else if (hev.event === "error") {
                if (root.hermesNewTurn) {
                    root.hermesNewTurn = false;
                    root.hermesClearOutput();
                }
                hermesReplyFlushTimer.stop();
                root.hermesReplyPending = "";
                root.hermesError = (hev.message !== undefined) ? String(hev.message) : "Jarvis 出错";
                root.hermesState = "error";
                console.log("TR205 hermes_stream error=" + root.hermesError);
                root.hermesFinishBusy();
            }
            return;
        }

        if (msg.type === "hermes_status") {
            root.hermesStatus = (msg.message !== undefined) ? String(msg.message) : "";
            if (msg.state === "recording") {
                root.hermesState = "recording";
                root.hermesBusy = true;
            } else if (msg.state === "thinking") {
                root.hermesState = "thinking";
                root.hermesBusy = true;
            } else if (msg.state === "idle") {
                root.hermesBusy = false;
                root.hermesStatus = "";
                root.hermesNewTurn = false;
                root.hermesState = root.hermesReply.length > 0 ? "done" : "idle";
                if (ws.status === WebSocket.Open) root.syncLockEnable(root.page);
            }
            return;
        }

        if (msg.type === "hermes_result") {
            hermesReplyFlushTimer.stop();
            root.hermesReplyPending = "";
            root.hermesBusy = false;
            root.hermesStatus = "";
            try {
                var hres = JSON.parse(String(msg.raw !== undefined ? msg.raw : "{}"));
                if (hres && hres.ok) {
                    root.hermesRecognized = (hres.recognized !== undefined && hres.recognized !== null) ? String(hres.recognized) : "";
                    root.hermesReply = (hres.reply !== undefined && hres.reply !== null) ? String(hres.reply) : "";
                    root.hermesError = "";
                    root.hermesState = "done";
                    console.log("TR205 hermes_result ok recognized=" + root.hermesRecognized.length +
                                " reply=" + root.hermesReply.length);
                } else {
                    root.hermesError = (hres && hres.error) ? String(hres.error) : "Hermes 返回错误";
                    root.hermesState = "error";
                    console.log("TR205 hermes_result error=" + root.hermesError);
                }
            } catch (e) {
                root.hermesError = "解析 Hermes 回复失败";
                root.hermesState = "error";
            }
            if (ws.status === WebSocket.Open) root.syncLockEnable(root.page);
            return;
        }

        if (msg.type === "hermes_error") {
            if (root.hermesNewTurn) {
                root.hermesNewTurn = false;
                root.hermesClearOutput();
            }
            root.hermesBusy = false;
            root.hermesLocked = false;
            root.hermesHoldLong = false;
            root.hermesStatus = "";
            root.hermesError = (msg.message !== undefined) ? String(msg.message) : "调用 Hermes 失败";
            root.hermesState = "error";
            console.log("TR205 hermes_error=" + root.hermesError);
            if (ws.status === WebSocket.Open) root.syncLockEnable(root.page);
            return;
        }

        if (msg.type === "adb_state") {
            root.adbOn = !!msg.on;
            root.adbBusy = false;
            if (msg.message !== undefined) console.log("TR205 adb_state=" + msg.message);
            return;
        }

        if (msg.type === "power_status") {
            root.batCapacity = Number(msg.capacity !== undefined ? msg.capacity : -1);
            root.batStatus = (msg.status !== undefined) ? String(msg.status) : "";
            root.usbOnline = (msg.usb_online === 1);
            root.acOnline = (msg.ac_online === 1);
            return;
        }

        if (msg.type === "poweroff_status") {
            if (msg.message !== undefined) root.powerMsg = String(msg.message);
            if (msg.ok) {
                root.poweringOff = true;
                root.powerConfirm = false;
            } else {
                root.poweringOff = false;
                root.powerConfirm = true;
            }
            return;
        }
    }

    Timer {
        id: volumeToastTimer
        interval: 1300
        repeat: false
        onTriggered: root.volumeToast = false
    }

    // ========================================================================
    // WebSocket to factorytestd (127.0.0.1:18770)
    // ========================================================================
    WebSocket {
        id: ws
        url: "ws://127.0.0.1:18770"
        active: true

        onStatusChanged: {
            root.wsConnected = (ws.status === WebSocket.Open);
            if (root.wsConnected) {
                root.wsSend({"type": "get_status"});
                root.syncLockEnable(root.page);
                if (root.page === "camera") root.wsSend({"type": "camera_start"});
                if (root.page === "mic") root.wsSend({"type": "mic_start"});
                if (root.page === "bt") root.wsSend({"type": "bt_start"});
                if (root.page === "wifi") root.wsSend({"type": "wifi_start"});
            }
        }

        onTextMessageReceived: {
            try {
                var msg = JSON.parse(message);
                root.handleMessage(msg);
            } catch (e) {
                console.log("FactoryTest WS parse err:", e);
            }
        }
    }

    Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: {
            if (ws.status === WebSocket.Closed || ws.status === WebSocket.Error) {
                ws.active = false;
                ws.active = true;
            }
        }
    }

    Timer {
        interval: 1000
        running: root.locked
        repeat: true
        triggeredOnStart: true
        onTriggered: root.updateClock()
    }

    Timer {
        id: lockCountdown
        interval: 1000
        repeat: true
        running: false
        onTriggered: {
            if (root.autoSleepSec > 0) root.autoSleepSec -= 1;
            if (root.autoSleepSec <= 0) lockCountdown.stop();
        }
    }

    ListModel { id: touchTrail }

    // ========================================================================
    // PORTRAIT CONTAINER (170 x 320 rotated inside 320 x 170 Weston canvas)
    // ========================================================================
    Rectangle {
        id: portraitRoot
        width: 170
        height: 320
        anchors.centerIn: parent
        rotation: root.portraitRotation
        color: root.colBg
        clip: true

        // ------------------------------------------------------------------
        // Top status bar (y 0..24)
        // ------------------------------------------------------------------
        Rectangle {
            id: topBar
            visible: root.page !== "hermes" && !root.aboutVideoFull
            x: 0; y: 0
            width: 170; height: 40
            color: "#000000"
            z: 100

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width; height: 1
                color: "#181E2B"
            }

            Text {
                x: 8
                width: 100
                elide: Text.ElideRight
                anchors.verticalCenter: parent.verticalCenter
                font.family: root.familyBold
                font.pixelSize: 10
                color: root.colText
                text: {
                    if (root.page === "home") return "Rick C-137";
                    if (root.page === "settings") return "设置";
                    if (root.page === "factory") return "工厂测试";
                    if (root.page === "dev") return "开发者模式";
                    if (root.page === "about") return "关于";
                    if (root.page === "keys") return "按键测试";
                    if (root.page === "switch") return "微动开关";
                    if (root.page === "touch") return "触摸屏测试";
                    if (root.page === "led") return "灯光测试";
                    if (root.page === "camera") return "摄像头测试";
                    if (root.page === "mic") return "麦克风测试";
                    if (root.page === "speaker") return "扬声器测试";
                    if (root.page === "bt") return "蓝牙测试";
                    if (root.page === "wifi") return "WiFi 管理";
                    if (root.page === "hermes") return "Hermes 助手";
                    return "";
                }
            }

            // Stock-style battery level + charging indicator (top right)
            Item {
                id: topBattery
                x: 113; y: 0
                width: 55; height: 40

                Canvas {
                    id: chargeBolt
                    x: 0; y: 13
                    width: 7; height: 14
                    visible: root.batCharging
                    antialiasing: true
                    property color ink: root.batColor
                    onInkChanged: requestPaint()
                    onVisibleChanged: requestPaint()
                    Component.onCompleted: requestPaint()
                    onPaint: {
                        var ctx = getContext("2d");
                        ctx.clearRect(0, 0, width, height);
                        if (!visible) return;
                        ctx.beginPath();
                        ctx.moveTo(4.2, 0);
                        ctx.lineTo(0, 8.2);
                        ctx.lineTo(2.8, 8.2);
                        ctx.lineTo(1.8, 14);
                        ctx.lineTo(7.0, 5.4);
                        ctx.lineTo(3.9, 5.4);
                        ctx.closePath();
                        ctx.fillStyle = ink;
                        ctx.fill();
                    }
                }

                Rectangle {
                    x: 8; y: 13.5
                    width: 24; height: 13
                    radius: 2.5
                    color: "transparent"
                    border.width: 1.3
                    border.color: root.batColor

                    Rectangle {
                        x: 2.0; y: 2.0
                        width: root.batCapacity > 0
                            ? Math.max(1.2, 20 * Math.min(100, root.batCapacity) / 100)
                            : 0
                        height: 9.0
                        radius: 1.2
                        color: root.batColor
                    }
                }
                Rectangle {
                    x: 32.2; y: 17.5
                    width: 2.2; height: 5
                    radius: 1
                    color: root.batColor
                }
                Text {
                    x: 35; y: 0
                    width: 20; height: 40
                    horizontalAlignment: Text.AlignRight
                    verticalAlignment: Text.AlignVCenter
                    text: root.batCapacity >= 0 ? (root.batCapacity + "%") : "--%"
                    color: root.batColor
                    font.family: root.familyBold
                    font.pixelSize: 8
                }
            }
        }

        // ------------------------------------------------------------------
        // Home page (Hermes + Settings only)
        // ------------------------------------------------------------------
        Item {
            id: homePage
            visible: root.page === "home"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                x: 10; y: 26
                width: 150; height: 102
                radius: 14
                color: hermesTouch.pressed ? "#12354D" : "#0D2638"
                border.width: 1
                border.color: root.hermesNetReady ? "#1E6B8C" : "#25384A"

                Rectangle {
                    x: 0; y: 20; width: 4; height: 62; radius: 2
                    color: root.colCyan
                }
                Rectangle {
                    x: 15; y: 13
                    width: 34; height: 34; radius: 10
                    color: "#0B3B54"
                    Text {
                        anchors.centerIn: parent
                        text: "AI"
                        color: root.colCyan
                        font.family: root.familyBold
                        font.pixelSize: 13
                    }
                }
                Rectangle {
                    x: 102; y: 16
                    width: 36; height: 16; radius: 8
                    color: root.hermesNetReady ? root.colGreenBg : "#2A2513"
                    Text {
                        anchors.centerIn: parent
                        text: root.hermesNetReady ? "就绪" : "准备中"
                        color: root.hermesNetReady ? root.colGreen : root.colAmber
                        font.family: root.familyBold
                        font.pixelSize: 7
                    }
                }
                Text {
                    x: 15; y: 54
                    text: "Hermes"
                    color: root.colText
                    font.family: root.familyBold
                    font.pixelSize: 16
                }
                Text {
                    x: 15; y: 79
                    text: "语音助手 · 按住说话"
                    color: "#8FA9BC"
                    font.family: root.familySans
                    font.pixelSize: 8
                }
                MouseArea {
                    id: hermesTouch
                    anchors.fill: parent
                    onClicked: root.openPage("hermes")
                }
            }

            Rectangle {
                x: 10; y: 144
                width: 150; height: 102
                radius: 14
                color: settingsTouch.pressed ? "#1B2434" : root.colCard
                border.width: 1
                border.color: "#263247"

                Rectangle {
                    x: 15; y: 13
                    width: 34; height: 34; radius: 10
                    color: "#17263A"
                    Text {
                        anchors.centerIn: parent
                        text: "设"
                        color: "#7FD0FF"
                        font.family: root.familyBold
                        font.pixelSize: 14
                    }
                }
                Text {
                    x: 130; y: 34
                    text: "›"
                    color: root.colMuted
                    font.family: root.familyBold
                    font.pixelSize: 18
                }
                Text {
                    x: 15; y: 54
                    text: "设置"
                    color: root.colText
                    font.family: root.familyBold
                    font.pixelSize: 16
                }
                Text {
                    x: 15; y: 79
                    width: 112
                    elide: Text.ElideRight
                    text: "工厂测试 · 开发者模式 · WiFi"
                    color: root.colMuted
                    font.family: root.familySans
                    font.pixelSize: 8
                }
                MouseArea {
                    id: settingsTouch
                    anchors.fill: parent
                    onClicked: root.openPage("settings")
                }
            }
        }

        // ------------------------------------------------------------------
        // Settings page
        // ------------------------------------------------------------------
        Item {
            id: settingsPage
            visible: root.page === "settings"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                x: 10; y: 8
                width: 150; height: 56; radius: 10
                color: factoryTouch.pressed ? root.colCardHi : root.colCard
                border.width: 1; border.color: root.colBorder
                Rectangle {
                    x: 10; y: 13; width: 30; height: 30; radius: 8
                    color: root.colCyanBg
                    Text {
                        anchors.centerIn: parent; text: "测"
                        color: root.colCyan; font.family: root.familyBold; font.pixelSize: 12
                    }
                }
                Text {
                    x: 48; y: 9; text: "工厂测试"
                    color: root.colText; font.family: root.familyBold; font.pixelSize: 11
                }
                Text {
                    x: 48; y: 29; text: "已完成 " + root.passCount + " / 9"
                    color: root.allPass ? root.colGreen : root.colMuted
                    font.family: root.familyBold; font.pixelSize: 7
                }
                Text {
                    x: 132; y: 14; text: "›"
                    color: root.colMuted; font.family: root.familyBold; font.pixelSize: 16
                }
                MouseArea {
                    id: factoryTouch
                    anchors.fill: parent
                    onClicked: root.openPage("factory")
                }
            }

            Rectangle {
                x: 10; y: 72
                width: 150; height: 56; radius: 10
                color: devTouch.pressed ? root.colCardHi : root.colCard
                border.width: 1; border.color: root.colBorder
                Rectangle {
                    x: 10; y: 13; width: 30; height: 30; radius: 8
                    color: "#2A2513"
                    Text {
                        anchors.centerIn: parent; text: "开"
                        color: root.colAmber; font.family: root.familyBold; font.pixelSize: 12
                    }
                }
                Text {
                    x: 48; y: 9; text: "开发者模式"
                    color: root.colText; font.family: root.familyBold; font.pixelSize: 11
                }
                Text {
                    x: 48; y: 29; text: "ADB 开关与 USB 调试"
                    color: root.colMuted; font.family: root.familySans; font.pixelSize: 7
                }
                Rectangle {
                    x: 101; y: 8; width: 32; height: 14; radius: 7
                    color: root.adbOn ? root.colGreenBg : root.colRedBg
                    Text {
                        anchors.centerIn: parent
                        text: root.adbOn ? "ADB 开" : "ADB 关"
                        color: root.adbOn ? root.colGreen : root.colRed
                        font.family: root.familyBold; font.pixelSize: 6
                    }
                }
                Text {
                    x: 137; y: 14; text: "›"
                    color: root.colMuted; font.family: root.familyBold; font.pixelSize: 16
                }
                MouseArea {
                    id: devTouch
                    anchors.fill: parent
                    onClicked: root.openPage("dev")
                }
            }

            Rectangle {
                x: 10; y: 136
                width: 150; height: 56; radius: 10
                color: wifiMenuTouch.pressed ? root.colCardHi : root.colCard
                border.width: 1; border.color: root.colBorder
                Rectangle {
                    x: 10; y: 13; width: 30; height: 30; radius: 8
                    color: root.colGreenBg
                    Text {
                        anchors.centerIn: parent; text: "W"
                        color: root.colGreen; font.family: root.familyBold; font.pixelSize: 12
                    }
                }
                Text {
                    x: 48; y: 9; text: "WiFi"
                    color: root.colText; font.family: root.familyBold; font.pixelSize: 11
                }
                Text {
                    x: 48; y: 29; width: 84; elide: Text.ElideRight
                    text: root.wifiConnected
                        ? (root.wifiCurrentSsid.length > 0 ? ("已连接 " + root.wifiCurrentSsid) : "已连接")
                        : "扫描 · 连接 · 管理"
                    color: root.wifiConnected ? root.colGreen : root.colMuted
                    font.family: root.familySans; font.pixelSize: 7
                }
                Rectangle {
                    x: 126; y: 11; width: 7; height: 7; radius: 3.5
                    color: root.wifiConnected ? root.colGreen : "#465064"
                }
                Text {
                    x: 137; y: 14; text: "›"
                    color: root.colMuted; font.family: root.familyBold; font.pixelSize: 16
                }
                MouseArea {
                    id: wifiMenuTouch
                    anchors.fill: parent
                    onClicked: root.openPage("wifi")
                }
            }

            Rectangle {
                x: 10; y: 200
                width: 150; height: 56; radius: 10
                color: aboutTouch.pressed ? root.colCardHi : root.colCard
                border.width: 1; border.color: root.colBorder
                Rectangle {
                    x: 10; y: 13; width: 30; height: 30; radius: 8
                    color: "#17301F"
                    Text {
                        anchors.centerIn: parent; text: "R"
                        color: "#97CE4C"; font.family: root.familyBold; font.pixelSize: 13
                    }
                }
                Text {
                    x: 48; y: 9; text: "关于"
                    color: root.colText; font.family: root.familyBold; font.pixelSize: 11
                }
                Text {
                    x: 48; y: 29; text: "致敬 Rick Sanchez"
                    color: root.colMuted; font.family: root.familySans; font.pixelSize: 7
                }
                Text {
                    x: 137; y: 14; text: "›"
                    color: root.colMuted; font.family: root.familyBold; font.pixelSize: 16
                }
                MouseArea {
                    id: aboutTouch
                    anchors.fill: parent
                    onClicked: root.openPage("about")
                }
            }
        }

        // ------------------------------------------------------------------
        // Factory test page (9 hardware test cards)
        // ------------------------------------------------------------------
        Item {
            id: factoryPage
            visible: root.page === "factory"
            x: 0; y: 40
            width: 170; height: 280

            ListModel {
                id: testModel
                ListElement { key: "keys"; title: "按键"; sub: "音量± · 电源" }
                ListElement { key: "switch"; title: "微动开关"; sub: "摄像头侧笔尖" }
                ListElement { key: "touch"; title: "触摸屏"; sub: "CST3XX 触控" }
                ListElement { key: "led"; title: "灯光"; sub: "摄像头补光灯" }
                ListElement { key: "camera"; title: "摄像头"; sub: "OV7251 预览" }
                ListElement { key: "mic"; title: "麦克风"; sub: "录音电平" }
                ListElement { key: "speaker"; title: "扬声器"; sub: "提示音" }
                ListElement { key: "bt"; title: "蓝牙"; sub: "适配器" }
                ListElement { key: "wifi"; title: "WiFi"; sub: "WiFi 管理" }
            }

            GridView {
                x: 4; y: 2
                width: 162; height: 224
                cellWidth: 54; cellHeight: 74
                interactive: false
                clip: true
                model: testModel

                delegate: Item {
                    width: 54; height: 74
                    property string st: root.stateOf(model.key)
                    Rectangle {
                        x: 2; y: 2
                        width: 50; height: 68
                        radius: 8
                        color: cardTouch.pressed ? root.colCardHi : root.itemColorFor(parent.st)
                        border.width: 1
                        border.color: parent.st === "idle" ? root.colBorder : root.colorFor(parent.st)

                        Text {
                            x: 5; y: 7
                            width: 42
                            elide: Text.ElideRight
                            text: model.title
                            color: root.colText
                            font.family: root.familyBold
                            font.pixelSize: 10
                        }
                        Text {
                            x: 5; y: 25
                            width: 42
                            elide: Text.ElideRight
                            text: model.sub
                            color: root.colMuted
                            font.family: root.familySans
                            font.pixelSize: 6
                        }
                        Row {
                            x: 5; y: 49
                            spacing: 3
                            Rectangle {
                                width: 5; height: 5; radius: 2.5
                                anchors.verticalCenter: parent.verticalCenter
                                color: root.colorFor(parent.parent.parent.st)
                            }
                            Text {
                                text: root.labelFor(parent.parent.parent.st)
                                color: root.colorFor(parent.parent.parent.st)
                                font.family: root.familyBold
                                font.pixelSize: 7
                            }
                        }
                    }
                    MouseArea {
                        id: cardTouch
                        anchors.fill: parent
                        onClicked: root.openPage(model.key)
                    }
                }
            }

            Rectangle {
                x: 6; y: 230
                width: 112; height: 46
                radius: 8
                color: "#0D1118"
                border.width: 1
                border.color: root.allPass ? root.colGreen : root.colBorder

                Text {
                    x: 8; y: 4
                    text: "已完成 " + root.passCount + " / 9"
                    color: root.colText
                    font.family: root.familyBold
                    font.pixelSize: 9
                }
                Text {
                    x: 8; y: 19
                    text: root.allPass ? "全部通过 ✓" : "请逐项检测"
                    color: root.allPass ? root.colGreen : root.colMuted
                    font.family: root.familyBold
                    font.pixelSize: 8
                }
                Rectangle {
                    x: 8; y: 34
                    width: 96; height: 6
                    radius: 3
                    color: "#1E2633"
                    Rectangle {
                        width: 96 * root.passCount / 9
                        height: 6
                        radius: 3
                        color: root.allPass ? root.colGreen : root.colCyan
                    }
                }
            }

            Rectangle {
                x: 122; y: 230
                width: 42; height: 46
                radius: 8
                color: shutdownTouch.pressed ? "#4A1E24" : "#2A1418"
                border.width: 1
                border.color: root.colRed
                Text {
                    anchors.centerIn: parent
                    text: "关机"
                    color: root.colRed
                    font.family: root.familyBold
                    font.pixelSize: 12
                }
                MouseArea {
                    id: shutdownTouch
                    anchors.fill: parent
                    onClicked: {
                        root.powerConfirm = true;
                        root.powerMsg = "";
                    }
                }
            }
        }

        // ------------------------------------------------------------------
        // Developer mode page (ADB switch)
        // ------------------------------------------------------------------
        Item {
            id: devPage
            visible: root.page === "dev"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                x: 10; y: 12
                width: 150; height: 88
                radius: 10
                color: adbTouch.pressed ? root.colCardHi : (root.adbOn ? root.colGreenBg : root.colCard)
                border.width: 1
                border.color: root.adbOn ? root.colGreen : root.colBorder

                Text {
                    x: 12; y: 12
                    text: "ADB 调试"
                    color: root.colText
                    font.family: root.familyBold
                    font.pixelSize: 12
                }
                Text {
                    x: 12; y: 34
                    text: root.adbBusy ? "正在切换..." : (root.adbOn ? "已开启" : "已关闭")
                    color: root.adbBusy ? root.colAmber : (root.adbOn ? root.colGreen : root.colMuted)
                    font.family: root.familyBold
                    font.pixelSize: 9
                }
                Text {
                    x: 12; y: 56
                    text: "点击卡片切换 USB 调试"
                    color: root.colMuted
                    font.family: root.familySans
                    font.pixelSize: 7
                }
                Rectangle {
                    x: 100; y: 16
                    width: 38; height: 22; radius: 11
                    color: root.adbOn ? root.colGreen : "#2A3344"
                    border.width: 1
                    border.color: root.adbOn ? root.colGreen : "#3A465A"
                    Rectangle {
                        x: root.adbOn ? 18 : 3
                        y: 3
                        width: 16; height: 16; radius: 8
                        color: root.adbOn ? "#06140E" : "#9AA7BA"
                    }
                }
                MouseArea {
                    id: adbTouch
                    anchors.fill: parent
                    onClicked: root.toggleAdb()
                }
            }

            Rectangle {
                x: 10; y: 112
                width: 150; height: 82
                radius: 10
                color: "#0D1118"
                border.width: 1
                border.color: root.colBorder
                Text {
                    x: 12; y: 10
                    text: "说明"
                    color: root.colMuted
                    font.family: root.familyBold
                    font.pixelSize: 8
                }
                Text {
                    x: 12; y: 27
                    width: 126
                    wrapMode: Text.WordWrap
                    lineHeight: 1.25
                    text: "关闭 ADB 后，电脑将无法通过 USB 连接本机。\n\n重新打开 ADB，或重启设备后即可恢复。"
                    color: root.colMuted
                    font.family: root.familySans
                    font.pixelSize: 8
                }
            }
        }

        // ------------------------------------------------------------------
        // About / tribute page (local video + Rick C-137 tribute)
        // ------------------------------------------------------------------
        Item {
            id: aboutPage
            visible: root.page === "about"
            x: 0; y: 40
            width: 170; height: 280

            Text {
                x: 0; y: 100
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "Rick C-137"
                color: "#97CE4C"
                font.family: root.familyBold
                font.pixelSize: 15
            }
            Text {
                x: 0; y: 123
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "Rick Sanchez · 维度 C-137"
                color: "#A9C7A0"
                font.family: root.familySans
                font.pixelSize: 8
            }

            Rectangle {
                x: 10; y: 146
                width: 150; height: 98
                radius: 10
                color: root.colCard
                border.width: 1; border.color: root.colBorder
                Text {
                    x: 0; y: 12
                    width: 150
                    horizontalAlignment: Text.AlignHCenter
                    text: "“Wubba Lubba Dub Dub!”"
                    color: root.colText
                    font.family: root.familyBold
                    font.pixelSize: 9
                }
                Text {
                    x: 0; y: 35
                    width: 150
                    horizontalAlignment: Text.AlignHCenter
                    lineHeight: 1.25
                    text: "致敬《Rick and Morty》\nRick Sanchez · 维度 C-137\n来自 C-137 的天才科学家"
                    color: root.colMuted
                    font.family: root.familySans
                    font.pixelSize: 7
                }
                Text {
                    x: 0; y: 75
                    width: 150
                    horizontalAlignment: Text.AlignHCenter
                    text: "Get Schwifty!"
                    color: "#97CE4C"
                    font.family: root.familyBold
                    font.pixelSize: 8
                }
            }
        }

        // ------------------------------------------------------------------
        // Keys page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "keys"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                x: 8; y: 8
                width: 154; height: 62
                radius: 10
                color: root.kUpDown ? root.colGreenBg : root.colCard
                border.width: 1
                border.color: (root.kUpSeenDown && root.kUpSeenUp) ? root.colGreen : (root.kUpDown ? root.colGreen : root.colBorder)
                Text { x: 12; y: 10; text: "音量 +"; color: root.colText; font.family: root.familyBold; font.pixelSize: 12 }
                Text {
                    x: 12; y: 32
                    text: root.kUpDown ? "已按下" : ((root.kUpSeenDown && root.kUpSeenUp) ? "按下 + 松开 已通过" : (root.kUpSeenDown ? "请松开按键" : "请按一下"))
                    color: root.kUpDown ? root.colGreen : root.colMuted
                    font.family: root.familySans; font.pixelSize: 8
                }
                Rectangle {
                    x: 112; y: 18; width: 32; height: 26; radius: 6
                    color: root.kUpDown ? root.colGreen : "#1E2633"
                    Text { anchors.centerIn: parent; text: "＋"; color: root.kUpDown ? "#06140E" : root.colMuted; font.family: root.familyBold; font.pixelSize: 14 }
                }
            }

            Rectangle {
                x: 8; y: 76
                width: 154; height: 62
                radius: 10
                color: root.kDownDown ? root.colGreenBg : root.colCard
                border.width: 1
                border.color: (root.kDownSeenDown && root.kDownSeenUp) ? root.colGreen : (root.kDownDown ? root.colGreen : root.colBorder)
                Text { x: 12; y: 10; text: "音量 -"; color: root.colText; font.family: root.familyBold; font.pixelSize: 12 }
                Text {
                    x: 12; y: 32
                    text: root.kDownDown ? "已按下" : ((root.kDownSeenDown && root.kDownSeenUp) ? "按下 + 松开 已通过" : (root.kDownSeenDown ? "请松开按键" : "请按一下"))
                    color: root.kDownDown ? root.colGreen : root.colMuted
                    font.family: root.familySans; font.pixelSize: 8
                }
                Rectangle {
                    x: 112; y: 18; width: 32; height: 26; radius: 6
                    color: root.kDownDown ? root.colGreen : "#1E2633"
                    Text { anchors.centerIn: parent; text: "－"; color: root.kDownDown ? "#06140E" : root.colMuted; font.family: root.familyBold; font.pixelSize: 14 }
                }
            }

            Rectangle {
                x: 8; y: 144
                width: 154; height: 62
                radius: 10
                color: root.kPwrDown ? root.colGreenBg : root.colCard
                border.width: 1
                border.color: (root.kPwrSeenDown && root.kPwrSeenUp) ? root.colGreen : (root.kPwrDown ? root.colGreen : root.colBorder)
                Text { x: 12; y: 10; text: "电源键"; color: root.colText; font.family: root.familyBold; font.pixelSize: 12 }
                Text {
                    x: 12; y: 32
                    text: root.kPwrDown ? "已按下" : ((root.kPwrSeenDown && root.kPwrSeenUp) ? "按下 + 松开 已通过" : (root.kPwrSeenDown ? "请松开按键" : "请短按一下"))
                    color: root.kPwrDown ? root.colGreen : root.colMuted
                    font.family: root.familySans; font.pixelSize: 8
                }
                Rectangle {
                    x: 112; y: 18; width: 32; height: 26; radius: 6
                    color: root.kPwrDown ? root.colGreen : "#1E2633"
                    Text { anchors.centerIn: parent; text: "PWR"; color: root.kPwrDown ? "#06140E" : root.colMuted; font.family: root.familyBold; font.pixelSize: 13 }
                }
            }

            Text {
                x: 0; y: 214
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "三个按键均需按下并松开"
                color: root.colMuted
                font.family: root.familySans; font.pixelSize: 8
            }

            Rectangle {
                x: 35; y: 238
                width: 100; height: 28
                radius: 8
                color: resetKeyTouch.pressed ? "#263042" : root.colCardHi
                border.width: 1; border.color: root.colBorder
                Text { anchors.centerIn: parent; text: "重新测试"; color: root.colText; font.family: root.familyBold; font.pixelSize: 9 }
                MouseArea { id: resetKeyTouch; anchors.fill: parent; onClicked: root.resetKeysTest() }
            }
        }

        // ------------------------------------------------------------------
        // Microswitch page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "switch"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                x: 35; y: 30
                width: 100; height: 100
                radius: 50
                color: root.swDown ? root.colGreenBg : root.colCard
                border.width: 3
                border.color: root.swDown ? root.colGreen : (root.swSeenDown && root.swSeenUp ? root.colGreen : root.colBorder)
                Text {
                    anchors.centerIn: parent
                    text: root.swDown ? "按下" : "松开"
                    color: root.swDown ? root.colGreen : root.colText
                    font.family: root.familyBold
                    font.pixelSize: 18
                }
            }
            Text {
                x: 0; y: 142
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "摄像头侧微动开关（笔尖）"
                color: root.colText
                font.family: root.familyBold
                font.pixelSize: 10
            }
            Text {
                x: 0; y: 160
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: root.swSeenDown && root.swSeenUp ? "按下 + 松开 已通过 ✓" : (root.swSeenDown ? "已检测到按下，请松开" : "请按压笔尖微动开关")
                color: (root.swSeenDown && root.swSeenUp) ? root.colGreen : root.colMuted
                font.family: root.familySans
                font.pixelSize: 9
            }
            Rectangle {
                x: 35; y: 194
                width: 100; height: 28
                radius: 8
                color: resetSwTouch.pressed ? "#263042" : root.colCardHi
                border.width: 1; border.color: root.colBorder
                Text { anchors.centerIn: parent; text: "重新测试"; color: root.colText; font.family: root.familyBold; font.pixelSize: 9 }
                MouseArea { id: resetSwTouch; anchors.fill: parent; onClicked: root.resetSwitchTest() }
            }
        }

        // ------------------------------------------------------------------
        // Touchscreen page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "touch"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                id: touchPad
                x: 8; y: 6
                width: 154; height: 252
                radius: 10
                color: "#0C1118"
                border.width: 1
                border.color: root.touchState === "pass" ? root.colGreen : root.colBorder
                clip: true

                Repeater {
                    model: touchTrail
                    Rectangle {
                        x: px - 3; y: py - 3
                        width: 6; height: 6; radius: 3
                        color: root.colCyan
                        opacity: 0.75
                    }
                }

                Rectangle {
                    visible: root.touchX >= 0
                    x: root.touchX - 10; y: root.touchY - 10
                    width: 20; height: 20; radius: 10
                    color: "transparent"
                    border.width: 2
                    border.color: root.colCyan
                }

                Text {
                    anchors.centerIn: parent
                    visible: root.touchX < 0
                    text: "请在屏幕任意位置滑动/点击"
                    color: root.colMuted
                    font.family: root.familySans
                    font.pixelSize: 9
                }

                MouseArea {
                    id: touchArea
                    anchors.fill: parent
                    onPressed: {
                        root.touchX = touchArea.mouseX;
                        root.touchY = touchArea.mouseY;
                        root.lastTouchX = root.touchX;
                        root.lastTouchY = root.touchY;
                        root.touchState = "pass";
                        root.addTouch(root.touchX, root.touchY);
                    }
                    onPositionChanged: {
                        if (pressed) {
                            root.touchX = touchArea.mouseX;
                            root.touchY = touchArea.mouseY;
                            if (Math.abs(root.touchX - root.lastTouchX) >= 3 || Math.abs(root.touchY - root.lastTouchY) >= 3) {
                                root.lastTouchX = root.touchX;
                                root.lastTouchY = root.touchY;
                                root.addTouch(root.touchX, root.touchY);
                            }
                        }
                    }
                }
            }

            Row {
                x: 10; y: 264
                spacing: 6
                Text {
                    text: root.touchState === "pass" ? "触摸正常 ✓" : "等待触摸..."
                    color: root.touchState === "pass" ? root.colGreen : root.colMuted
                    font.family: root.familyBold
                    font.pixelSize: 9
                }
                Text {
                    visible: root.touchX >= 0
                    text: "x=" + Math.round(root.touchX) + " y=" + Math.round(root.touchY)
                    color: root.colCyan
                    font.family: root.familySans
                    font.pixelSize: 9
                }
            }
        }

        // ------------------------------------------------------------------
        // LED page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "led"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                x: 30; y: 22
                width: 110; height: 110
                radius: 55
                color: root.ledBrightness > 0 ? "#3A2A12" : root.colCard
                border.width: 3
                border.color: root.ledBrightness > 0 ? root.colAmber : root.colBorder
                Text {
                    anchors.centerIn: parent
                    text: root.ledBrightness > 0 ? "● 亮" : "○ 灭"
                    color: root.ledBrightness > 0 ? root.colAmber : root.colMuted
                    font.family: root.familyBold
                    font.pixelSize: 20
                }
            }
            Text {
                x: 0; y: 142
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "摄像头侧补光灯"
                color: root.colText
                font.family: root.familyBold
                font.pixelSize: 10
            }
            Text {
                x: 0; y: 158
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "当前亮度 " + root.ledBrightness + " / 255"
                color: root.colMuted
                font.family: root.familySans
                font.pixelSize: 9
            }

            Rectangle {
                x: 35; y: 180
                width: 100; height: 32
                radius: 8
                color: ledToggleTouch.pressed ? "#3D3018" : (root.ledBrightness > 0 ? "#3A2A12" : root.colCardHi)
                border.width: 1
                border.color: root.ledBrightness > 0 ? root.colAmber : root.colBorder
                Text {
                    anchors.centerIn: parent
                    text: root.ledBrightness > 0 ? "关闭灯光" : "点亮灯光"
                    color: root.colText
                    font.family: root.familyBold
                    font.pixelSize: 10
                }
                MouseArea {
                    id: ledToggleTouch
                    anchors.fill: parent
                    onClicked: root.wsSend({"type": "led", "brightness": root.ledBrightness > 0 ? 0 : 255})
                }
            }

            Rectangle {
                visible: root.ledBrightness > 0
                x: 35; y: 218
                width: 100; height: 30
                radius: 8
                color: root.ledState === "pass" ? root.colGreenBg : "#1B523E"
                border.width: 1; border.color: root.colGreen
                Text { anchors.centerIn: parent; text: root.ledState === "pass" ? "灯光已确认 ✓" : "确认灯光正常"; color: root.colGreen; font.family: root.familyBold; font.pixelSize: 9 }
                MouseArea { anchors.fill: parent; onClicked: root.ledState = "pass" }
            }

            Rectangle {
                x: 35; y: 256
                width: 100; height: 24
                radius: 6
                color: ledResetTouch.pressed ? "#263042" : root.colCardHi
                border.width: 1; border.color: root.colBorder
                Text { anchors.centerIn: parent; text: "重置"; color: root.colMuted; font.family: root.familySans; font.pixelSize: 8 }
                MouseArea { id: ledResetTouch; anchors.fill: parent; onClicked: root.ledState = "idle" }
            }
        }

        // ------------------------------------------------------------------
        // Camera page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "camera"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                x: 9; y: 6
                width: 152; height: 114
                radius: 8
                color: "#0B0F16"
                border.width: 1
                border.color: root.camState === "pass" ? root.colGreen : (root.camState === "fail" ? root.colRed : root.colBorder)
                clip: true

                Image {
                    id: camImg
                    anchors.fill: parent
                    anchors.margins: 2
                    cache: false
                    smooth: true
                    fillMode: Image.PreserveAspectFit
                    source: ""
                }

                Text {
                    anchors.centerIn: parent
                    visible: camImg.status !== Image.Ready
                    text: root.camErr.length > 0 ? "摄像头打开失败" : "等待画面..."
                    color: root.camErr.length > 0 ? root.colRed : root.colMuted
                    font.family: root.familySans
                    font.pixelSize: 9
                }
            }

            Text {
                x: 10; y: 126
                text: root.camState === "pass" ? "画面正常 ✓" : (root.camState === "fail" ? "摄像头异常" : "正在采集...")
                color: root.camState === "pass" ? root.colGreen : (root.camState === "fail" ? root.colRed : root.colAmber)
                font.family: root.familyBold
                font.pixelSize: 10
            }
            Text {
                x: 10; y: 143
                text: "源 " + root.camCapW + "×" + root.camCapH + " · " + root.camFps.toFixed(1) + " fps"
                color: root.colMuted
                font.family: root.familySans
                font.pixelSize: 8
            }
            Text {
                x: 10; y: 157
                text: "帧 " + root.camFrames + " · 亮度 " + root.camMean + (root.camErr.length > 0 ? " · " + root.camErr : "")
                color: root.colMuted
                font.family: root.familySans
                font.pixelSize: 8
            }

            Rectangle {
                x: 10; y: 182
                width: 70; height: 30
                radius: 8
                color: camRetryTouch.pressed ? "#263042" : root.colCardHi
                border.width: 1; border.color: root.colBorder
                Text { anchors.centerIn: parent; text: "重新检测"; color: root.colText; font.family: root.familyBold; font.pixelSize: 9 }
                MouseArea {
                    id: camRetryTouch
                    anchors.fill: parent
                    onClicked: {
                        root.wsSend({"type": "camera_stop"});
                        root.camState = "pending";
                        root.camFrames = 0;
                        root.camErr = "";
                        root.wsSend({"type": "camera_start"});
                    }
                }
            }
            Rectangle {
                x: 90; y: 182
                width: 70; height: 30
                radius: 8
                color: camLedTouch.pressed ? "#3D3018" : (root.ledBrightness > 0 ? "#3A2A12" : root.colCardHi)
                border.width: 1; border.color: root.ledBrightness > 0 ? root.colAmber : root.colBorder
                Text { anchors.centerIn: parent; text: root.ledBrightness > 0 ? "补光 开" : "补光 关"; color: root.ledBrightness > 0 ? root.colAmber : root.colText; font.family: root.familyBold; font.pixelSize: 9 }
                MouseArea {
                    id: camLedTouch
                    anchors.fill: parent
                    onClicked: root.wsSend({"type": "led", "brightness": root.ledBrightness > 0 ? 0 : 255})
                }
            }
        }

        Timer {
            interval: 250
            running: root.page === "camera"
            repeat: true
            onTriggered: {
                root.camToggle = !root.camToggle;
                camImg.source = "file:///tmp/factorytest_cam_" + (root.camToggle ? "a" : "b") + ".bmp";
            }
        }

        // ------------------------------------------------------------------
        // Microphone page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "mic"
            x: 0; y: 40
            width: 170; height: 280

            Text {
                x: 0; y: 18
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: root.micState === "pass" ? "检测到声音 ✓" : "请对着麦克风说话或拍手"
                color: root.micState === "pass" ? root.colGreen : root.colText
                font.family: root.familyBold
                font.pixelSize: 11
            }

            Rectangle {
                x: 17; y: 52
                width: 136; height: 22
                radius: 11
                color: "#18202C"
                border.width: 1
                border.color: root.colBorder

                Rectangle {
                    x: 2; y: 2
                    width: Math.max(2, (136 - 4) * root.micLevel)
                    height: 18
                    radius: 9
                    color: root.micState === "pass" ? root.colGreen : root.colCyan
                }
            }

            Text {
                x: 0; y: 82
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "RMS " + Math.round(root.micRms) + " · 电平 " + Math.round(root.micLevel * 100) + "%"
                color: root.colMuted
                font.family: root.familySans
                font.pixelSize: 9
            }
            Text {
                x: 0; y: 100
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: root.micRunning ? "麦克风采集中" : "麦克风已停止"
                color: root.micRunning ? root.colCyan : root.colMuted
                font.family: root.familySans
                font.pixelSize: 8
            }

            Rectangle {
                x: 35; y: 132
                width: 100; height: 32
                radius: 8
                color: micPlayTouch.pressed ? "#0D2A38" : root.colCyanBg
                border.width: 1; border.color: root.colCyan
                Text { anchors.centerIn: parent; text: "录制回放"; color: root.colCyan; font.family: root.familyBold; font.pixelSize: 10 }
                MouseArea {
                    id: micPlayTouch
                    anchors.fill: parent
                    onClicked: {
                        root.audioMsg = "准备回放最近录音...";
                        root.wsSend({"type": "mic_playback"});
                    }
                }
            }
            Rectangle {
                x: 35; y: 172
                width: 100; height: 28
                radius: 8
                color: micResetTouch.pressed ? "#263042" : root.colCardHi
                border.width: 1; border.color: root.colBorder
                Text { anchors.centerIn: parent; text: "重新测试"; color: root.colText; font.family: root.familyBold; font.pixelSize: 9 }
                MouseArea { id: micResetTouch; anchors.fill: parent; onClicked: root.resetMicTest() }
            }

            Text {
                x: 10; y: 210
                width: 150
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: root.audioMsg
                color: root.colAmber
                font.family: root.familySans
                font.pixelSize: 8
            }
        }

        // ------------------------------------------------------------------
        // Speaker page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "speaker"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                x: 35; y: 24
                width: 100; height: 100
                radius: 50
                color: root.speakerPlaying ? root.colCyanBg : root.colCard
                border.width: 3
                border.color: root.speakerPlaying ? root.colCyan : root.colBorder
                Text {
                    anchors.centerIn: parent
                    text: root.speakerPlaying ? "♪ 播放中" : "♪"
                    color: root.speakerPlaying ? root.colCyan : root.colMuted
                    font.family: root.familyBold
                    font.pixelSize: 16
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: root.wsSend({"type": "speaker_test"})
                }
            }
            Text {
                x: 0; y: 132
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: root.audioMsg.length > 0 ? root.audioMsg : "点击喇叭图标播放测试音"
                color: root.speakerPlaying ? root.colCyan : root.colMuted
                font.family: root.familySans
                font.pixelSize: 9
            }

            Rectangle {
                x: 35; y: 156
                width: 100; height: 32
                radius: 8
                color: spkPlayTouch.pressed ? "#0D2A38" : root.colCyanBg
                border.width: 1; border.color: root.colCyan
                Text { anchors.centerIn: parent; text: "播放测试音"; color: root.colCyan; font.family: root.familyBold; font.pixelSize: 10 }
                MouseArea {
                    id: spkPlayTouch
                    anchors.fill: parent
                    onClicked: {
                        root.spkState = "pending";
                        root.audioMsg = "";
                        root.wsSend({"type": "speaker_test"});
                    }
                }
            }

            Rectangle {
                x: 35; y: 196
                width: 100; height: 30
                radius: 8
                color: spkOkTouch.pressed ? "#1B523E" : root.colGreenBg
                border.width: 1; border.color: root.colGreen
                Text { anchors.centerIn: parent; text: root.spkState === "pass" ? "声音正常 ✓" : "确认声音正常"; color: root.colGreen; font.family: root.familyBold; font.pixelSize: 9 }
                MouseArea {
                    id: spkOkTouch
                    anchors.fill: parent
                    onClicked: root.spkState = "pass";
                }
            }
        }

        // ------------------------------------------------------------------
        // Bluetooth page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "bt"
            x: 0; y: 40
            width: 170; height: 280

            Text {
                x: 0; y: 12
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: root.btState === "pass" ? "蓝牙正常 ✓" : (root.btState === "fail" ? "蓝牙异常" : "蓝牙适配器")
                color: root.btState === "pass" ? root.colGreen : (root.btState === "fail" ? root.colRed : root.colAmber)
                font.family: root.familyBold
                font.pixelSize: 12
            }
            Text {
                x: 8; y: 36
                width: 154
                horizontalAlignment: Text.AlignHCenter
                text: "BD_ADDR: " + (root.btAddr.length > 0 ? root.btAddr : "--")
                color: root.colCyan
                font.family: root.familySans
                font.pixelSize: 9
            }
            Text {
                x: 8; y: 54
                width: 154
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: root.btState === "pass"
                    ? ("UP · 可被搜索 · " + root.btName)
                    : (root.btMsg.length > 0 ? root.btMsg : "正在初始化蓝牙...")
                color: root.btState === "pass" ? root.colGreen : root.colMuted
                font.family: root.familySans
                font.pixelSize: 8
            }

            Rectangle {
                x: 35; y: 90
                width: 100; height: 32
                radius: 8
                color: btScanTouch.pressed ? "#0D2A38" : root.colCyanBg
                border.width: 1; border.color: root.colCyan
                Text {
                    anchors.centerIn: parent
                    text: root.btScanning ? "扫描中..." : "扫描附近设备"
                    color: root.colCyan
                    font.family: root.familyBold
                    font.pixelSize: 9
                }
                MouseArea {
                    id: btScanTouch
                    anchors.fill: parent
                    onClicked: {
                        if (root.btReady) {
                            root.btScanning = true;
                            root.btMsg = "正在扫描附近设备...";
                            root.wsSend({"type": "bt_scan"});
                        } else {
                            root.btState = "pending";
                            root.btMsg = "正在初始化蓝牙...";
                            root.wsSend({"type": "bt_start"});
                        }
                    }
                }
            }

            Text {
                x: 8; y: 134
                width: 154
                horizontalAlignment: Text.AlignHCenter
                text: root.btMsg
                color: root.colMuted
                font.family: root.familySans
                font.pixelSize: 8
            }

            Column {
                x: 12; y: 154
                width: 146
                spacing: 4
                Repeater {
                    model: root.btDevices.slice(0, 4)
                    Text {
                        width: 146
                        elide: Text.ElideRight
                        text: (modelData.name ? modelData.name : "未知设备") + "  " + (modelData.mac ? modelData.mac : "")
                        color: root.colText
                        font.family: root.familySans
                        font.pixelSize: 7
                    }
                }
            }
        }

        // ------------------------------------------------------------------
        // WiFi management page (scan, saved/other networks, password connect)
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "wifi"
            x: 0; y: 40
            width: 170; height: 280

            Rectangle {
                x: 6; y: 4
                width: 158; height: 44
                radius: 8
                color: "#0F1722"
                border.width: 1
                border.color: root.wifiConnected ? "#1E5A46" : "#1D2C3E"

                Rectangle {
                    x: 8; y: 11
                    width: 7; height: 7; radius: 3.5
                    color: root.wifiConnected ? root.colGreen : root.colMuted
                }
                Text {
                    x: 20; y: 6
                    width: 90; height: 15
                    elide: Text.ElideRight
                    text: root.wifiConnected
                          ? ("已连接 " + (root.wifiCurrentSsid.length > 0 ? root.wifiCurrentSsid : "WiFi"))
                          : "WiFi 未连接"
                    color: root.wifiConnected ? root.colGreen : root.colText
                    font.family: root.familyBold
                    font.pixelSize: 9
                }
                Text {
                    x: 8; y: 24
                    width: 100; height: 13
                    elide: Text.ElideRight
                    text: root.wifiConnected && root.wifiIp.length > 0
                          ? ("IP " + root.wifiIp)
                          : (root.wifiConnectState === "connecting"
                             ? ("正在连接 " + root.wifiConnectSsid + "...")
                             : (root.wifiScanning ? "正在扫描附近网络..." : root.wifiMsg))
                    color: root.wifiConnected ? root.colMuted : root.colAmber
                    font.family: root.familySans
                    font.pixelSize: 7
                }
                Rectangle {
                    x: 114; y: 8
                    width: 38; height: 28
                    radius: 6
                    color: wifiRefreshTouch.pressed ? "#0D2A38" : root.colCyanBg
                    border.width: 1
                    border.color: root.colCyan
                    Text {
                        anchors.centerIn: parent
                        text: root.wifiScanning ? "扫描中" : "刷新"
                        color: root.colCyan
                        font.family: root.familyBold
                        font.pixelSize: 8
                    }
                    MouseArea {
                        id: wifiRefreshTouch
                        anchors.fill: parent
                        onClicked: root.wifiRefresh()
                    }
                }
            }

            Text {
                x: 8; y: 53
                width: 154; height: 14
                elide: Text.ElideRight
                text: {
                    if (root.wifiConnectState === "connecting")
                        return "正在连接 " + root.wifiConnectSsid + "...";
                    if (root.wifiConnectState === "fail" && root.wifiConnectMsg.length > 0)
                        return root.wifiConnectMsg;
                    if (root.wifiConnectState === "ok" && root.wifiConnectMsg.length > 0)
                        return root.wifiConnectMsg;
                    if (root.wifiScanning) return "正在扫描...";
                    if (root.wifiConnectState !== "connecting" && root.wifiMsg.length > 0)
                        return root.wifiMsg;
                    return "";
                }
                color: {
                    if (root.wifiConnectState === "fail") return root.colRed;
                    if (root.wifiConnectState === "ok") return root.colGreen;
                    if (root.wifiConnectState === "connecting") return root.colAmber;
                    return root.colMuted;
                }
                font.family: root.familySans
                font.pixelSize: 8
            }

            Flickable {
                x: 0; y: 70
                width: 170; height: 208
                contentWidth: width
                contentHeight: wifiListCol.height + 10
                clip: true
                flickableDirection: Flickable.VerticalFlick
                boundsBehavior: Flickable.StopAtBounds

                Column {
                    id: wifiListCol
                    x: 6; y: 0
                    width: 158
                    spacing: 4

                    Text {
                        visible: root.wifiSavedNets.length > 0
                        width: parent.width; height: 14
                        text: "我的网络"
                        color: root.colMuted
                        font.family: root.familyBold
                        font.pixelSize: 8
                    }
                    Repeater {
                        model: root.wifiSavedNets
                        delegate: Rectangle {
                            width: 158; height: 40
                            radius: 6
                            color: modelData.connected ? "#10231D" : "#11161F"
                            border.width: 1
                            border.color: modelData.connected ? "#1E5A46" : "#1F2A3B"
                            Row {
                                x: 5; y: 13
                                spacing: 2
                                Rectangle { width: 3; height: 5; radius: 1; color: root.wifiBars(modelData.signal) >= 1 ? root.colCyan : "#2A3546"; anchors.bottom: parent.bottom }
                                Rectangle { width: 3; height: 8; radius: 1; color: root.wifiBars(modelData.signal) >= 2 ? root.colCyan : "#2A3546"; anchors.bottom: parent.bottom }
                                Rectangle { width: 3; height: 11; radius: 1; color: root.wifiBars(modelData.signal) >= 3 ? root.colCyan : "#2A3546"; anchors.bottom: parent.bottom }
                                Rectangle { width: 3; height: 14; radius: 1; color: root.wifiBars(modelData.signal) >= 4 ? root.colCyan : "#2A3546"; anchors.bottom: parent.bottom }
                            }
                            Text {
                                x: 23; y: 12
                                width: 64; height: 16
                                elide: Text.ElideRight
                                text: modelData.ssid ? modelData.ssid : "(隐藏网络)"
                                color: modelData.connected ? root.colGreen : root.colText
                                font.family: root.familySans
                                font.pixelSize: 9
                            }
                            Rectangle {
                                x: 89; y: 7
                                width: 31; height: 26
                                radius: 5
                                color: wifiSavedConnBtn.pressed ? "#0D2A38" : (modelData.connected ? "#173A30" : root.colCyanBg)
                                border.width: 1
                                border.color: modelData.connected ? root.colGreen : root.colCyan
                                Text {
                                    anchors.centerIn: parent
                                    text: modelData.connected ? "断开" : "连接"
                                    color: modelData.connected ? root.colGreen : root.colCyan
                                    font.family: root.familySans
                                    font.pixelSize: 7
                                }
                                MouseArea {
                                    id: wifiSavedConnBtn
                                    anchors.fill: parent
                                    onClicked: {
                                        if (modelData.connected) root.wifiDisconnectNet();
                                        else root.wifiConnectNet(modelData);
                                    }
                                }
                            }
                            Rectangle {
                                x: 123; y: 7
                                width: 30; height: 26
                                radius: 5
                                color: wifiSavedForgetBtn.pressed ? "#382026" : "#1E1820"
                                border.width: 1
                                border.color: "#4A2A33"
                                Text {
                                    anchors.centerIn: parent
                                    text: "忘记"
                                    color: "#D98A96"
                                    font.family: root.familySans
                                    font.pixelSize: 7
                                }
                                MouseArea {
                                    id: wifiSavedForgetBtn
                                    anchors.fill: parent
                                    onClicked: root.wifiForgetNet(modelData)
                                }
                            }
                            MouseArea {
                                x: 0; y: 0
                                width: 88; height: 40
                                onClicked: root.wifiSelectNet(modelData)
                            }
                        }
                    }

                    Text {
                        visible: root.wifiOtherNets.length > 0
                        width: parent.width; height: 14
                        text: "其他网络"
                        color: root.colMuted
                        font.family: root.familyBold
                        font.pixelSize: 8
                    }
                    Repeater {
                        model: root.wifiOtherNets
                        delegate: Rectangle {
                            width: 158; height: 36
                            radius: 6
                            color: "#11161F"
                            border.width: 1
                            border.color: (root.wifiConnectState === "connecting" && root.wifiConnectSsid === modelData.ssid) ? root.colAmber : "#1F2A3B"
                            Row {
                                x: 6; y: 9
                                spacing: 2
                                Rectangle { width: 3; height: 5; radius: 1; color: root.wifiBars(modelData.signal) >= 1 ? root.colCyan : "#2A3546"; anchors.bottom: parent.bottom }
                                Rectangle { width: 3; height: 8; radius: 1; color: root.wifiBars(modelData.signal) >= 2 ? root.colCyan : "#2A3546"; anchors.bottom: parent.bottom }
                                Rectangle { width: 3; height: 11; radius: 1; color: root.wifiBars(modelData.signal) >= 3 ? root.colCyan : "#2A3546"; anchors.bottom: parent.bottom }
                                Rectangle { width: 3; height: 14; radius: 1; color: root.wifiBars(modelData.signal) >= 4 ? root.colCyan : "#2A3546"; anchors.bottom: parent.bottom }
                            }
                            Text {
                                x: 26; y: 10
                                width: 94; height: 16
                                elide: Text.ElideRight
                                text: modelData.ssid ? modelData.ssid : "(隐藏网络)"
                                color: root.colText
                                font.family: root.familySans
                                font.pixelSize: 9
                            }
                            Text {
                                x: 122; y: 11
                                width: 30; height: 14
                                horizontalAlignment: Text.AlignRight
                                text: modelData.secure ? "加密" : "开放"
                                color: modelData.secure ? root.colAmber : root.colGreen
                                font.family: root.familySans
                                font.pixelSize: 7
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: root.wifiSelectNet(modelData)
                            }
                        }
                    }

                    Text {
                        visible: !root.wifiScanning && root.wifiSavedNets.length === 0 && root.wifiOtherNets.length === 0
                        width: parent.width; height: 40
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        text: root.wifiState === "fail" ? "扫描失败，点击右上角刷新" : "未发现 WiFi 网络"
                        color: root.colMuted
                        font.family: root.familySans
                        font.pixelSize: 8
                    }
                }
            }
        }

        // ------------------------------------------------------------------
        // WiFi password input overlay (with built-in soft keyboard)
        // ------------------------------------------------------------------
        Rectangle {
            id: wifiPassOverlay
            visible: root.wifiPassOpen
            x: 0; y: 0
            width: 170; height: 320
            z: 200
            color: root.colBg

            Rectangle {
                x: 0; y: 0
                width: 170; height: 34
                color: "#000000"
                Rectangle { x: 0; y: 33; width: 170; height: 1; color: "#1A2333" }
                Rectangle {
                    x: 6; y: 6
                    width: 40; height: 22
                    radius: 5
                    color: wifiPassCancel.pressed ? "#182334" : "#11161F"
                    Text {
                        anchors.centerIn: parent
                        text: "取消"
                        color: root.colMuted
                        font.family: root.familySans
                        font.pixelSize: 9
                    }
                    MouseArea {
                        id: wifiPassCancel
                        anchors.fill: parent
                        onClicked: {
                            if (root.wifiConnectState !== "connecting")
                                root.wifiPassOpen = false;
                        }
                    }
                }
                Text {
                    x: 50; y: 9
                    width: 114; height: 16
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignRight
                    text: root.wifiPassSsid
                    color: root.colCyan
                    font.family: root.familyBold
                    font.pixelSize: 9
                }
            }

            Rectangle {
                x: 8; y: 40
                width: 154; height: 30
                radius: 6
                color: "#11161F"
                border.width: 1
                border.color: root.wifiPassError.length > 0 ? root.colRed : "#2B5F7A"
                Text {
                    x: 8; y: 7
                    width: 138; height: 16
                    elide: Text.ElideRight
                    text: root.wifiPassText.length > 0 ? root.wifiPassText : "输入 WiFi 密码"
                    color: root.wifiPassText.length > 0 ? root.colText : root.colMuted
                    font.family: root.familySans
                    font.pixelSize: 11
                }
            }

            Text {
                x: 8; y: 74
                width: 154; height: 12
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                text: root.wifiConnectState === "connecting"
                      ? "正在连接..."
                      : (root.wifiPassError.length > 0
                         ? root.wifiPassError
                         : ("密码 " + root.wifiPassText.length + "/64 位"))
                color: root.wifiConnectState === "connecting"
                       ? root.colAmber
                       : (root.wifiPassError.length > 0 ? root.colRed : root.colMuted)
                font.family: root.familySans
                font.pixelSize: 8
            }

            Grid {
                x: 4; y: 90
                columns: 6
                spacing: 1
                Repeater {
                    model: root.wifiKeyLabels()
                    delegate: Rectangle {
                        width: 26; height: 35
                        radius: 5
                        color: wifiKeyTouch.pressed ? "#0D2A38" : "#141D2B"
                        border.width: 1
                        border.color: "#24344C"
                        Text {
                            anchors.centerIn: parent
                            text: modelData
                            color: root.colText
                            font.family: root.familyBold
                            font.pixelSize: 11
                        }
                        MouseArea {
                            id: wifiKeyTouch
                            anchors.fill: parent
                            onClicked: root.wifiPassAppend(modelData)
                        }
                    }
                }
            }

            Row {
                x: 6; y: 274
                spacing: 2
                Repeater {
                    model: ["case", "sym", "del", "space", "ok"]
                    delegate: Rectangle {
                        width: 30; height: 36
                        radius: 5
                        color: (modelData === "ok")
                               ? (root.wifiConnectState === "connecting" ? "#13202B" : root.colCyanBg)
                               : (wifiBottomTouch.pressed ? "#0D2A38" : "#182232")
                        border.width: 1
                        border.color: (modelData === "ok") ? root.colCyan : "#2A3B52"
                        Text {
                            anchors.centerIn: parent
                            text: root.wifiBottomLabel(modelData)
                            color: (modelData === "ok")
                                   ? (root.wifiConnectState === "connecting" ? root.colMuted : root.colCyan)
                                   : root.colText
                            font.family: root.familyBold
                            font.pixelSize: 8
                        }
                        MouseArea {
                            id: wifiBottomTouch
                            anchors.fill: parent
                            onClicked: root.wifiBottomAction(modelData)
                        }
                    }
                }
            }
        }

    // ========================================================================
    // Power-off confirmation overlay
    // ========================================================================
    Rectangle {
        id: powerOverlay
        visible: root.powerConfirm || root.poweringOff
        anchors.fill: parent
        color: "#BF06070A"
        z: 300

        MouseArea {
            anchors.fill: parent
            onClicked: {
                if (!root.poweringOff) root.powerConfirm = false;
            }
        }

        Rectangle {
            x: 18; y: 90
            width: 134; height: 140
            radius: 12
            color: root.colCard
            border.width: 1
            border.color: root.colBorder

            Text {
                x: 0; y: 14
                width: 134
                horizontalAlignment: Text.AlignHCenter
                text: root.poweringOff ? "正在关机..." : "确认关机？"
                color: root.colText
                font.family: root.familyBold
                font.pixelSize: 13
            }
            Text {
                x: 10; y: 40
                width: 114
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: root.poweringOff ? (root.powerMsg.length > 0 ? root.powerMsg : "请稍候...")
                                       : (root.powerMsg.length > 0 ? root.powerMsg : "自检界面将退出并关闭设备")
                color: (!root.poweringOff && root.powerMsg.length > 0) ? root.colRed : root.colMuted
                font.family: root.familySans
                font.pixelSize: 8
            }

            Row {
                visible: !root.poweringOff
                x: 10; y: 88
                spacing: 8

                Rectangle {
                    width: 54; height: 38
                    radius: 8
                    color: cancelPowerTouch.pressed ? "#263042" : root.colCardHi
                    border.width: 1
                    border.color: root.colBorder
                    Text {
                        anchors.centerIn: parent
                        text: "取消"
                        color: root.colText
                        font.family: root.familyBold
                        font.pixelSize: 10
                    }
                    MouseArea {
                        id: cancelPowerTouch
                        anchors.fill: parent
                        onClicked: {
                            root.powerConfirm = false;
                            root.powerMsg = "";
                        }
                    }
                }

                Rectangle {
                    width: 54; height: 38
                    radius: 8
                    color: confirmPowerTouch.pressed ? "#5A1E25" : root.colRedBg
                    border.width: 1
                    border.color: root.colRed
                    Text {
                        anchors.centerIn: parent
                        text: "关机"
                        color: root.colRed
                        font.family: root.familyBold
                        font.pixelSize: 10
                    }
                    MouseArea {
                        id: confirmPowerTouch
                        anchors.fill: parent
                        onClicked: {
                            root.powerConfirm = false;
                            root.poweringOff = true;
                            root.powerMsg = "正在关机...";
                            root.wsSend({"type": "poweroff"});
                        }
                    }
                }
            }

            Text {
                visible: root.poweringOff
                x: 0; y: 90
                width: 134
                horizontalAlignment: Text.AlignHCenter
                text: "●  ●  ●"
                color: root.colAmber
                font.family: root.familyBold
                font.pixelSize: 12
            }
        }
    }


        // ------------------------------------------------------------------
        // Hermes voice assistant page (full-screen reply area + 1-line marquee)
        // ------------------------------------------------------------------
        Item {
            id: hermesPage
            visible: root.page === "hermes"
            x: 0; y: 0
            width: 170; height: 320

            // Hermes page is laid out in 320x170 landscape and rotated -90°
            // inside the native 170x320 framebuffer; hold the pen sideways.
            Item {
                id: hermesLandscape
                width: 320; height: 170
                anchors.centerIn: parent
                rotation: -90

            Rectangle {
                anchors.fill: parent
                color: "#000000"
            }

            Rectangle {
                id: hermesFullBorder
                anchors.fill: parent
                color: "transparent"
                border.width: 2
                border.color: {
                    if (root.hermesState === "recording" || root.hermesState === "thinking") return "transparent";
                    if (root.hermesState === "streaming") return root.colCyan;
                    if (root.hermesState === "error") return root.colRed;
                    return "#101622";
                }
                z: 15
            }

            // Apple Intelligence style glowing border while recording / thinking.
            ShaderEffect {
                id: hermesGlow
                anchors.fill: parent
                visible: root.page === "hermes" &&
                         (root.hermesState === "recording" || root.hermesState === "thinking")
                z: 20
                blending: true
                property real phase: root.hermesGlowTime
                property real screenW: width
                property real screenH: height
                fragmentShader: [
                    "precision highp float;",
                    "varying highp vec2 qt_TexCoord0;",
                    "uniform lowp float qt_Opacity;",
                    "uniform highp float phase;",
                    "uniform highp float screenW;",
                    "uniform highp float screenH;",
                    "vec3 palette(float t) {",
                    "    t = fract(t) * 5.0;",
                    "    float f = fract(t);",
                    "    f = f * f * (3.0 - 2.0 * f);",
                    "    vec3 c0 = vec3(0.08, 0.60, 1.00);",
                    "    vec3 c1 = vec3(0.42, 0.36, 1.00);",
                    "    vec3 c2 = vec3(0.92, 0.30, 0.78);",
                    "    vec3 c3 = vec3(1.00, 0.54, 0.22);",
                    "    vec3 c4 = vec3(0.16, 0.78, 0.88);",
                    "    vec3 a = c0;",
                    "    vec3 b = c1;",
                    "    if (t >= 1.0) { a = c1; b = c2; }",
                    "    if (t >= 2.0) { a = c2; b = c3; }",
                    "    if (t >= 3.0) { a = c3; b = c4; }",
                    "    if (t >= 4.0) { a = c4; b = c0; }",
                    "    return mix(a, b, f);",
                    "}",
                    "void main() {",
                    "    vec2 uv = qt_TexCoord0;",
                    "    vec2 px = uv * vec2(screenW, screenH);",
                    "    float dist = min(min(px.x, screenW - px.x), min(px.y, screenH - px.y));",
                    "    vec2 q = (px - vec2(screenW, screenH) * 0.5) / vec2(screenW, screenH);",
                    "    float ang = atan(q.y, q.x) / 6.2831853;",
                    "    float wob1 = 0.06 * sin(px.y * 0.035 + phase * 1.4);",
                    "    float wob2 = 0.05 * sin(px.x * 0.045 + phase * 1.1);",
                    "    vec3 col1 = palette(ang + phase * 0.27 + wob1);",
                    "    vec3 col2 = palette(ang + 0.32 + phase * 0.19 + wob2);",
                    "    vec3 col = mix(col1, col2, 0.30);",
                    "    float wave1 = 0.5 + 0.5 * sin(ang * 18.85 + phase * 2.4 + px.y * 0.015);",
                    "    float wave2 = 0.5 + 0.5 * sin(ang * 12.57 + phase * 1.8 + 1.5);",
                    "    float sheen = pow(0.5 + 0.5 * sin(ang * 12.566 + phase * 3.0), 4.0);",
                    "    float energy = 0.72 + 0.11 * wave1 + 0.07 * wave2 + 0.28 * sheen;",
                    "    float breathe = 0.92 + 0.08 * sin(phase * 1.5);",
                    "    float rim = exp(-dist / 5.5);",
                    "    float halo = exp(-dist / 14.0) * 0.42;",
                    "    float bloom = exp(-dist / 30.0) * 0.09;",
                    "    float alpha = clamp((rim * 0.82 + halo) * energy * breathe + bloom * breathe, 0.0, 1.0);",
                    "    float line = exp(-dist / 1.8) * 0.18;",
                    "    col += vec3(0.45, 0.50, 0.60) * sheen * 0.12;",
                    "    col += vec3(0.65, 0.75, 0.90) * line * energy;",
                    "    float a = alpha * qt_Opacity;",
                    "    gl_FragColor = vec4(col * a, a);",
                    "}"
                ].join("\n")
            }

            Timer {
                id: hermesGlowTimer
                interval: 33
                repeat: true
                running: root.page === "hermes" &&
                         (root.hermesState === "recording" || root.hermesState === "thinking")
                onTriggered: {
                    root.hermesGlowTime += (root.hermesState === "recording") ? 0.055 : 0.035;
                }
            }

            Timer {
                id: hermesReplyFlushTimer
                interval: 150
                repeat: false
                onTriggered: root.hermesFlushReplyPending()
            }

            Timer {
                id: hermesScrollTimer
                interval: 40
                repeat: false
                onTriggered: {
                    var m = Math.max(0, hermesBodyFlick.contentHeight - hermesBodyFlick.height);
                    hermesBodyFlick.contentY = m;
                }
            }

            Timer {
                id: hermesHoldTimer
                interval: 300
                repeat: false
                onTriggered: {
                    if (hermesHoldTouch.holdPressed && !root.hermesBusy &&
                        root.hermesNetReady &&
                        root.hermesState !== "thinking" && root.hermesState !== "streaming" &&
                        root.hermesState !== "recording") {
                        root.hermesStartHold();
                    }
                }
            }

            Timer {
                id: hermesLockHintTimer
                interval: 1000
                repeat: false
                onTriggered: {
                    if (root.hermesState === "recording" && !root.hermesLocked)
                        root.hermesHoldLong = true;
                }
            }

            // Full-screen reply area, also the hold-to-talk surface.
            Flickable {
                id: hermesBodyFlick
                x: 9; y: 8
                width: 302
                height: 156
                contentWidth: width
                contentHeight: hermesBodyText.height + 10
                clip: true
                interactive: root.hermesState !== "recording"
                flickableDirection: Flickable.VerticalFlick
                boundsBehavior: Flickable.StopAtBounds
                onContentHeightChanged: {
                    if (root.page === "hermes" &&
                        (root.hermesShowReply || root.hermesShowActivity)) {
                        contentY = Math.max(0, contentHeight - height);
                    }
                }

                Text {
                    id: hermesBodyText
                    x: 1; y: 1
                    width: 300
                    textFormat: (root.hermesShowReply || root.hermesShowActivity)
                                ? Text.RichText : Text.PlainText
                    text: {
                        if (root.hermesError.length > 0) return root.hermesError;
                        if (root.hermesReply.length > 0) return root.hermesMdToRich(root.hermesReply);
                        if (root.hermesShowActivity) {
                            var hact = root.hermesThinkingRich();
                            if (hact.length > 0) return hact;
                            return root.hermesState === "streaming" ? "Jarvis 正在回复..." : "正在识别...";
                        }
                        if (root.hermesRecognized.length > 0) return root.hermesRecognized;
                        if (root.hermesState === "recording") {
                            if (hermesHoldTouch.dragCancel) return "松开取消发送";
                            if (root.hermesLocked) return "录音已锁定\n点击发送 · 上划取消";
                            if (root.hermesHoldLong) return "正在录音...\n松开发送，下划松手锁定\n上划取消";
                            return "正在录音...\n松开发送 · 上划取消";
                        }
                        if (root.hermesState === "thinking") return "正在识别...";
                        if (root.hermesState === "streaming") return "Jarvis 正在回复...";
                        if (!root.hermesNetReady) return "网络准备中，请稍候...";
                        return "按住屏幕说话，松开发送\n按住超过 1 秒后下划松手可锁定录音\n锁定后点击屏幕发送";
                    }
                    color: {
                        if (root.hermesError.length > 0) return root.colRed;
                        if (root.hermesReply.length > 0) return root.colText;
                        if (root.hermesShowActivity) return "#DCE7F7";
                        if (root.hermesRecognized.length > 0) return "#C9D6E8";
                        if (root.hermesState === "recording") return root.hermesLocked ? root.colRed : "#E8A0A6";
                        return root.colMuted;
                    }
                    font.family: root.familySans
                    font.pixelSize: 11
                    lineHeight: 1.25
                    wrapMode: Text.WordWrap
                }

                MouseArea {
                    id: hermesHoldTouch
                    x: 0; y: 0
                    width: hermesBodyFlick.width
                    height: Math.max(hermesBodyFlick.height, hermesBodyText.height + 10)
                    property bool holdPressed: false
                    property bool lockedTap: false
                    property bool dragCancel: false
                    property real pressY: 0
                    property real pressX: 0
                    property real pressMs: 0
                    onPressed: {
                        dragCancel = false;
                        if (root.hermesState === "recording" && root.hermesLocked) {
                            lockedTap = true;
                            holdPressed = false;
                            var pl = mapToItem(hermesBodyFlick, mouse.x, mouse.y);
                            pressY = pl.y;
                            pressX = pl.x;
                            pressMs = Date.now();
                            return;
                        }
                        lockedTap = false;
                        if (!root.hermesNetReady || root.hermesBusy ||
                            root.hermesState === "thinking" ||
                            root.hermesState === "streaming" || root.hermesState === "recording") {
                            holdPressed = false;
                            return;
                        }
                        holdPressed = true;
                        var p0 = mapToItem(hermesBodyFlick, mouse.x, mouse.y);
                        pressY = p0.y;
                        pressX = p0.x;
                        pressMs = Date.now();
                        root.hermesHoldLong = false;
                        hermesHoldTimer.restart();
                        hermesLockHintTimer.restart();
                    }
                    onPositionChanged: {
                        var p1 = mapToItem(hermesBodyFlick, mouse.x, mouse.y);
                        if (holdPressed && root.hermesState !== "recording" &&
                            (Math.abs(p1.y - pressY) > 6 || Math.abs(p1.x - pressX) > 6)) {
                            hermesHoldTimer.stop();
                            hermesLockHintTimer.stop();
                            holdPressed = false;
                            root.hermesHoldLong = false;
                        }
                        if ((holdPressed || lockedTap) && root.hermesState === "recording") {
                            dragCancel = (p1.y - pressY <= -90);
                        }
                    }
                    onReleased: {
                        var was = holdPressed;
                        var wasLockedTap = lockedTap;
                        var pr = mapToItem(hermesBodyFlick, mouse.x, mouse.y);
                        var dy = pr.y - pressY;
                        holdPressed = false;
                        lockedTap = false;
                        dragCancel = false;
                        hermesHoldTimer.stop();
                        hermesLockHintTimer.stop();
                        if (wasLockedTap) {
                            if (root.hermesState === "recording") {
                                if (dy <= -90) root.hermesCancelRecording();
                                else if (root.hermesLocked) root.hermesStopRecording();
                            }
                            return;
                        }
                        if (was && root.hermesState === "recording") {
                            var heldMs = Date.now() - pressMs;
                            if (dy <= -90) {
                                root.hermesCancelRecording();
                            } else if (heldMs >= 1000 && dy >= 24) {
                                root.hermesLocked = true;
                                root.hermesHoldLong = false;
                                root.hermesStatus = "录音已锁定，点击发送";
                            } else {
                                root.hermesStopRecording();
                            }
                        } else {
                            root.hermesHoldLong = false;
                        }
                    }
                    onCanceled: {
                        var was = holdPressed;
                        holdPressed = false;
                        lockedTap = false;
                        dragCancel = false;
                        hermesHoldTimer.stop();
                        hermesLockHintTimer.stop();
                        root.hermesHoldLong = false;
                        if (was && root.hermesState === "recording" && !root.hermesLocked)
                            root.hermesCancelRecording();
                    }
                }
            }

            }
        }
        // ------------------------------------------------------------------
        // About video layer: portrait 170x90 window, tap to rotate to
        // landscape fullscreen (320x170 pixel-to-pixel, same -90° convention
        // as Hermes; source encoded natively at 320x170); tap again to return.
        // ------------------------------------------------------------------
        Item {
            id: aboutVideoLayer
            visible: root.page === "about" || root.aboutVideoFull
            z: root.aboutVideoFull ? 110 : 50
            width: root.aboutVideoFull ? 320 : 170
            height: root.aboutVideoFull ? 170 : 90
            x: root.aboutVideoFull ? -75 : 0
            y: root.aboutVideoFull ? 75 : 40
            rotation: root.aboutVideoFull ? -90 : 0

            Rectangle {
                anchors.fill: parent
                color: "#000000"
            }
            Video {
                id: aboutVideo
                anchors.fill: parent
                source: "file:///mnt/sdcard/tr205/about.mp4"
                autoPlay: false
                loops: MediaPlayer.Infinite
                volume: 1.0
                fillMode: root.aboutVideoFull
                    ? VideoOutput.Stretch
                    : VideoOutput.PreserveAspectFit
                onPlaying: root.wsSend({"type": "speaker_route"})
                onErrorChanged: {
                    if (error !== MediaPlayer.NoError)
                        console.log("TR205 about video error=" + error + " " + errorString);
                }
            }
            MouseArea {
                anchors.fill: parent
                onClicked: root.aboutVideoFull = !root.aboutVideoFull
            }
        }

        // ------------------------------------------------------------------
        // Global back gesture: swipe right from the left edge (portrait coords)
        // Works on every page including Hermes; disabled on home and while
        // Hermes is actively recording.
        // ------------------------------------------------------------------
        MouseArea {
            id: globalBackSwipe
            x: 0; y: 0
            width: 14; height: 320
            z: 120
            preventStealing: true
            enabled: root.page !== "home" &&
                     !(root.page === "hermes" && root.hermesState === "recording")
            property real startX: 0
            property real startY: 0
            property bool tracking: false
            onPressed: {
                startX = mouse.x;
                startY = mouse.y;
                tracking = true;
            }
            onPositionChanged: {
                if (!tracking) return;
                var dx = mouse.x - startX;
                var dy = mouse.y - startY;
                if (dx > 45 && Math.abs(dy) < 70) {
                    tracking = false;
                    root.goBack();
                }
            }
            onReleased: tracking = false
            onCanceled: tracking = false
        }

    // ========================================================================
    // Lock screen overlay (z above power/power-off overlay)
    // ========================================================================
    Rectangle {
        id: lockOverlay
        visible: root.locked
        anchors.fill: parent
        z: 500
        color: "#000000"

        Rectangle {
            x: 0; y: 0
            width: 170; height: 120
            gradient: Gradient {
                GradientStop { position: 0.0; color: "#000000" }
                GradientStop { position: 1.0; color: "#000000" }
            }
        }

        Rectangle {
            x: 73; y: 42
            width: 24; height: 22
            radius: 5
            color: root.colCyanBg
            border.width: 1
            border.color: root.colCyan
            Text {
                anchors.centerIn: parent
                text: "锁"
                color: root.colCyan
                font.family: root.familyBold
                font.pixelSize: 9
            }
        }

        Text {
            x: 0; y: 94
            width: 170
            horizontalAlignment: Text.AlignHCenter
            text: root.lockTime.length > 0 ? root.lockTime : "--:--"
            color: "#F4F7FB"
            font.family: root.familyBold
            font.pixelSize: 46
        }

        Text {
            x: 0; y: 152
            width: 170
            horizontalAlignment: Text.AlignHCenter
            text: root.lockDate
            color: root.colMuted
            font.family: root.familySans
            font.pixelSize: 9
        }

        Rectangle {
            x: 47; y: 190
            width: 52; height: 14
            radius: 3
            color: "transparent"
            border.width: 1
            border.color: root.colMuted
            Rectangle {
                x: 2; y: 2
                width: Math.max(0, Math.min(1, (root.batCapacity >= 0 ? root.batCapacity : 0) / 100)) * 46
                height: 8
                radius: 2
                color: root.batCapacity >= 0 && root.batCapacity <= 20 ? root.colRed : root.colGreen
            }
            Rectangle {
                x: 53; y: 4
                width: 2; height: 4
                radius: 1
                color: root.colMuted
            }
        }

        Text {
            x: 0; y: 209
            width: 170
            horizontalAlignment: Text.AlignHCenter
            text: root.batCapacity >= 0 ? ("电量 " + root.batCapacity + "%") : "电量未知"
            color: root.colMuted
            font.family: root.familySans
            font.pixelSize: 9
        }

        Text {
            x: 0; y: 230
            width: 170
            horizontalAlignment: Text.AlignHCenter
            text: root.wifiConnected
                  ? ("WiFi 已连接" + (root.wifiIp.length > 0 ? " · " + root.wifiIp : ""))
                  : "WiFi 未连接"
            color: root.wifiConnected ? root.colGreen : root.colMuted
            font.family: root.familySans
            font.pixelSize: 8
        }

        Text {
            x: 0; y: 258
            width: 170
            horizontalAlignment: Text.AlignHCenter
            text: "上滑或轻触屏幕解锁"
            color: root.colText
            font.family: root.familySans
            font.pixelSize: 10
        }

        Text {
            x: 0; y: 274
            width: 170
            horizontalAlignment: Text.AlignHCenter
            text: root.autoSleepSec > 0
                  ? (root.autoSleepSec + " 秒后自动休眠 · 电源键解锁")
                  : "未解锁将自动休眠 · 电源键解锁"
            color: root.autoSleepSec > 0 && root.autoSleepSec <= 5 ? root.colAmber : "#566173"
            font.family: root.familySans
            font.pixelSize: 8
        }

        MouseArea {
            anchors.fill: parent
            property real downY: 0
            onPressed: downY = mouse.y
            onReleased: {
                if (downY - mouse.y > 24) root.wsSend({"type": "unlock"});
            }
            onClicked: root.wsSend({"type": "unlock"})
        }
    }

        // ------------------------------------------------------------------
        // Volume toast (shown briefly when volume keys are pressed)
        // ------------------------------------------------------------------
        Rectangle {
            id: volumeToastBox
            visible: root.volumeToast
            z: 600
            x: 35; y: 134
            width: 100; height: 44
            radius: 10
            color: "#E61A2230"
            border.width: 1
            border.color: root.colCyan

            Text {
                x: 0; y: 5
                width: 100
                horizontalAlignment: Text.AlignHCenter
                text: "音量 " + root.volumeLevel
                color: root.colText
                font.family: root.familyBold
                font.pixelSize: 9
            }
            Rectangle {
                x: 10; y: 25
                width: 80; height: 9
                radius: 4
                color: "#0B1018"
                border.width: 1
                border.color: root.colBorder
                Rectangle {
                    x: 2; y: 2
                    width: Math.max(0, Math.min(99, root.volumeLevel)) / 99 * 76
                    height: 5
                    radius: 2
                    color: root.volumeLevel <= 0 ? root.colRed : root.colCyan
                }
            }
        }
    }
}
