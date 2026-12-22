#!/bin/sh
# TR205 battery discharge / standby power monitor
#
# Usage on device (root):
#   /mnt/sdcard/tr205/battery_monitor.sh start
#   /mnt/sdcard/tr205/battery_monitor.sh status
#   /mnt/sdcard/tr205/battery_monitor.sh stop
#   /mnt/sdcard/tr205/battery_monitor.sh report
#
# Logs:
#   /mnt/sdcard/tr205/battery_monitor.csv    raw samples (every 10s while awake)
#   /mnt/sdcard/tr205/battery_summary.txt    latest analysis / runtime estimate
#
# Notes:
#   - You can start it while USB is connected; measurement starts after unplug.
#   - Suspend freezes the script. After resume the wall-clock gap is logged as
#     GAP=... and included in the capacity-slope runtime estimate.
#   - Average-current and power numbers from current_now are instantaneous
#     load samples; the capacity-slope estimate is better for suspend standby.

BASE=${BATTERY_DIR:-/mnt/sdcard/tr205}
LOG=${BATTERY_LOG:-$BASE/battery_monitor.csv}
SUM=${BATTERY_SUM:-$BASE/battery_summary.txt}
PIDFILE=${BATTERY_PIDFILE:-/tmp/battery_monitor.pid}
STOPFILE=${BATTERY_STOPFILE:-/tmp/battery_monitor.stop}
INTERVAL=${BATTERY_INTERVAL:-10}
BAT=/sys/class/power_supply/battery
USB=/sys/class/power_supply/usb
AC=/sys/class/power_supply/ac
BL=/sys/class/backlight/backlight
HEADER='epoch,time,uptime_s,status,usb,ac,cap_pct,voltage_mV,current_mA,charge_uAh,full_uAh,temp_C,bl_power,brightness,note'

