#!/bin/sh
# TR205 WiFi client ensure script
# Starts wpa_supplicant if needed, waits for association, and ensures a DHCP
# lease/default route on wlan0. Safe to run repeatedly (boot, resume, manual).
#
# Credentials live in /userdata/cfg/wpa_supplicant.conf (not in this script).

IF=wlan0
CONF=${WIFI_CONF:-/userdata/cfg/wpa_supplicant.conf}
LOG=${WIFI_LOG:-/tmp/wifi_connect.log}
LOCKDIR=/tmp/wifi_connect.lock

log() {
    echo "$(date '+%Y-%m-%d %H:%M:%S') $*" >> "$LOG"
}

if [ ! -f "$CONF" ]; then
    mkdir -p "$(dirname "$CONF")" 2>/dev/null || true
    cat > "$CONF" <<'CONF_EOF'
ctrl_interface=/var/run/wpa_supplicant
update_config=1
country=CN
CONF_EOF
    log "created minimal $CONF"
fi

# Serialize concurrent invocations (boot + resume).
i=0
while ! mkdir "$LOCKDIR" 2>/dev/null; do
    i=$((i + 1))
    if [ "$i" -gt 150 ]; then
        rm -rf "$LOCKDIR"
        mkdir "$LOCKDIR" 2>/dev/null || exit 0
        break
    fi
    sleep 0.1
done
trap 'rmdir "$LOCKDIR" 2>/dev/null' EXIT INT TERM HUP

# Wait for WiFi driver/module at boot (S66 may run slightly after launcher).
i=0
while [ ! -d "/sys/class/net/$IF" ] && [ "$i" -lt 200 ]; do
    sleep 0.1
    i=$((i + 1))
done
if [ ! -d "/sys/class/net/$IF" ]; then
    log "interface $IF not found"
    exit 1
fi

ip link set "$IF" up 2>>"$LOG"

# Start wpa_supplicant if not running; driver suspend/resume keeps association.
if ! pidof wpa_supplicant >/dev/null 2>&1; then
    mkdir -p /var/run/wpa_supplicant
    rm -f "/var/run/wpa_supplicant/$IF"
    log "starting wpa_supplicant"
    wpa_supplicant -B -i "$IF" -c "$CONF" -D nl80211,wext \
        -f /tmp/wpa.log >>"$LOG" 2>&1
fi

# Wait for association (max 15s; usually instant if already connected).
i=0
state=""
while [ "$i" -lt 75 ]; do
    state=$(wpa_cli -i "$IF" status 2>/dev/null | sed -n 's/^wpa_state=//p')
    [ "$state" = "COMPLETED" ] && break
    sleep 0.2
    i=$((i + 1))
done

# Check for usable DHCP address (ignore link-local 169.254.x.x) and default route.
need_dhcp=0
ip -4 addr show dev "$IF" 2>/dev/null | grep -q 'inet ' || need_dhcp=1
ip -4 addr show dev "$IF" 2>/dev/null | grep -q 'inet 169\.254\.' && need_dhcp=1
ip route 2>/dev/null | grep -q "^default .*dev $IF" || need_dhcp=1

if [ "$need_dhcp" = "1" ] && [ "$state" = "COMPLETED" ]; then
    log "requesting DHCP (state=$state)"
    if pidof dhcpcd >/dev/null 2>&1; then
        dhcpcd -n "$IF" >>"$LOG" 2>&1
    else
        start-stop-daemon -b -S -x /sbin/dhcpcd -- -f /etc/dhcpcd.conf >>"$LOG" 2>&1
    fi
    i=0
    while [ "$i" -lt 100 ]; do
        ip route 2>/dev/null | grep -q "^default .*dev $IF" && break
        sleep 0.2
        i=$((i + 1))
    done
fi

# Lower WiFi latency/throughput hiccups for live voice streaming.
command -v iw >/dev/null 2>&1 && iw dev "$IF" set power_save off 2>/dev/null || true

final_state=$(wpa_cli -i "$IF" status 2>/dev/null | sed -n 's/^wpa_state=//p')
ip_addr=$(ip -4 addr show dev "$IF" 2>/dev/null | sed -n 's/.*inet \([0-9.]*\).*/\1/p' | head -n 1)
log "done wpa_state=$final_state ip=${ip_addr:-none}"

# Warm the Tailscale path/wireguard session in the background so the first
# Hermes request after wake does not hit a cold SOCKS dial timeout.
TS_BIN=/mnt/sdcard/tr205/tailscale/tailscale
if [ "$final_state" = "COMPLETED" ] && [ -n "$ip_addr" ] && \
   [ -x "$TS_BIN" ] && pidof tailscaled >/dev/null 2>&1; then
    ( "$TS_BIN" --socket=/tmp/tailscaled.sock ping --c=1 --timeout=5s 100.77.77.100 \
        >>/tmp/tailscale_warm.log 2>&1 ) &
fi
[ "$final_state" = "COMPLETED" ] && [ -n "$ip_addr" ]