#!/bin/sh
# TR205 factory self-test UI launcher
# Backend defaults to EGLFS direct (no Weston). Create /opt/factorytest/ui_backend
# containing "weston" to fall back to Weston + Wayland.

export PATH=/usr/sbin:/usr/bin:/sbin:/bin:/oem/bin
export LD_LIBRARY_PATH=/data/system/lib:/oem/lib:${LD_LIBRARY_PATH}
export LANG=zh_CN.UTF-8

FT_DIR=/opt/factorytest
HELPER=${FT_DIR}/factorytestd
QML=${FT_DIR}/FactoryTest.qml

wake_backlight() {
    if [ -w /sys/class/backlight/backlight/bl_power ]; then
        echo 0 > /sys/class/backlight/backlight/bl_power 2>/dev/null || true
    fi
    if [ -w /sys/class/backlight/backlight/brightness ]; then
        echo 200 > /sys/class/backlight/backlight/brightness 2>/dev/null || true
    fi
}

ensure_adb() {
    USB_CFG=/etc/init.d/.usb_config
    NEED_RESTART=0

    if [ -f "$USB_CFG" ] && ! grep -q '^usb_adb_en' "$USB_CFG" 2>/dev/null; then
        sed -i '1i usb_adb_en' "$USB_CFG" 2>/dev/null || true
        NEED_RESTART=1
    fi

    # At boot S50usbdevice may still be starting adbd; give it a moment first.
    i=0
    while [ $i -lt 50 ]; do
        if pidof adbd >/dev/null 2>&1; then
            break
        fi
        sleep 0.2
        i=$((i + 1))
    done

    if ! pidof adbd >/dev/null 2>&1; then
        NEED_RESTART=1
    fi

    if [ "$NEED_RESTART" = "1" ] && [ -x /etc/init.d/S50usbdevice ]; then
        /etc/init.d/S50usbdevice start adb_on >/dev/null 2>&1 || true
    fi

    if pidof adbd >/dev/null 2>&1; then
        touch /tmp/factorytest_adb_on
    else
        rm -f /tmp/factorytest_adb_on
    fi
}

UI_BACKEND=eglfs
if [ -f "$FT_DIR/ui_backend" ]; then
    UI_BACKEND=$(cat "$FT_DIR/ui_backend" 2>/dev/null | tr -d ' \r\n')
fi
[ -n "$UI_BACKEND" ] || UI_BACKEND=eglfs

wake_backlight
ensure_adb

# Stop stock launcher / previous test instance
killall -q factorytestd 2>/dev/null || true
killall -q qmlscene 2>/dev/null || true
killall -q dicpen 2>/dev/null || true
killall -q vibewandd penmoused 2>/dev/null || true

export XDG_RUNTIME_DIR=/tmp/.xdg
mkdir -p "$XDG_RUNTIME_DIR"
chmod 0700 "$XDG_RUNTIME_DIR"

if [ "$UI_BACKEND" = "weston" ]; then
    QML=${FT_DIR}/FactoryTest_weston.qml
    export QT_QPA_PLATFORM=wayland
    if ! pidof weston >/dev/null 2>&1; then
        /oem/bin/sg_weston.sh >/tmp/factorytest_weston.log 2>&1 &
    fi
    i=0
    while [ ! -S "${XDG_RUNTIME_DIR}/wayland-0" ] && [ $i -lt 100 ]; do
        sleep 0.1
        i=$((i + 1))
    done
else
    UI_BACKEND=eglfs
    QML=${FT_DIR}/FactoryTest.qml
    if pidof weston >/dev/null 2>&1; then
        killall -q weston weston-keyboard weston-desktop-shell 2>/dev/null || true
        i=0
        while pidof weston >/dev/null 2>&1 && [ $i -lt 30 ]; do
            sleep 0.1
            i=$((i + 1))
        done
    fi
    export QT_QPA_PLATFORM=eglfs
    export QT_QPA_EGLFS_INTEGRATION=eglfs_kms
    export QT_QPA_EGLFS_HIDECURSOR=1
fi

# Make sure camera LED starts off
echo 0 > /sys/class/leds/camera-led/brightness 2>/dev/null || true

# Start hardware helper
"${HELPER}" >/tmp/factorytest_helper.log 2>&1 &
sleep 0.3

# Start Tailscale userspace daemon (SOCKS5 127.0.0.1:1055 for Hermes bridge)
TS_SCRIPT=/mnt/sdcard/tr205/tailscale/start_tailscale.sh
if [ -x "$TS_SCRIPT" ] && ! pidof tailscaled >/dev/null 2>&1; then
    "$TS_SCRIPT" >/tmp/factorytest_tailscale_launch.log 2>&1 &
fi

# Ensure WiFi client connection (waits for wlan0 module load; idempotent)
WIFI_SCRIPT=${FT_DIR}/wifi_connect.sh
if [ -f "$WIFI_SCRIPT" ]; then
    chmod +x "$WIFI_SCRIPT" 2>/dev/null || true
    /bin/sh "$WIFI_SCRIPT" >/tmp/factorytest_wifi_launch.log 2>&1 &
fi

echo "[factorytest] launcher started $(date) backend=${UI_BACKEND}" >/tmp/factorytest_launch.log

while :; do
    if ! pidof factorytestd >/dev/null 2>&1; then
        "${HELPER}" >>/tmp/factorytest_helper.log 2>&1 &
        sleep 0.3
    fi
    if [ -x "$TS_SCRIPT" ] && ! pidof tailscaled >/dev/null 2>&1; then
        "$TS_SCRIPT" >/tmp/factorytest_tailscale_launch.log 2>&1 &
    fi
    if ! pidof qmlscene >/dev/null 2>&1; then
        if [ -f "${QML}" ]; then
            (cd "${FT_DIR}" && /usr/bin/qmlscene --fullscreen "${QML}") >/tmp/factorytest_ui.log 2>&1 &
            sleep 0.2
        else
            echo "[factorytest] missing ${QML}" >>/tmp/factorytest_launch.log
            sleep 5
        fi
    fi
    sleep 1
done
