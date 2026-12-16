import QtQuick 2.7
import QtWebSockets 1.0

Rectangle {
    id: root
    // Weston transform=270 portrait layout
    width: 320
    height: 170
    color: "#06070A"

    property int portraitRotation: 90

    FontLoader { id: fontSansReg; source: "file:///usr/share/fonts/notosanssc_regular.otf" }
    FontLoader { id: fontSansBold; source: "file:///usr/share/fonts/notosanssc_bold.otf" }
    readonly property string familySans: fontSansReg.status === FontLoader.Ready ? fontSansReg.name : "sans-serif"
    readonly property string familyBold: fontSansBold.status === FontLoader.Ready ? fontSansBold.name : familySans

    readonly property color colBg: "#06070A"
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
    property bool wsConnected: false
    property bool adbOn: false
    property bool powerConfirm: false
    property bool poweringOff: false
    property string powerMsg: ""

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
    property string batState: "idle"
    property string chgState: "idle"

    readonly property int passCount:
        (keysState === "pass" ? 1 : 0) +
        (switchState === "pass" ? 1 : 0) +
        (touchState === "pass" ? 1 : 0) +
        (ledState === "pass" ? 1 : 0) +
        (camState === "pass" ? 1 : 0) +
        (micState === "pass" ? 1 : 0) +
        (spkState === "pass" ? 1 : 0) +
        (btState === "pass" ? 1 : 0) +
        (wifiState === "pass" ? 1 : 0) +
        (batState === "pass" ? 1 : 0) +
        (chgState === "pass" ? 1 : 0)

    readonly property bool allPass: passCount === 11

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

    // WiFi state
    property bool wifiScanning: false
    property string wifiMac: ""
    property string wifiMsg: ""
    property var wifiNets: []

    // Battery / charger state
    property int batCapacity: -1
    property string batStatus: ""
    property real batVoltage: -1
    property real batCurrent: -1
    property bool usbOnline: false
    property bool acOnline: false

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
        if (which === "battery") return batState;
        if (which === "charge") return chgState;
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
        else if (which === "battery") batState = val;
        else if (which === "charge") chgState = val;
    }

    function colorFor(st) {
        if (st === "pass") return colGreen;
        if (st === "fail") return colRed;
        if (st === "pending") return colAmber;
        return "#596273";
    }

    function itemColorFor(st) {
        if (st === "pass") return colGreenBg;
        if (st === "fail") return colRedBg;
        if (st === "pending") return "#2A2513";
        return colCard;
    }

    function labelFor(st) {
        if (st === "pass") return "通过";
        if (st === "fail") return "失败";
        if (st === "pending") return "检测中";
        return "未测";
    }

    function resetPageState(which) {
        setState(which, "idle");
    }

    function wsSend(obj) {
        if (ws.status === WebSocket.Open) {
            ws.sendTextMessage(JSON.stringify(obj));
        }
    }

    function openPage(p) {
        if (root.page === "camera" && p !== "camera") wsSend({"type": "camera_stop"});
        if (root.page === "mic" && p !== "mic") wsSend({"type": "mic_stop"});
        if (root.page === "led" && p !== "led" && root.ledBrightness > 0) {
            wsSend({"type": "led", "brightness": 0});
        }
        root.page = p;

        if (p === "camera") {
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
            root.wifiState = "pending";
            root.wifiMsg = "正在扫描 WiFi...";
            root.wifiNets = [];
            wsSend({"type": "wifi_start"});
        } else if (p === "battery") {
            if (root.batState === "idle" || root.batState === "fail") root.batState = "pending";
        } else if (p === "charge") {
            if (root.chgState === "idle" || root.chgState === "fail") root.chgState = "pending";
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
            if (msg.led !== undefined) root.ledBrightness = Number(msg.led);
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
                root.wifiNets = msg.networks ? msg.networks : [];
                if (root.wifiNets.length > 0) {
                    root.wifiMsg = "发现 " + root.wifiNets.length + " 个网络";
                    root.wifiState = "pass";
                } else {
                    root.wifiMsg = "未发现 WiFi 网络";
                    root.wifiState = "fail";
                }
            } else {
                root.wifiNets = [];
                root.wifiMsg = (msg.error !== undefined) ? String(msg.error) : "WiFi 扫描失败";
                root.wifiState = "fail";
            }
            return;
        }

        if (msg.type === "power_status") {
            root.batCapacity = Number(msg.capacity !== undefined ? msg.capacity : -1);
            root.batStatus = (msg.status !== undefined) ? String(msg.status) : "";
            root.batVoltage = Number(msg.voltage !== undefined ? msg.voltage : -1);
            root.batCurrent = Number(msg.current !== undefined ? msg.current : -1);
            root.usbOnline = (msg.usb_online === 1);
            root.acOnline = (msg.ac_online === 1);
            if (root.page === "battery") {
                if (msg.ok) root.batState = "pass";
                else if (root.batState !== "pass") root.batState = "fail";
            }
            if (root.page === "charge") {
                var charging = root.usbOnline || root.acOnline || root.batStatus === "Charging";
                if (charging) root.chgState = "pass";
                else if (root.chgState !== "pass") root.chgState = "pending";
            }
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
            x: 0; y: 0
            width: 170; height: 40
            color: "#090B10"
            z: 100

            Rectangle {
                anchors.bottom: parent.bottom
                width: parent.width; height: 1
                color: "#181E2B"
            }

            Rectangle {
                id: backBtn
                visible: root.page !== "home"
                x: 0; y: 0
                width: 58; height: 40
                radius: 0
                color: backTouch.pressed ? "#263042" : root.colCardHi
                border.width: 1
                border.color: root.colBorder
                z: 1
                Text {
                    anchors.centerIn: parent
                    text: "‹ 返回"
                    color: root.colText
                    font.family: root.familyBold
                    font.pixelSize: 11
                }
                MouseArea {
                    id: backTouch
                    anchors.fill: parent
                    // Trigger immediately on touch-down: more responsive and
                    // tolerant of slight finger movement / edge taps.
                    onPressed: root.openPage("home")
                }
            }

            Text {
                x: root.page === "home" ? 8 : 62
                anchors.verticalCenter: parent.verticalCenter
                font.family: root.familyBold
                font.pixelSize: 10
                color: root.colText
                text: {
                    if (root.page === "home") return "TR205 工厂自检";
                    if (root.page === "keys") return "按键测试";
                    if (root.page === "switch") return "微动开关";
                    if (root.page === "touch") return "触摸屏测试";
                    if (root.page === "led") return "灯光测试";
                    if (root.page === "camera") return "摄像头测试";
                    if (root.page === "mic") return "麦克风测试";
                    if (root.page === "speaker") return "扬声器测试";
                    if (root.page === "bt") return "蓝牙测试";
                    if (root.page === "wifi") return "WiFi 测试";
                    if (root.page === "battery") return "电池电量";
                    if (root.page === "charge") return "充电状态";
                    return "";
                }
            }

            Rectangle {
                x: 132; y: 12
                width: 34; height: 16
                radius: 4
                color: root.adbOn ? root.colGreenBg : root.colRedBg
                border.width: 1
                border.color: root.adbOn ? root.colGreen : root.colRed
                Text {
                    anchors.centerIn: parent
                    text: root.adbOn ? "ADB 开" : "ADB 关"
                    color: root.adbOn ? root.colGreen : root.colRed
                    font.family: root.familyBold
                    font.pixelSize: 8
                }
            }
        }

        // ------------------------------------------------------------------
        // Home page
        // ------------------------------------------------------------------
        Item {
            id: homePage
            visible: root.page === "home"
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
                ListElement { key: "wifi"; title: "WiFi"; sub: "扫描 AP" }
                ListElement { key: "battery"; title: "电池电量"; sub: "百分比" }
                ListElement { key: "charge"; title: "充电状态"; sub: "USB/AC" }
            }

            GridView {
                x: 4; y: 2
                width: 162; height: 224
                cellWidth: 54; cellHeight: 56
                interactive: false
                clip: true
                model: testModel

                delegate: Item {
                    width: 54; height: 56
                    property string st: root.stateOf(model.key)
                    Rectangle {
                        x: 2; y: 2
                        width: 50; height: 52
                        radius: 7
                        color: cardTouch.pressed ? root.colCardHi : root.itemColorFor(parent.st)
                        border.width: 1
                        border.color: parent.st === "idle" ? root.colBorder : root.colorFor(parent.st)

                        Text {
                            x: 4; y: 4
                            width: 44
                            elide: Text.ElideRight
                            text: model.title
                            color: root.colText
                            font.family: root.familyBold
                            font.pixelSize: 9
                        }
                        Text {
                            x: 4; y: 19
                            width: 44
                            elide: Text.ElideRight
                            text: model.sub
                            color: root.colMuted
                            font.family: root.familySans
                            font.pixelSize: 6
                        }
                        Row {
                            x: 4; y: 35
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
                    text: "已完成 " + root.passCount + " / 11"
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
                        width: 96 * root.passCount / 11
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
        // WiFi page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "wifi"
            x: 0; y: 40
            width: 170; height: 280

            Text {
                x: 0; y: 12
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: root.wifiState === "pass" ? "WiFi 正常 ✓" : (root.wifiState === "fail" ? "WiFi 异常" : "正在扫描 WiFi...")
                color: root.wifiState === "pass" ? root.colGreen : (root.wifiState === "fail" ? root.colRed : root.colAmber)
                font.family: root.familyBold
                font.pixelSize: 12
            }
            Text {
                x: 8; y: 36
                width: 154
                horizontalAlignment: Text.AlignHCenter
                text: "wlan0  " + (root.wifiMac.length > 0 ? root.wifiMac : "--")
                color: root.colCyan
                font.family: root.familySans
                font.pixelSize: 8
            }
            Text {
                x: 8; y: 54
                width: 154
                horizontalAlignment: Text.AlignHCenter
                text: root.wifiMsg
                color: root.colMuted
                font.family: root.familySans
                font.pixelSize: 8
            }

            Column {
                x: 12; y: 80
                width: 146
                spacing: 7
                Repeater {
                    model: root.wifiNets.slice(0, 4)
                    Item {
                        width: 146; height: 18
                        Text {
                            x: 0; anchors.verticalCenter: parent.verticalCenter
                            width: 112
                            elide: Text.ElideRight
                            text: modelData.ssid ? modelData.ssid : "(隐藏网络)"
                            color: root.colText
                            font.family: root.familySans
                            font.pixelSize: 9
                        }
                        Text {
                            x: 114; anchors.verticalCenter: parent.verticalCenter
                            width: 32
                            horizontalAlignment: Text.AlignRight
                            text: (modelData.signal !== undefined ? modelData.signal : "--") + " dBm"
                            color: root.colMuted
                            font.family: root.familySans
                            font.pixelSize: 7
                        }
                    }
                }
            }

            Rectangle {
                x: 35; y: 196
                width: 100; height: 32
                radius: 8
                color: wifiRetryTouch.pressed ? "#0D2A38" : root.colCyanBg
                border.width: 1; border.color: root.colCyan
                Text {
                    anchors.centerIn: parent
                    text: root.wifiScanning ? "扫描中..." : "重新扫描"
                    color: root.colCyan
                    font.family: root.familyBold
                    font.pixelSize: 9
                }
                MouseArea {
                    id: wifiRetryTouch
                    anchors.fill: parent
                    onClicked: {
                        if (!root.wifiScanning) {
                            root.wifiState = "pending";
                            root.wifiMsg = "正在扫描 WiFi...";
                            root.wifiNets = [];
                            root.wsSend({"type": "wifi_start"});
                        }
                    }
                }
            }
        }

        // ------------------------------------------------------------------
        // Battery level page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "battery"
            x: 0; y: 40
            width: 170; height: 280

            Text {
                x: 0; y: 12
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: root.batState === "pass" ? "电池电量正常 ✓" : (root.batState === "fail" ? "电池读取失败" : "读取中...")
                color: root.batState === "pass" ? root.colGreen : (root.batState === "fail" ? root.colRed : root.colAmber)
                font.family: root.familyBold
                font.pixelSize: 12
            }

            Rectangle {
                x: 33; y: 56
                width: 98; height: 46
                radius: 8
                color: "#0D1118"
                border.width: 2
                border.color: root.batState === "pass" ? root.colGreen : root.colBorder
                Rectangle {
                    x: 4; y: 4
                    width: Math.max(2, 90 * Math.max(0, Math.min(100, root.batCapacity)) / 100)
                    height: 34
                    radius: 5
                    color: root.batState === "pass" ? root.colGreen : root.colCyan
                }
                Text {
                    anchors.centerIn: parent
                    text: root.batCapacity >= 0 ? (root.batCapacity + "%") : "--%"
                    color: "#06140E"
                    font.family: root.familyBold
                    font.pixelSize: 15
                }
                Rectangle {
                    x: 101; y: 14
                    width: 6; height: 18
                    radius: 2
                    color: root.batState === "pass" ? root.colGreen : root.colBorder
                }
            }

            Text {
                x: 0; y: 122
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "状态: " + (root.batStatus.length > 0 ? root.batStatus : "--")
                color: root.colText
                font.family: root.familySans
                font.pixelSize: 9
            }
            Text {
                x: 0; y: 142
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "电压: " + (root.batVoltage > 0 ? (root.batVoltage / 1000000.0).toFixed(2) + " V" : "--")
                color: root.colMuted
                font.family: root.familySans
                font.pixelSize: 9
            }
            Text {
                x: 0; y: 162
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: "电流: " + (root.batCurrent > -900000 ? (root.batCurrent / 1000.0).toFixed(0) + " mA" : "--")
                color: root.colMuted
                font.family: root.familySans
                font.pixelSize: 9
            }
        }

        // ------------------------------------------------------------------
        // Charging status page
        // ------------------------------------------------------------------
        Item {
            visible: root.page === "charge"
            x: 0; y: 40
            width: 170; height: 280

            Text {
                x: 0; y: 12
                width: 170
                horizontalAlignment: Text.AlignHCenter
                text: root.chgState === "pass" ? "充电检测正常 ✓" : "请连接 USB 充电器"
                color: root.chgState === "pass" ? root.colGreen : root.colAmber
                font.family: root.familyBold
                font.pixelSize: 12
            }

            Rectangle {
                x: 14; y: 44
                width: 142; height: 32
                radius: 8
                color: root.usbOnline ? root.colGreenBg : root.colCard
                border.width: 1; border.color: root.usbOnline ? root.colGreen : root.colBorder
                Text { x: 10; anchors.verticalCenter: parent.verticalCenter; text: "USB"; color: root.colText; font.family: root.familyBold; font.pixelSize: 10 }
                Text { anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter; text: root.usbOnline ? "已连接" : "未连接"; color: root.usbOnline ? root.colGreen : root.colMuted; font.family: root.familyBold; font.pixelSize: 9 }
            }
            Rectangle {
                x: 14; y: 82
                width: 142; height: 32
                radius: 8
                color: root.acOnline ? root.colGreenBg : root.colCard
                border.width: 1; border.color: root.acOnline ? root.colGreen : root.colBorder
                Text { x: 10; anchors.verticalCenter: parent.verticalCenter; text: "AC"; color: root.colText; font.family: root.familyBold; font.pixelSize: 10 }
                Text { anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter; text: root.acOnline ? "已连接" : "未连接"; color: root.acOnline ? root.colGreen : root.colMuted; font.family: root.familyBold; font.pixelSize: 9 }
            }
            Rectangle {
                x: 14; y: 120
                width: 142; height: 48
                radius: 8
                color: root.colCard
                border.width: 1; border.color: root.colBorder
                Text { x: 10; y: 7; text: "电池状态"; color: root.colMuted; font.family: root.familySans; font.pixelSize: 8 }
                Text {
                    x: 10; y: 23
                    text: {
                        if (root.batStatus === "Charging") return "充电中";
                        if (root.batStatus === "Full") return "已充满";
                        if (root.batStatus === "Discharging") return "放电中 / 未充电";
                        if (root.batStatus === "Not charging") return "未充电";
                        return root.batStatus.length > 0 ? root.batStatus : "--";
                    }
                    color: (root.usbOnline || root.acOnline || root.batStatus === "Charging") ? root.colGreen : root.colText
                    font.family: root.familyBold
                    font.pixelSize: 11
                }
                Text {
                    anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter
                    text: root.batCapacity >= 0 ? (root.batCapacity + "%") : "--%"
                    color: root.colText
                    font.family: root.familyBold
                    font.pixelSize: 14
                }
            }

            Text {
                x: 10; y: 182
                width: 150
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap
                text: root.chgState === "pass" ? "请尝试拔插 USB 观察状态变化" : "插入 USB/充电器后自动判定通过"
                color: root.colMuted
                font.family: root.familySans
                font.pixelSize: 8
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
    }
}