#!/usr/bin/env python3
"""Render a self-contained HTML battery snapshot report from uploaded logs.

Usage:
  scripts/make_battery_report.py \
      [--csv measurements/uploads/battery_monitor.csv] \
      [--summary measurements/uploads/battery_summary.txt] \
      [--out measurements/battery_report.html]
"""
import argparse
import csv
import datetime
import html
import json
import os
import pathlib
import time

ROOT = pathlib.Path(__file__).resolve().parent.parent


def read_rows(csv_path):
    rows = []
    if not os.path.exists(csv_path):
        return rows
    with open(csv_path, newline="", encoding="utf-8", errors="replace") as f:
        for r in csv.DictReader(f):
            def num(key, default=0.0):
                try:
                    return float(r.get(key, default))
                except (TypeError, ValueError):
                    return default
            rows.append({
                "epoch": num("epoch"),
                "time": r.get("time", ""),
                "uptime_s": num("uptime_s"),
                "status": r.get("status", ""),
                "usb": num("usb"),
                "ac": num("ac"),
                "cap": num("cap_pct", -1),
                "volt_mv": num("voltage_mV"),
                "curr_ma": num("current_mA"),
                "charge_uah": num("charge_uAh"),
                "full_uah": num("full_uAh", 1049000),
                "temp_c": r.get("temp_C", ""),
                "bl_power": num("bl_power"),
                "brightness": num("brightness"),
                "note": r.get("note", ""),
            })
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--csv", default=str(ROOT / "measurements" / "uploads" / "battery_monitor.csv"))
    ap.add_argument("--summary", default=str(ROOT / "measurements" / "uploads" / "battery_summary.txt"))
    ap.add_argument("--out", default=str(ROOT / "measurements" / "battery_report.html"))
    args = ap.parse_args()

    rows = read_rows(args.csv)
    summary_text = ""
    if os.path.exists(args.summary):
        summary_text = pathlib.Path(args.summary).read_text(encoding="utf-8", errors="replace")
    raw_csv = ""
    if os.path.exists(args.csv):
        raw_csv = pathlib.Path(args.csv).read_text(encoding="utf-8", errors="replace")

    now = time.strftime("%Y-%m-%d %H:%M:%S")
    mtime = ""
    if os.path.exists(args.csv):
        mtime = time.strftime("%Y-%m-%d %H:%M:%S", time.localtime(os.path.getmtime(args.csv)))

    data_json = json.dumps(rows, ensure_ascii=False).replace("<", "\\u003c")
    raw_json = json.dumps(raw_csv, ensure_ascii=False).replace("<", "\\u003c")
    summary_html = html.escape(summary_text)
    meta = {
        "generated_at": now,
        "upload_time": mtime,
        "source": os.path.relpath(args.csv, ROOT),
        "count": len(rows),
    }
    meta_json = json.dumps(meta, ensure_ascii=False)

    page = HTML_TEMPLATE
    page = page.replace("__DATA_JSON__", data_json)
    page = page.replace("__RAW_CSV_JSON__", raw_json)
    page = page.replace("__SUMMARY_HTML__", summary_html)
    page = page.replace("__META_JSON__", meta_json)
    page = page.replace("__SOURCE_PATH__", html.escape(meta["source"]))

    out_path = pathlib.Path(args.out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(page, encoding="utf-8")
    print(f"wrote {out_path} ({out_path.stat().st_size} bytes, {len(rows)} rows)")


HTML_TEMPLATE = r"""<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>TR205 电池监测快照</title>
<style>
  :root {
    --bg: #06070A;
    --panel: #0F141D;
    --panel2: #141B27;
    --border: #202A3A;
    --text: #E6ECF5;
    --muted: #8492A8;
    --faint: #566173;
    --cyan: #00B8FC;
    --green: #2ECC8F;
    --amber: #F5B841;
    --red: #EB5757;
    --purple: #A78BFA;
  }
  * { box-sizing: border-box; }
  html, body { margin: 0; padding: 0; background: var(--bg); color: var(--text); }
  body {
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", "Noto Sans SC",
                 "PingFang SC", "Microsoft YaHei", sans-serif;
    font-size: 14px;
    line-height: 1.5;
    padding: 20px 16px 48px;
  }
  .wrap { max-width: 1120px; margin: 0 auto; }
  header {
    display: flex; flex-wrap: wrap; align-items: flex-start;
    justify-content: space-between; gap: 12px; margin-bottom: 18px;
  }
  h1 { margin: 0 0 4px; font-size: 22px; font-weight: 700; letter-spacing: .3px; }
  .sub { color: var(--muted); font-size: 12px; }
  .pill {
    display: inline-flex; align-items: center; gap: 6px;
    border: 1px solid var(--border); background: var(--panel);
    border-radius: 999px; padding: 5px 11px; font-size: 12px; color: var(--muted);
    white-space: nowrap;
  }
  .pill .dot { width: 7px; height: 7px; border-radius: 50%; background: var(--faint); }
  .pill.battery { color: var(--green); border-color: #1D4D3A; background: #0D211A; }
  .pill.battery .dot { background: var(--green); box-shadow: 0 0 8px var(--green); }
  .pill.usb { color: var(--cyan); border-color: #15415A; background: #0B1D29; }
  .pill.usb .dot { background: var(--cyan); }
  .cards {
    display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr));
    gap: 10px; margin-bottom: 16px;
  }
  .card {
    background: linear-gradient(180deg, var(--panel2), var(--panel));
    border: 1px solid var(--border); border-radius: 12px; padding: 12px 14px;
  }
  .card .label { color: var(--muted); font-size: 11px; margin-bottom: 6px; }
  .card .value { font-size: 21px; font-weight: 700; letter-spacing: .2px; }
  .card .value small { font-size: 12px; font-weight: 500; color: var(--muted); margin-left: 3px; }
  .card .hint { margin-top: 4px; font-size: 11px; color: var(--faint); }
  .card .bar { height: 5px; border-radius: 3px; background: #1A2230; margin-top: 8px; overflow: hidden; }
  .card .bar > i { display: block; height: 100%; border-radius: 3px; background: var(--green); }
  .panel {
    background: var(--panel); border: 1px solid var(--border);
    border-radius: 12px; padding: 14px; margin-bottom: 16px;
  }
  .panel-head {
    display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between;
    gap: 10px; margin-bottom: 10px;
  }
  .panel-title { font-size: 14px; font-weight: 700; }
  .tabs { display: inline-flex; background: #0A0E15; border: 1px solid var(--border); border-radius: 8px; padding: 2px; }
  .tabs button {
    border: 0; background: transparent; color: var(--muted); padding: 5px 11px;
    font-size: 12px; border-radius: 6px; cursor: pointer; font-family: inherit;
  }
  .tabs button.active { background: #1B2A3A; color: var(--text); }
  .legend { display: flex; flex-wrap: wrap; gap: 14px; font-size: 11px; color: var(--muted); margin-bottom: 4px; }
  .legend span { display: inline-flex; align-items: center; gap: 5px; }
  .legend i { width: 12px; height: 3px; border-radius: 2px; display: inline-block; }
  .chart-wrap { position: relative; }
  svg.chart { width: 100%; height: auto; display: block; }
  .tooltip {
    position: absolute; pointer-events: none; display: none; z-index: 10;
    background: rgba(10, 14, 21, .96); border: 1px solid #314157; border-radius: 8px;
    padding: 8px 10px; font-size: 11px; line-height: 1.6; color: var(--text);
    box-shadow: 0 8px 24px rgba(0,0,0,.45); min-width: 150px;
  }
  .tooltip b { color: #fff; }
  .tooltip .row { display: flex; justify-content: space-between; gap: 12px; }
  .tooltip .k { color: var(--muted); }
  .table-wrap { max-height: 420px; overflow: auto; border: 1px solid var(--border); border-radius: 10px; }
  table { width: 100%; border-collapse: collapse; font-size: 12px; }
  th, td { padding: 7px 10px; text-align: right; white-space: nowrap; }
  th {
    position: sticky; top: 0; background: #101621; color: var(--muted);
    font-weight: 600; border-bottom: 1px solid var(--border); z-index: 1;
  }
  td { border-bottom: 1px solid #161E2B; font-variant-numeric: tabular-nums; }
  th:first-child, td:first-child { text-align: left; }
  tr.onbat td { background: rgba(46, 204, 143, .045); }
  tr:last-child td { border-bottom: 0; }
  .tag { display: inline-block; padding: 1px 6px; border-radius: 4px; font-size: 10px; margin-left: 4px; }
  .tag.gap { color: var(--amber); background: #2A2513; }
  .tag.unplug { color: var(--green); background: #123326; }
  .tag.plug { color: var(--cyan); background: #0D1E2B; }
  .summary-pre {
    margin: 0; padding: 12px; background: #090C12; border: 1px solid var(--border);
    border-radius: 8px; color: #B9C4D4; font-size: 12px; line-height: 1.65;
    white-space: pre-wrap; word-break: break-word; font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace;
  }
  .btn {
    border: 1px solid #2A374A; background: #121A26; color: var(--text);
    border-radius: 8px; padding: 6px 11px; font-size: 12px; cursor: pointer;
    font-family: inherit;
  }
  .btn:hover { background: #1A2535; }
  footer { color: var(--faint); font-size: 11px; text-align: center; margin-top: 24px; line-height: 1.8; }
  details > summary { cursor: pointer; color: var(--muted); font-size: 12px; margin-bottom: 8px; }
  .empty { padding: 28px; text-align: center; color: var(--muted); font-size: 12px; }
  @media (max-width: 560px) {
    body { padding: 14px 10px 36px; }
    h1 { font-size: 18px; }
    .card .value { font-size: 18px; }
  }
</style>
</head>
<body>
<div class="wrap">
  <header>
    <div>
      <h1>TR205 电池监测快照</h1>
      <div class="sub">数据文件 __SOURCE_PATH__ · 上报时间 <span id="uploadTime">--</span> · 页面生成 <span id="genTime">--</span></div>
    </div>
    <div id="statusPill" class="pill"><span class="dot"></span><span id="statusText">读取中</span></div>
  </header>

  <div class="cards">
    <div class="card">
      <div class="label">当前电量</div>
      <div class="value"><span id="cardCap">--</span><small>%</small></div>
      <div class="bar"><i id="capBar" style="width:0%"></i></div>
      <div class="hint" id="capHint">--</div>
    </div>
    <div class="card">
      <div class="label">最新电压</div>
      <div class="value"><span id="cardVolt">--</span><small>V</small></div>
      <div class="hint" id="voltHint">--</div>
    </div>
    <div class="card">
      <div class="label">当前电流 / 功率</div>
      <div class="value"><span id="cardCurr">--</span><small>mA</small></div>
      <div class="hint" id="powerHint">--</div>
    </div>
    <div class="card">
      <div class="label">电池供电均值</div>
      <div class="value"><span id="cardAvgCurr">--</span><small>mA</small></div>
      <div class="hint" id="avgHint">--</div>
    </div>
    <div class="card">
      <div class="label">亮屏续航估算</div>
      <div class="value" id="cardRuntime" style="font-size:18px">--</div>
      <div class="hint" id="runtimeHint">--</div>
    </div>
    <div class="card">
      <div class="label">电池供电窗口</div>
      <div class="value" id="cardWindow" style="font-size:18px">--</div>
      <div class="hint" id="windowHint">--</div>
    </div>
    <div class="card">
      <div class="label">休眠平均电流（扣除亮屏）</div>
      <div class="value"><span id="cardSleepCurr">--</span><small>mA</small></div>
      <div class="hint" id="sleepHint">--</div>
    </div>
    <div class="card">
      <div class="label">累计休眠掉电</div>
      <div class="value"><span id="cardSleepDrop">--</span><small>%</small></div>
      <div class="hint" id="sleepDropHint">--</div>
    </div>
  </div>

  <div class="panel">
    <div class="panel-head">
      <div class="panel-title">电压 / 电流曲线</div>
      <div class="tabs" id="modeTabs">
        <button data-mode="battery" class="active">电池供电段</button>
        <button data-mode="all">全部记录</button>
      </div>
    </div>
    <div class="legend">
      <span><i style="background:var(--cyan)"></i>电压 (V)</span>
      <span><i style="background:var(--green)"></i>电流 |mA| (右轴)</span>
      <span><i style="background:rgba(245,184,65,.5); height:10px; width:10px; border-radius:2px"></i>背光关闭</span>
    </div>
    <div class="chart-wrap" id="chart1Wrap">
      <svg class="chart" id="chart1" viewBox="0 0 900 300" preserveAspectRatio="xMidYMid meet"></svg>
      <div class="tooltip" id="tip1"></div>
    </div>
  </div>

  <div class="panel">
    <div class="panel-head">
      <div class="panel-title">功率曲线 (mW)</div>
      <div class="sub" id="powerSub"></div>
    </div>
    <div class="legend">
      <span><i style="background:var(--amber)"></i>瞬时功率 V × |I|</span>
    </div>
    <div class="chart-wrap" id="chart2Wrap">
      <svg class="chart" id="chart2" viewBox="0 0 900 240" preserveAspectRatio="xMidYMid meet"></svg>
      <div class="tooltip" id="tip2"></div>
    </div>
  </div>

  <div class="panel">
    <div class="panel-head">
      <div class="panel-title">采样记录 <span class="sub" id="tableCount"></span></div>
      <button class="btn" id="downloadCsv">下载原始 CSV</button>
    </div>
    <div class="table-wrap">
      <table>
        <thead>
          <tr>
            <th>时间</th><th>状态</th><th>USB</th><th>电量%</th><th>电压 V</th>
            <th>电流 mA</th><th>功率 mW</th><th>背光</th><th>备注</th>
          </tr>
        </thead>
        <tbody id="tbody"></tbody>
      </table>
    </div>
  </div>

  <div class="panel">
    <div class="panel-head"><div class="panel-title">端侧摘要</div></div>
    <details open>
      <summary>battery_summary.txt</summary>
      <pre class="summary-pre">__SUMMARY_HTML__</pre>
    </details>
  </div>

  <footer>
    数据来自设备解锁时通过 WiFi 自动上报的快照。<br>
    电量分辨率 1% ≈ 10.5 mAh；休眠掉电不足 5% 仅作趋势参考，建议累计 ≥10% 再下结论。<br>
    方法 A：休眠区间前后电量差 ÷ 休眠时长；方法 B：总掉电扣除亮屏段 ∫|I|dt 后再 ÷ 休眠时长。
  </footer>
</div>

<script>
const ROWS = __DATA_JSON__;
const RAW_CSV = __RAW_CSV_JSON__;
const META = __META_JSON__;

let mode = "battery";

function $(id) { return document.getElementById(id); }
function pad2(n) { return n < 10 ? "0" + n : "" + n; }
function fmtTime(epoch, str) {
  if (str && str.length >= 19) return str.slice(11, 19);
  const d = new Date(epoch * 1000);
  return pad2(d.getHours()) + ":" + pad2(d.getMinutes()) + ":" + pad2(d.getSeconds());
}
function fmtDuration(sec) {
  sec = Math.max(0, Math.round(sec));
  const h = Math.floor(sec / 3600), m = Math.floor((sec % 3600) / 60), s = sec % 60;
  if (h > 0) return h + " 小时 " + m + " 分";
  if (m > 0) return m + " 分 " + s + " 秒";
  return s + " 秒";
}
function fmtHM(hours) {
  if (!isFinite(hours) || hours <= 0 || hours > 9999) return "N/A";
  const h = Math.floor(hours), m = Math.round((hours - h) * 60);
  return (m === 60 ? (h + 1) + " 小时 0 分" : h + " 小时 " + m + " 分");
}
function powerOf(r) { return r.volt_mv / 1000 * Math.abs(r.curr_ma); }
function isOnBat(r) { return r.usb === 0 && r.ac === 0; }

const onbat = ROWS.filter(isOnBat);
const latest = ROWS.length ? ROWS[ROWS.length - 1] : null;

function analyzeSleep() {
  const segs = [];
  let cur = [];
  for (const r of ROWS) {
    if (isOnBat(r)) {
      cur.push(r);
    } else if (cur.length) {
      segs.push(cur); cur = [];
    }
  }
  if (cur.length) segs.push(cur);
  let sleepDt = 0, sleepGaps = 0, sleepDrop = 0, awakeDt = 0, awakeCharge = 0, totalDropPct = 0;
  const fullMah = 1049;
  for (const seg of segs) {
    let drop = seg[0].cap - seg[seg.length - 1].cap;
    if (drop > 0) totalDropPct += drop;
    for (let i = 1; i < seg.length; i++) {
      const a = seg[i - 1], b = seg[i];
      const dt = b.epoch - a.epoch;
      if (!(dt > 0)) continue;
      if (dt > 20) {
        sleepDt += dt; sleepGaps++;
        const d = a.cap - b.cap;
        if (d > 0) sleepDrop += d;
      } else {
        awakeDt += dt;
        awakeCharge += (Math.abs(a.curr_ma) + Math.abs(b.curr_ma)) / 2 * dt / 3600;
      }
    }
  }
  let sleepCurGap = null, sleepCurSub = null;
  if (sleepDt > 0 && sleepDrop >= 1) {
    sleepCurGap = (sleepDrop / 100 * fullMah) / (sleepDt / 3600);
    const subCharge = totalDropPct / 100 * fullMah - awakeCharge;
    if (subCharge > 0.05) sleepCurSub = subCharge / (sleepDt / 3600);
  }
  return { sleepDt, sleepGaps, sleepDrop, awakeDt, awakeCharge, totalDropPct, sleepCurGap, sleepCurSub };
}

function updateCards() {
  $("genTime").textContent = META.generated_at || "--";
  $("uploadTime").textContent = META.upload_time || "--";
  const pill = $("statusPill");
  if (!latest) {
    $("statusText").textContent = "暂无数据";
    pill.className = "pill";
    return;
  }
  const onBattery = isOnBat(latest);
  pill.className = "pill " + (onBattery ? "battery" : "usb");
  $("statusText").textContent = onBattery
    ? ("电池供电中 · " + latest.status)
    : ("USB 已连接 · " + latest.status);

  $("cardCap").textContent = latest.cap >= 0 ? latest.cap : "--";
  $("capBar").style.width = Math.max(0, Math.min(100, latest.cap)) + "%";
  $("capBar").style.background = latest.cap <= 20 ? "var(--red)" : "var(--green)";
  $("capHint").textContent = latest.cap >= 0
    ? ("约 " + Math.round(latest.cap / 100 * 1049) + " / 1049 mAh")
    : "";
  $("cardVolt").textContent = (latest.volt_mv / 1000).toFixed(2);
  $("voltHint").textContent = "最新采样 " + fmtTime(latest.epoch, latest.time) +
    " · " + latest.temp_c + "°C";
  $("cardCurr").textContent = Math.abs(latest.curr_ma).toFixed(0);
  $("powerHint").textContent = "约 " + powerOf(latest).toFixed(1) + " mW" +
    (latest.curr_ma < 0 ? " · 放电" : "");

  if (onbat.length) {
    const first = onbat[0], last = onbat[onbat.length - 1];
    let curSum = 0, voltSum = 0, pSum = 0;
    onbat.forEach(r => {
      const c = Math.abs(r.curr_ma);
      curSum += c; voltSum += r.volt_mv; pSum += r.volt_mv / 1000 * c;
    });
    const avgCur = curSum / onbat.length;
    const avgVolt = voltSum / onbat.length / 1000;
    const avgPower = pSum / onbat.length;
    const dur = Math.max(0, last.epoch - first.epoch);
    $("cardAvgCurr").textContent = avgCur.toFixed(1);
    $("avgHint").textContent = avgPower.toFixed(1) + " mW · 平均 " + avgVolt.toFixed(2) + " V";
    const remMah = (last.cap >= 0 ? last.cap : 0) / 100 * 1049;
    $("cardRuntime").textContent = avgCur > 0.5 ? ("≈ " + fmtHM(remMah / avgCur)) : "N/A";
    $("runtimeHint").textContent = "按瞬时电流均值 · 当前 " +
      (last.cap >= 0 ? last.cap + "%" : "--");
    $("cardWindow").textContent = fmtDuration(dur);
    $("windowHint").textContent = "电池供电样本 " + onbat.length + " / 总 " + ROWS.length +
      " · 起点 " + fmtTime(first.epoch, first.time);
    $("powerSub").textContent = "电池供电均值 " + avgPower.toFixed(1) + " mW";
  } else {
    $("cardAvgCurr").textContent = "--";
    $("avgHint").textContent = "尚未检测到电池供电数据";
    $("cardRuntime").textContent = "--";
    $("runtimeHint").textContent = "等待拔掉 USB 开始测量";
    $("cardWindow").textContent = "--";
    $("windowHint").textContent = "总计 " + ROWS.length + " 行（USB 供电中）";
    $("powerSub").textContent = "";
  }

  const sl = analyzeSleep();
  if (sl.sleepDt > 0) {
    $("cardSleepDrop").textContent = sl.sleepDrop;
    $("sleepDropHint").textContent = "休眠 " + fmtDuration(sl.sleepDt) +
      " · 亮屏 " + fmtDuration(sl.awakeDt) +
      " · 亮屏积分 " + sl.awakeCharge.toFixed(1) + " mAh";
    if (sl.sleepCurGap !== null) {
      const showSub = sl.sleepCurSub !== null;
      const cur = showSub ? sl.sleepCurSub : sl.sleepCurGap;
      $("cardSleepCurr").textContent = cur.toFixed(1);
      let conf = sl.sleepDrop < 5 ? "低置信(<5%)" : (sl.sleepDrop < 10 ? "中置信(建议≥10%)" : "较高置信");
      let extra = showSub
        ? (" · A " + sl.sleepCurGap.toFixed(1) + " / B " + sl.sleepCurSub.toFixed(1))
        : "";
      $("sleepHint").textContent = "掉电 " + sl.sleepDrop + "% · " + conf + extra;
    } else {
      $("cardSleepCurr").textContent = "--";
      $("sleepHint").textContent = sl.sleepDrop < 1
        ? "休眠掉电不足 1%，继续等待（建议累计≥10%）"
        : "扣除亮屏后余量不足，需更多掉电";
    }
  } else {
    $("cardSleepDrop").textContent = "--";
    $("sleepDropHint").textContent = "尚未检测到休眠断档";
    $("cardSleepCurr").textContent = "--";
    $("sleepHint").textContent = "等待休眠数据";
  }
}

function currentRows() {
  return mode === "battery" ? onbat : ROWS;
}

function buildTable() {
  const rows = currentRows().slice().reverse();
  $("tableCount").textContent = "（" + rows.length + " 条" +
    (mode === "battery" ? "，仅电池供电" : "，全部记录") + "）";
  const tbody = $("tbody");
  tbody.innerHTML = "";
  if (!rows.length) {
    const tr = document.createElement("tr");
    const td = document.createElement("td");
    td.colSpan = 9; td.className = "empty";
    td.textContent = mode === "battery" ? "暂无电池供电样本" : "暂无采样数据";
    tr.appendChild(td); tbody.appendChild(tr);
    return;
  }
  for (const r of rows) {
    const tr = document.createElement("tr");
    if (isOnBat(r)) tr.className = "onbat";
    const notes = [];
    String(r.note || "").split(";").forEach(n => {
      if (!n) return;
      let cls = "gap";
      if (n.indexOf("UNPLUG") >= 0) cls = "unplug";
      else if (n.indexOf("PLUG") >= 0) cls = "plug";
      notes.push('<span class="tag ' + cls + '">' + n.replace(/</g, "&lt;") + "</span>");
    });
    tr.innerHTML =
      "<td>" + fmtTime(r.epoch, r.time) +
        '<span style="color:var(--faint);margin-left:6px">' + (r.time || "").slice(5, 10) + "</span></td>" +
      "<td>" + r.status + "</td>" +
      "<td>" + (r.usb ? "1" : "0") + "</td>" +
      "<td>" + (r.cap >= 0 ? r.cap : "--") + "</td>" +
      "<td>" + (r.volt_mv / 1000).toFixed(2) + "</td>" +
      "<td>" + r.curr_ma.toFixed(0) + "</td>" +
      "<td>" + powerOf(r).toFixed(1) + "</td>" +
      "<td>" + (r.bl_power ? "关" : "开") + "</td>" +
      "<td>" + notes.join("") + "</td>";
    tbody.appendChild(tr);
  }
}

function niceTicks(min, max, count) {
  if (!(max > min)) { max = min + 1; }
  const span = max - min;
  const step0 = span / count;
  const mag = Math.pow(10, Math.floor(Math.log10(step0)));
  const norm = step0 / mag;
  let step;
  if (norm <= 1) step = 1 * mag;
  else if (norm <= 2) step = 2 * mag;
  else if (norm <= 5) step = 5 * mag;
  else step = 10 * mag;
  const start = Math.floor(min / step) * step;
  const end = Math.ceil(max / step) * step;
  const ticks = [];
  for (let v = start; v <= end + step * 1e-6; v += step) ticks.push(v);
  return { min: start, max: end, ticks };
}

function renderChart(svgId, tipId, chart) {
  const svg = $(svgId);
  const tip = $(tipId);
  const W = 900, H = chart.height || 300;
  const m = { l: 58, r: 58, t: 16, b: 38 };
  const iw = W - m.l - m.r, ih = H - m.t - m.b;
  const rows = currentRows();
  svg.innerHTML = "";
  if (!rows.length) {
    const t = document.createElementNS("http://www.w3.org/2000/svg", "text");
    t.setAttribute("x", W / 2); t.setAttribute("y", H / 2);
    t.setAttribute("text-anchor", "middle"); t.setAttribute("fill", "#7E8A9E");
    t.setAttribute("font-size", "14");
    t.textContent = "当前视图暂无数据";
    svg.appendChild(t);
    return;
  }
  const NS = "http://www.w3.org/2000/svg";
  function el(tag, attrs, parent) {
    const e = document.createElementNS(NS, tag);
    for (const k in attrs) e.setAttribute(k, attrs[k]);
    (parent || svg).appendChild(e);
    return e;
  }
  let t0 = rows[0].epoch, t1 = rows[rows.length - 1].epoch;
  if (t1 <= t0) { t0 -= 5; t1 += 5; }
  const padT = (t1 - t0) * 0.02;
  t0 -= padT; t1 += padT;
  const xOf = ep => m.l + (ep - t0) / (t1 - t0) * iw;

  // background bands for bl_power off / on-battery
  if (mode === "all") {
    for (let i = 0; i < rows.length; i++) {
      const r = rows[i];
      const x = xOf(r.epoch);
      const w = Math.max(2, i < rows.length - 1 ? xOf(rows[i + 1].epoch) - x : 4);
      if (r.bl_power) el("rect", { x: x, y: m.t, width: w, height: ih, fill: "rgba(245,184,65,0.08)" });
    }
  }

  let left, right, series;
  if (chart.type === "voltcurr") {
    left = niceTicks(Math.min(...rows.map(r => r.volt_mv / 1000)) * 0.995,
                     Math.max(...rows.map(r => r.volt_mv / 1000)) * 1.005, 4);
    right = niceTicks(0, Math.max(10, Math.max(...rows.map(r => Math.abs(r.curr_ma))) * 1.15), 4);
    series = [
      { key: "volt_mv", color: "#00B8FC", axis: "left", val: r => r.volt_mv / 1000, width: 2.2 },
      { key: "curr_ma", color: "#2ECC8F", axis: "right", val: r => Math.abs(r.curr_ma), width: 2.2 },
    ];
  } else {
    left = niceTicks(0, Math.max(10, Math.max(...rows.map(powerOf)) * 1.15), 4);
    right = null;
    series = [
      { key: "power", color: "#F5B841", axis: "left", val: powerOf, width: 2.4 },
    ];
  }
  const yLeft = v => m.t + ih - (v - left.min) / (left.max - left.min) * ih;
  const yRight = v => m.t + ih - (v - right.min) / (right.max - right.min) * ih;

  // grid + left axis labels
  left.ticks.forEach(v => {
    const y = yLeft(v);
    el("line", { x1: m.l, y1: y, x2: W - m.r, y2: y, stroke: "#1A2230", "stroke-width": 1 });
    const t = el("text", { x: m.l - 8, y: y + 3.5, "text-anchor": "end", fill: "#7E8A9E", "font-size": 10 });
    t.textContent = chart.type === "voltcurr" ? v.toFixed(2) : v.toFixed(0);
  });
  if (right) {
    right.ticks.forEach(v => {
      const t = el("text", { x: W - m.r + 8, y: yRight(v) + 3.5, "text-anchor": "start", fill: "#7E8A9E", "font-size": 10 });
      t.textContent = v.toFixed(0);
    });
  }
  // axis titles
  const lt = el("text", { x: 6, y: m.t + 8, fill: "#7E8A9E", "font-size": 10 });
  lt.textContent = chart.type === "voltcurr" ? "V" : "mW";
  if (right) {
    const rt = el("text", { x: W - 6, y: m.t + 8, "text-anchor": "end", fill: "#7E8A9E", "font-size": 10 });
    rt.textContent = "mA";
  }

  // x ticks
  const nt = Math.min(6, Math.max(2, Math.floor(iw / 130)));
  for (let i = 0; i <= nt; i++) {
    const ep = t0 + (t1 - t0) * i / nt;
    const x = xOf(ep);
    const rowForLabel = rows.reduce((best, r) =>
      Math.abs(r.epoch - ep) < Math.abs((best ? best.epoch : 1e18) - ep) ? r : best, null);
    const t = el("text", { x: x, y: H - m.b + 18, "text-anchor": "middle", fill: "#7E8A9E", "font-size": 10 });
    t.textContent = fmtTime(ep, rowForLabel ? null : null);
  }
  // x axis line
  el("line", { x1: m.l, y1: m.t + ih, x2: W - m.r, y2: m.t + ih, stroke: "#2A374A", "stroke-width": 1 });

  // draw series, breaking at gaps > 120s
  series.forEach(s => {
    let d = "", pen = false, prevEp = null;
    rows.forEach(r => {
      const x = xOf(r.epoch), y = (s.axis === "left" ? yLeft(s.val(r)) : yRight(s.val(r)));
      if (prevEp !== null && r.epoch - prevEp > 120) pen = false;
      d += (pen ? " L " : " M ") + x.toFixed(1) + " " + y.toFixed(1);
      pen = true; prevEp = r.epoch;
    });
    el("path", { d: d, fill: "none", stroke: s.color, "stroke-width": s.width,
                 "stroke-linejoin": "round", "stroke-linecap": "round" });
    if (rows.length <= 80) {
      rows.forEach(r => {
        const x = xOf(r.epoch), y = (s.axis === "left" ? yLeft(s.val(r)) : yRight(s.val(r)));
        el("circle", { cx: x, cy: y, r: 2.4, fill: "#0F141D", stroke: s.color, "stroke-width": 1.6 });
      });
    }
  });

  // gap shading for all view
  if (mode === "all") {
    for (let i = 1; i < rows.length; i++) {
      if (rows[i].epoch - rows[i - 1].epoch > 120) {
        const x = xOf(rows[i].epoch);
        const lbl = el("text", { x: x - 4, y: m.t + 12, "text-anchor": "end", fill: "#5F6B80", "font-size": 9 });
        lbl.textContent = "断档 " + Math.round(rows[i].epoch - rows[i - 1].epoch) + "s";
      }
    }
  }

  // hover crosshair + tooltip
  const hoverLine = el("line", { x1: 0, y1: m.t, x2: 0, y2: m.t + ih, stroke: "#5D6B80",
                                 "stroke-width": 1, "stroke-dasharray": "3 3", opacity: 0 });
  const hoverRect = el("rect", { x: m.l, y: m.t, width: iw, height: ih, fill: "transparent" });
  hoverRect.style.cursor = "crosshair";
  hoverRect.addEventListener("mousemove", ev => {
    const rect = svg.getBoundingClientRect();
    const sx = (ev.clientX - rect.left) / rect.width * W;
    let best = rows[0], bestD = 1e18;
    rows.forEach(r => {
      const d = Math.abs(xOf(r.epoch) - sx);
      if (d < bestD) { bestD = d; best = r; }
    });
    const x = xOf(best.epoch);
    hoverLine.setAttribute("x1", x); hoverLine.setAttribute("x2", x);
    hoverLine.setAttribute("opacity", 1);
    tip.innerHTML =
      "<b>" + best.time.replace("T", " ") + "</b>" +
      '<div class="row"><span class="k">状态</span><span>' + best.status + "</span></div>" +
      '<div class="row"><span class="k">电量</span><span>' + best.cap + "%</span></div>" +
      '<div class="row"><span class="k">电压</span><span>' + (best.volt_mv / 1000).toFixed(2) + " V</span></div>" +
      '<div class="row"><span class="k">电流</span><span>' + best.curr_ma.toFixed(0) + " mA</span></div>" +
      '<div class="row"><span class="k">功率</span><span>' + powerOf(best).toFixed(1) + " mW</span></div>" +
      '<div class="row"><span class="k">背光</span><span>' + (best.bl_power ? "关闭" : "开启") + "</span></div>" +
      (best.note ? '<div class="row"><span class="k">备注</span><span>' + best.note.replace(/</g, "&lt;") + "</span></div>" : "");
    tip.style.display = "block";
    const wrapRect = svg.parentElement.getBoundingClientRect();
    let left = ev.clientX - wrapRect.left + 14;
    let top = ev.clientY - wrapRect.top - 10;
    if (left + 190 > wrapRect.width) left = ev.clientX - wrapRect.left - 190;
    if (top + 140 > wrapRect.height) top = wrapRect.height - 150;
    if (top < 0) top = 0;
    tip.style.left = left + "px";
    tip.style.top = top + "px";
  });
  hoverRect.addEventListener("mouseleave", () => {
    tip.style.display = "none";
    hoverLine.setAttribute("opacity", 0);
  });
}

function renderAll() {
  updateCards();
  buildTable();
  renderChart("chart1", "tip1", { type: "voltcurr", height: 300 });
  renderChart("chart2", "tip2", { type: "power", height: 240 });
}

document.querySelectorAll("#modeTabs button").forEach(btn => {
  btn.addEventListener("click", () => {
    document.querySelectorAll("#modeTabs button").forEach(b => b.classList.remove("active"));
    btn.classList.add("active");
    mode = btn.dataset.mode;
    renderAll();
  });
});

$("downloadCsv").addEventListener("click", () => {
  const blob = new Blob([RAW_CSV], { type: "text/csv;charset=utf-8" });
  const a = document.createElement("a");
  a.href = URL.createObjectURL(blob);
  a.download = "battery_monitor.csv";
  document.body.appendChild(a);
  a.click();
  setTimeout(() => { URL.revokeObjectURL(a.href); a.remove(); }, 1000);
});

renderAll();

// When served over HTTP from the combined upload server, auto-reload when a
// new snapshot is uploaded by the device.
let _snapCsvMtime = null;
function pollSnapshot() {
  if (!/^https?:$/.test(location.protocol)) return;
  fetch("/api/status", { cache: "no-store" })
    .then(r => r.json())
    .then(j => {
      if (!j || !j.csv) return;
      const cur = j.csv.mtime_ns;
      if (_snapCsvMtime === null) { _snapCsvMtime = cur; return; }
      if (cur !== _snapCsvMtime) location.reload();
    })
    .catch(() => {});
}
if (/^https?:$/.test(location.protocol)) {
  pollSnapshot();
  setInterval(pollSnapshot, 15000);
}
</script>
</body>
</html>
"""


if __name__ == "__main__":
    main()