SELF=$0
case "$SELF" in
    /*) ;;
    *) SELF=$(cd "$(dirname "$0")" 2>/dev/null && pwd)/$(basename "$0") ;;
esac

is_running() {
    [ -f "$PIDFILE" ] || return 1
    _pid=$(cat "$PIDFILE" 2>/dev/null)
    [ -n "$_pid" ] || return 1
    kill -0 "$_pid" 2>/dev/null
}

write_summary() {
    [ -f "$LOG" ] || return 0
    awk -F, -v interval="$INTERVAL" -v logpath="$LOG" '
    function abs(x) { return x < 0 ? -x : x }
    function fmt_h(h,   hh, mm) {
        if (h < 0 || h > 99999) return "N/A"
        hh = int(h); mm = int((h - hh) * 60 + 0.5)
        if (mm >= 60) { hh++; mm -= 60 }
        if (hh == 0) return mm " 分钟"
        if (hh >= 48) return hh " 小时 (" sprintf("%.1f", hh / 24.0) " 天)"
        return hh " 小时 " mm " 分钟"
    }
    function fmt_dur(sec,   h, m, s) {
        sec = int(sec + 0.5)
        h = int(sec / 3600); m = int((sec % 3600) / 60); s = sec % 60
        if (h > 0) return h "小时" m "分"
        if (m > 0) return m "分" s "秒"
        return s "秒"
    }
    function pct_mah(pct) { return pct / 100.0 * full_mah }
    NR == 1 { next }
    {
        n++
        last_epoch=$1; last_iso=$2; last_up=$3; last_status=$4
        last_usb=$5; last_ac=$6; last_cap=$7; last_volt=$8; last_curr=$9
        last_charge=$10; last_full=$11; last_temp=$12
        last_blp=$13; last_bright=$14; last_note=$15
        if (last_full > 0) full_uah = last_full
        onbat = ($5 == 0 && $6 == 0)
        if (onbat) {
            onbat_n++
            if (!have_start) {
                start_epoch=$1; start_iso=$2; start_cap=$7
                start_volt=$8; start_charge=$10
                have_start=1
            }
            if (prev_onbat_epoch > 0) {
                dt = $1 - prev_onbat_epoch
                if (dt > 0) {
                    if (dt > interval * 2) {
                        gap_s += dt - interval
                        sleep_n++
                        sleep_dt += dt
                        drop = prev_onbat_cap - $7
                        if (drop > 0) sleep_drop_pct += drop
                        sleep_v_dt += (prev_onbat_volt + $8) / 2000.0 * dt
                    } else {
                        awake_dt += dt
                        awake_charge_mah += (abs(prev_onbat_curr) + abs($9)) / 2.0 * dt / 3600.0
                    }
                }
            }
            prev_onbat_epoch=$1
            prev_onbat_cap=$7
            prev_onbat_volt=$8
            prev_onbat_curr=$9
            end_epoch=$1; end_iso=$2; end_cap=$7
            end_volt=$8; end_charge=$10; end_curr=$9
            cur_abs_sum += abs($9); cur_cnt++
            volt_sum += $8; volt_cnt++
        } else {
            prev_onbat_epoch = 0
        }
    }
    END {
        if (full_uah <= 0) full_uah = 1049000
        full_mah = full_uah / 1000.0
        print "TR205 电池监测报告"
        print "生成时间: " strftime("%Y-%m-%d %H:%M:%S")
        print "日志文件: " logpath
        print "----------------------------------------"
        if (n == 0) {
            print "暂无采样数据。"
            exit
        }
        if (!have_start) {
            print "最近采样: " last_iso
            print "电池状态: " last_status "  电量=" last_cap "%  电压=" sprintf("%.2f", last_volt / 1000.0) "V  电流=" last_curr "mA  温度=" last_temp "C"
            print "当前供电: USB/AC 已连接，等待拔掉 USB 开始电池测量..."
            print "说明: 休眠时脚本暂停，唤醒后按墙钟间隔与电量差计算平均电流。"
            exit
        }
        print "最近采样: " last_iso
        print "电池状态: " last_status "  电量=" last_cap "%  电压=" sprintf("%.2f", last_volt / 1000.0) "V  电流=" last_curr "mA  温度=" last_temp "C"
        if (last_cap >= 0) {
            if (last_volt > 0)
                printf "当前瞬时功率: 约 %.1f mW\n", (last_volt / 1000.0) * abs(last_curr)
            printf "当前估算剩余电量: %.0f mAh (满电 %.0f mAh)\n", pct_mah(last_cap), full_mah
        }
        print "----------------------------------------"
        dur = end_epoch - start_epoch
        print "电池测量窗口: " start_iso " -> " end_iso
        print "测量时长: " fmt_dur(dur) " (含休眠/断档 " fmt_dur(gap_s) "，共 " (sleep_n+0) " 段)"
        print "采样行数: 总计 " n " 行，电池供电 " onbat_n " 行"
        avg_cur_samp = (cur_cnt > 0) ? cur_abs_sum / cur_cnt : 0
        avg_volt = (volt_cnt > 0) ? volt_sum / volt_cnt : 3800
        total_drop = start_cap - end_cap
        if (total_drop < 0) total_drop = 0
        printf "总电量变化: %d%% -> %d%% (下降 %d%%，约 %.1f mAh；1%% 分辨率约 %.1f mAh)\n", start_cap, end_cap, total_drop, pct_mah(total_drop), full_mah / 100.0
        rem_mah = last_cap / 100.0 * full_mah
        print "----------------------------------------"
        sleep_cur = -1
        if (sleep_dt > 0) {
            if (sleep_drop_pct > total_drop) sleep_drop_pct = total_drop
            if (sleep_drop_pct >= 1) {
                sleep_cur = pct_mah(sleep_drop_pct) / (sleep_dt / 3600.0)
                sleep_v = sleep_v_dt / sleep_dt
                printf "休眠/息屏时段: %s，电量下降 %.0f%% (约 %.1f mAh)\n", fmt_dur(sleep_dt), sleep_drop_pct, pct_mah(sleep_drop_pct)
                if (sleep_drop_pct < 5)
                    print "  置信度: 低（<5% 掉电，1% 量化误差占比很大，仅作趋势参考）"
                else if (sleep_drop_pct < 10)
                    print "  置信度: 中（建议累计休眠掉电 ≥10% 再看最终结论）"
                else
                    print "  置信度: 较高（累计休眠掉电 ≥10%，1% 约 10.5 mAh）"
                printf "  方法A 按休眠区间电量差: ~%.1f mA，平均电压 %.2f V，功率 ~%.1f mW\n", sleep_cur, sleep_v, sleep_cur * sleep_v
                printf "  按此估算满电纯休眠续航: %s%s\n", fmt_h(full_mah / sleep_cur), (sleep_drop_pct < 10 ? " (掉电<10%，误差较大)" : "")
                if (last_cap >= 0) printf "  当前 %d%% 继续纯休眠续航: %s\n", last_cap, fmt_h(rem_mah / sleep_cur)
                total_charge = pct_mah(total_drop)
                sub_charge = total_charge - awake_charge_mah
                printf "  方法B 总掉电 %.1f mAh - 亮屏实测 ∫|I|dt %.1f mAh = %.1f mAh\n", total_charge, awake_charge_mah, sub_charge
                if (sub_charge > 0.05) {
                    sub_cur = sub_charge / (sleep_dt / 3600.0)
                    lo = sleep_cur < sub_cur ? sleep_cur : sub_cur
                    hi = sleep_cur > sub_cur ? sleep_cur : sub_cur
                    printf "  扣除亮屏能耗后休眠平均电流: ~%.1f mA，两方法范围 %.1f ~ %.1f mA\n", sub_cur, lo, hi
                } else {
                    print "  扣除亮屏实测能耗后余量不足/为负：总掉电尚未跨过量化台阶，需更多休眠掉电"
                }
            } else {
                printf "休眠/息屏时段: %s，但电量尚未下降 1%%（继续等待；建议累计休眠掉电 ≥5~10%% 再计算）\n", fmt_dur(sleep_dt)
            }
        } else {
            print "休眠/息屏时段: 未检测到"
        }
        print "----------------------------------------"
        awake_drop = total_drop - sleep_drop_pct
        if (awake_drop < 0) awake_drop = 0
        if (awake_dt > 0) {
            printf "唤醒/亮屏时段: %s，电量下降 %.0f%% (约 %.1f mAh)\n", fmt_dur(awake_dt), awake_drop, pct_mah(awake_drop)
            printf "  电流采样均值 %.1f mA (瞬时样本)，平均电压 %.2f V，功率 ~%.1f mW\n", avg_cur_samp, avg_volt / 1000.0, (avg_volt / 1000.0) * avg_cur_samp
            printf "  亮屏段实测电荷 ∫|I|dt: %.1f mAh (已用于从总掉电中扣除)\n", awake_charge_mah
            if (avg_cur_samp > 0.5 && last_cap >= 0)
                print "  按瞬时电流估算当前剩余续航(亮屏): " fmt_h(rem_mah / avg_cur_samp)
            if (awake_dt >= 60 && awake_drop >= 1) {
                wake_cur = pct_mah(awake_drop) / (awake_dt / 3600.0)
                printf "  按容量斜率平均电流: %.1f mA，功率 ~%.1f mW\n", wake_cur, wake_cur * (avg_volt / 1000.0)
                if (last_cap >= 0)
                    print "  按容量斜率估算当前剩余续航(亮屏): " fmt_h(rem_mah / wake_cur)
            } else {
                print "  按容量斜率平均电流: 暂不可用 (需至少 1% 电量下降)"
            }
        } else {
            print "唤醒/亮屏时段: 未检测到（全程基本处于休眠/息屏）"
        }
        print "----------------------------------------"
        if (last_usb == 0 && last_ac == 0)
            print "当前供电: 电池 (USB/AC 已断开)"
        else
            print "当前供电: USB/AC 已连接 (测量窗口仍只统计电池供电时段)"
        print "说明: 休眠时脚本暂停，唤醒后按墙钟间隔与电量差计算平均电流；"
        print "      休眠与亮屏时段分开估算，1% 电量分辨率会带来约 ±0.5% 误差。"
    }' "$LOG" > "$SUM" 2>/dev/null || true
}

sample_once() {
    epoch=$(date +%s)
    iso=$(date '+%Y-%m-%dT%H:%M:%S')
    read up _ < /proc/uptime
    up=${up%%.*}

    status=$(cat "$BAT/status" 2>/dev/null)
    cap=$(cat "$BAT/capacity" 2>/dev/null)
    volt=$(cat "$BAT/voltage_now" 2>/dev/null)
    curr=$(cat "$BAT/current_now" 2>/dev/null)
    charge=$(cat "$BAT/charge_counter" 2>/dev/null)
    full=$(cat "$BAT/charge_full" 2>/dev/null)
    temp=$(cat "$BAT/temp" 2>/dev/null)
    usb=$(cat "$USB/online" 2>/dev/null)
    ac=$(cat "$AC/online" 2>/dev/null)
    blp=$(cat "$BL/bl_power" 2>/dev/null)
    bright=$(cat "$BL/brightness" 2>/dev/null)

    : "${status:=unknown}" "${cap:=-1}" "${volt:=0}" "${curr:=0}"
    : "${charge:=-1}" "${full:=-1}" "${temp:=0}" "${usb:=-1}" "${ac:=-1}"
    : "${blp:=-1}" "${bright:=-1}"

    volt_mv=$((volt / 1000))
    curr_ma=$((curr / 1000))
    temp_i=$((temp / 10))
    temp_d=$((temp % 10))
    [ "$temp" -lt 0 ] 2>/dev/null && temp_d=$((-temp_d))
    temp_c="${temp_i}.${temp_d}"

    note=""
    if [ -n "$prev_epoch" ]; then
        gap=$((epoch - prev_epoch))
        if [ "$gap" -gt $((INTERVAL * 2)) ]; then
            note="GAP=${gap}s"
        fi
    fi
    if [ -n "$prev_plug" ]; then
        case "$prev_plug" in
            1:*) if [ "$usb" = "0" ] && [ "$ac" = "0" ]; then
                     note="${note:+$note;}UNPLUG"
                 fi ;;
            0:*) if [ "$usb" = "1" ] || [ "$ac" = "1" ]; then
                     note="${note:+$note;}PLUG"
                 fi ;;
        esac
    fi
    prev_epoch=$epoch
    prev_plug="$usb:$ac"

    printf '%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\n' \
        "$epoch" "$iso" "$up" "$status" "$usb" "$ac" "$cap" "$volt_mv" \
        "$curr_ma" "$charge" "$full" "$temp_c" "$blp" "$bright" "$note" >> "$LOG"
}

run_monitor() {
    mkdir -p "$BASE"
    echo $$ > "$PIDFILE"
    STOP=0
    trap 'STOP=1' TERM INT HUP
    [ -f "$LOG" ] || printf '%s\n' "$HEADER" > "$LOG"
    prev_epoch=""
    prev_plug=""
    n=0
    while :; do
        sample_once
        write_summary
        n=$((n + 1))
        [ $((n % 6)) -eq 0 ] && sync
        i=0
        while [ "$i" -lt "$INTERVAL" ]; do
            if [ "$STOP" = "1" ]; then break; fi
            if [ -f "$STOPFILE" ]; then STOP=1; break; fi
            sleep 1
            i=$((i + 1))
        done
        [ "$STOP" = "1" ] && break
    done
    write_summary
    rm -f "$PIDFILE" "$STOPFILE"
}

start_monitor() {
    mkdir -p "$BASE"
    if is_running; then
        echo "battery_monitor already running (pid $(cat "$PIDFILE"))"
        return 0
    fi
    rm -f "$STOPFILE" "$PIDFILE"
    [ -f "$LOG" ] && mv -f "$LOG" "$LOG.prev"
    [ -f "$SUM" ] && mv -f "$SUM" "$SUM.prev"
    printf '%s\n' "$HEADER" > "$LOG"
    start-stop-daemon -b -S -x "$SELF" -- run
    i=0
    while [ ! -s "$PIDFILE" ] && [ "$i" -lt 50 ]; do
        sleep 0.1
        i=$((i + 1))
    done
    if is_running; then
        echo "battery_monitor started (pid $(cat "$PIDFILE"))"
        echo "log=$LOG"
        echo "summary=$SUM"
    else
        echo "battery_monitor failed to start"
        return 1
    fi
}

stop_monitor() {
    if ! is_running; then
        echo "battery_monitor not running"
        rm -f "$STOPFILE" "$PIDFILE"
        return 0
    fi
    touch "$STOPFILE"
    i=0
    while is_running && [ "$i" -lt 80 ]; do
        sleep 0.1
        i=$((i + 1))
    done
    if is_running; then
        kill "$(cat "$PIDFILE")" 2>/dev/null
        sleep 0.5
    fi
    echo "battery_monitor stopped"
    write_summary
    cat "$SUM"
}

case "${1:-run}" in
    start)  start_monitor ;;
    stop)   stop_monitor ;;
    status)
        if is_running; then
            echo "running (pid $(cat "$PIDFILE"))"
        else
            echo "not running"
        fi
        write_summary
        [ -f "$SUM" ] && cat "$SUM"
        ;;
    report)
        write_summary
        [ -f "$SUM" ] && cat "$SUM"
        ;;
    run)    run_monitor ;;
    *)
        echo "Usage: $0 {start|stop|status|report}" >&2
        exit 2
        ;;
esac