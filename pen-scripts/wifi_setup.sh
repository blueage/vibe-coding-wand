#!/bin/sh
# /userdata/vibewand/wifi_setup.sh — One-command LAN Wi-Fi Provisioning Helper for TR205
# Usage: sh /userdata/vibewand/wifi_setup.sh "<SSID>" "<PASSWORD>" [OPTIONAL_HOST_IP]

set -e
export PATH=/usr/sbin:/usr/bin:/sbin:/bin

SSID="$1"
PASS="$2"
HOST_IP="$3"

if [ -z "${SSID}" ]; then
    echo "Usage: $0 <WIFI_SSID> [WIFI_PASSWORD] [OPTIONAL_HOST_IP]"
    exit 1
fi

mkdir -p /userdata/cfg /userdata/vibewand
CONF=/userdata/cfg/wpa_supplicant.conf

# Escape double quotes and backslashes safely
ESC_SSID=$(printf '%s' "${SSID}" | sed 's/\\/\\\\/g; s/"/\\"/g')
ESC_PASS=$(printf '%s' "${PASS}" | sed 's/\\/\\\\/g; s/"/\\"/g')

if [ -z "${PASS}" ]; then
    cat >"${CONF}" <<EOF
ctrl_interface=/var/run/wpa_supplicant
ap_scan=1
update_config=1

network={
    ssid="${ESC_SSID}"
    key_mgmt=NONE
}
EOF
else
    cat >"${CONF}" <<EOF
ctrl_interface=/var/run/wpa_supplicant
ap_scan=1
update_config=1

network={
    ssid="${ESC_SSID}"
    psk="${ESC_PASS}"
    key_mgmt=WPA-PSK
    proto=WPA RSN
    pairwise=CCMP TKIP
    group=CCMP TKIP
}
EOF
fi
chmod 600 "${CONF}"

if [ -n "${HOST_IP}" ]; then
    cat >/userdata/vibewand/config.json <<EOF
{
  "host_ips": ["${HOST_IP}"],
  "port": 8766
}
EOF
    echo "[wifi] Updated /userdata/vibewand/config.json with host IP ${HOST_IP}"
fi

echo "[wifi] Connecting wlan0 to SSID: ${SSID} ..."
mkdir -p /var/run/wpa_supplicant 2>/dev/null || true
ifconfig wlan0 up 2>/dev/null || ip link set wlan0 up 2>/dev/null || true
wpa_cli -i wlan0 disconnect >/dev/null 2>&1 || true
killall -q wpa_supplicant 2>/dev/null || true
sleep 0.5

# TR205 的 cywdhd 驱动需显式指定 nl80211；不写时可能选到 wext 而关联失败
if ! wpa_supplicant -B -D nl80211 -i wlan0 -c "${CONF}" 2>/dev/null; then
    echo "[wifi][WARN] -D nl80211 启动失败，回退 wext 驱动" >&2
    if ! wpa_supplicant -B -D wext -i wlan0 -c "${CONF}"; then
        echo "[wifi][FAIL] wpa_supplicant 启动失败（nl80211 与 wext 均失败）"
        echo "[wifi] 请检查 wlan0 是否被占用：killall wpa_supplicant 后重试。"
        exit 1
    fi
fi

# Wait up to 20s for WPA COMPLETED state
i=0
STATE=""
while [ $i -lt 40 ]; do
    STATE=$(wpa_cli -i wlan0 status 2>/dev/null | grep "^wpa_state=" | cut -d= -f2)
    if [ "${STATE}" = "COMPLETED" ]; then
        break
    fi
    sleep 0.5
    i=$((i + 1))
done

if [ "${STATE}" != "COMPLETED" ]; then
    echo "[wifi][FAIL] WPA state=${STATE:-unknown} (期望 COMPLETED)"
    echo "[wifi] 常见原因：密码错误(大小写敏感) / SSID 拼写 / AP 开启了 MAC 过滤。"
    echo "[wifi] 若日志出现 reason=WRONG_KEY，请核对密码后重试。"
    exit 1
fi

echo "[wifi] Requesting DHCP lease on wlan0..."
killall -q udhcpc 2>/dev/null || true
udhcpc -i wlan0 -n -q -t 15 || dhcpcd wlan0 || true

# 注意：grep 无匹配时返回 1，在 set -e 下会让脚本直接退出，
# 因此命令替换必须带 || true，且兼容 BusyBox 两种输出格式。
IP_INFO=$(ifconfig wlan0 2>/dev/null | grep -E 'inet (addr:)?[0-9]' || true)
[ -n "${IP_INFO}" ] || IP_INFO=$(ip addr show wlan0 2>/dev/null | grep 'inet ' || true)
if [ -z "${IP_INFO}" ]; then
    echo "[wifi][FAIL] 已关联 ${SSID} 但未取得 IP（DHCP 失败）。"
    exit 1
fi

echo "[wifi] Connected! ${IP_INFO}"
echo "[wifi] vibewandd will auto-discover PC host via UDP :8767 or /userdata/vibewand/config.json."
