#!/bin/sh
# TR205 factory self-test UI launcher (runs under Weston, enables ADB by default)

export PATH=/usr/sbin:/usr/bin:/sbin:/bin:/oem/bin
export XDG_RUNTIME_DIR=/tmp/.xdg
export QT_QPA_PLATFORM=wayland
export LD_LIBRARY_PATH=/data/system/lib:/oem/lib:${LD_LIBRARY_PATH}
export LANG=zh_CN.UTF-8

FT_DIR=/opt/factorytest
HELPER=${FT_DIR}/factorytestd
QML=${FT_DIR}/FactoryTest.qml

mkdir -p /tmp/.xdg
chmod 0700 /tmp/.xdg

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

wake_backlight
ensure_adb

# Stop stock launcher / previous test instance
killall -q factorytestd 2>/dev/null || true
killall -q qmlscene 2>/dev/null || true
killall -q dicpen 2>/dev/null || true

# Wait for Weston Wayland socket
i=0
while [ ! -S "${XDG_RUNTIME_DIR}/wayland-0" ] && [ $i -lt 100 ]; do
    sleep 0.1
    i=$((i + 1))
done

# Make sure camera LED starts off
echo 0 > /sys/class/leds/camera-led/brightness 2>/dev/null || true

# Start hardware helper
"${HELPER}" >/tmp/factorytest_helper.log 2>&1 &
sleep 0.3

echo "[factorytest] launcher started $(date)" >/tmp/factorytest_launch.log

while :; do
    if ! pidof factorytestd >/dev/null 2>&1; then
        "${HELPER}" >>/tmp/factorytest_helper.log 2>&1 &
        sleep 0.3
    fi
    if ! pidof qmlscene >/dev/null 2>&1; then
        if [ -f "${QML}" ]; then
            (cd "${FT_DIR}" && /usr/bin/qmlscene --fullscreen "${QML}") >/tmp/factorytest_ui.log 2>&1 &
            sleep 0.5
        else
            echo "[factorytest] missing ${QML}" >>/tmp/factorytest_launch.log
            sleep 5
        fi
    fi
    sleep 1
done