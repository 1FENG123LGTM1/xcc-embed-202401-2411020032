#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
串口上报与手机网页监测 —— 电脑上位机
=====================================

功能：
  * 后台持续读取 STM32F407ZET6 串口（USART1, 115200），解析 ENV / ERR /
    ACK / TIME 文本报文，缓存最新有效样本、接收时间与历史记录（最多 180 条，
    重启不保留）。
  * 在 0.0.0.0:8765 提供深色科技风网页与数据接口：
      GET  /            手机/电脑浏览器页面（每秒自动刷新）
      GET  /api/data    返回缓存、连接状态、采集状态与历史
      POST /api/sync    排队校时：0xFF 探测补齐边界 -> 7 字节电脑日期时间包；
                        返回 HTTP 202 仅表示排队，成败以板级 TIME 回执为准。

启动示例：
  py -m pip install -r requirements.txt
  py server.py --list                     # 列出串口
  py server.py --port COM5 --http 8765

访问：
  同一台电脑   http://127.0.0.1:8765/
  手机浏览器   http://电脑局域网IP:8765/
"""

import argparse
import datetime
import json
import re
import socket
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    serial = None
    list_ports = None

# --------------------------------------------------------------------------- #
# 全局状态（串口读取线程与 HTTP 线程共享，加锁保护）
# --------------------------------------------------------------------------- #
STATE = {
    "connected": False,        # 串口是否连接
    "sensor_status": "none",    # OK / ERR / none
    "temp": None,              # 最新有效温度（字符串，如 14.2）
    "humi": None,              # 最新有效湿度（字符串，如 58.0）
    "seq": None,               # 采集次序
    "last_valid": None,        # 最新有效样本接收时间（ISO 字符串）
    "last_rx": None,           # 最近一次收到任何报文的时间
    "history": [],             # 最近样本，最多 180 条
    "sync_result": None,       # 最近一次校时结果：TIME,OK / TIME,INVALID
    "sync_time": None,
    "last_error": None,
    "connected_at": None,     # 本次串口连接建立时间
}

LOCK = threading.Lock()
SER = None
PORT = None
BAUD = 115200
STALE_SECONDS = 7          # 超过 7 秒无有效样本标记过期
HISTORY_MAX = 180          # 历史最多 180 个样本，重启不保留
SYNC_INFLIGHT = False      # 校时是否已排队/进行中
AUTO_SYNC_INTERVAL = 60    # 连上串口后自动校时，之后每 60 秒对齐一次电脑时间


def _lan_ip():
    """取本机用于局域网访问的 IPv4（不实际外连）。"""
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except Exception:
        return "127.0.0.1"

ENV_RE = re.compile(r"^ENV,(\d+),(-?\d+\.\d+),(\d+\.\d+),OK$")
ERR_RE = re.compile(r"^ERR,DHT11,(\d+)$")


def _now_iso():
    return datetime.datetime.now().isoformat(timespec="seconds")


def handle_line(line):
    """解析一行串口报文，更新全局状态。"""
    line = line.strip()
    if not line:
        return

    m = ENV_RE.match(line)
    if m:
        seq, temp, humi = m.group(1), m.group(2), m.group(3)
        with LOCK:
            STATE["sensor_status"] = "OK"
            STATE["temp"] = temp
            STATE["humi"] = humi
            STATE["seq"] = seq
            STATE["last_valid"] = _now_iso()
            STATE["last_rx"] = _now_iso()
            STATE["history"].append(
                {"seq": seq, "temp": temp, "humi": humi,
                 "status": "OK", "time": _now_iso()}
            )
            if len(STATE["history"]) > HISTORY_MAX:
                STATE["history"].pop(0)
        return

    m = ERR_RE.match(line)
    if m:
        code = m.group(1)
        with LOCK:
            STATE["sensor_status"] = "ERR"
            STATE["last_rx"] = _now_iso()
            STATE["history"].append(
                {"seq": STATE["seq"], "temp": STATE["temp"], "humi": STATE["humi"],
                 "status": "ERR:%s" % code, "time": _now_iso()}
            )
            if len(STATE["history"]) > HISTORY_MAX:
                STATE["history"].pop(0)
        return

    if line.startswith("ACK,"):
        with LOCK:
            STATE["last_rx"] = _now_iso()
        return

    if line.startswith("TIME,"):
        with LOCK:
            STATE["sync_result"] = line
            STATE["sync_time"] = _now_iso()
            STATE["last_rx"] = _now_iso()
        return


def reader_loop():
    """后台串口读取线程：断线后每秒重连。读串口时不持锁，避免阻塞网页请求。"""
    global SER
    while True:
        if serial is None or not PORT:
            time.sleep(3)
            continue
        try:
            SER = serial.Serial(PORT, BAUD, timeout=1)
            with LOCK:
                STATE["connected"] = True
                STATE["connected_at"] = _now_iso()
                STATE["last_error"] = None
            while True:
                raw = SER.readline()
                if not raw:
                    continue
                handle_line(raw.decode("ascii", "ignore"))
        except Exception as exc:  # 串口断开 / 未插好等
            with LOCK:
                STATE["connected"] = False
                STATE["connected_at"] = None
                STATE["last_error"] = str(exc)
            time.sleep(1)


def auto_sync_loop():
    """连上串口后自动把电脑实时时间下发给开发板（无需手动点按钮），
    之后周期性对齐；板端合法性校验通过才更新时钟。"""
    global SYNC_INFLIGHT
    last = 0.0
    while True:
        time.sleep(3)
        with LOCK:
            connected = STATE.get("connected")
        if connected and not SYNC_INFLIGHT:
            now = time.time()
            if now - last >= AUTO_SYNC_INTERVAL:
                last = now
                SYNC_INFLIGHT = True
                try:
                    do_sync()
                finally:
                    SYNC_INFLIGHT = False


def do_sync():
    """校时：0xFF 探测补齐边界 -> 7 字节电脑日期时间包 -> 回收 TIME 结果。
    合法性检查在开发板侧完成；本机只记录板级回传的 TIME,OK / TIME,INVALID。
    串口收发期间不持锁，避免阻塞网页每秒的数据请求。"""
    with LOCK:
        ser = SER
        connected = STATE.get("connected")

    if ser is None or not connected:
        with LOCK:
            STATE["sync_result"] = "TIME,NO_SERIAL"
            STATE["sync_time"] = _now_iso()
        return {"ok": False, "result": "no_serial",
                "detail": "串口未连接，无法校时。"}

    now = datetime.datetime.now()
    packet = bytes([
        now.year - 2000, now.month, now.day, now.isoweekday(),
        now.hour, now.minute, now.second,
    ])
    with LOCK:
        base_time = STATE.get("sync_time")
    try:
        ser.write(b"\xff")            # 0xFF 探测，恢复分组边界
        ser.flush()
        time.sleep(0.05)
        ser.write(packet)             # 真正的七字节日期时间包
        ser.flush()

        # 串口由 reader_loop 独占读取，这里不再自己 readline（避免与读取线程
        # 抢同一串口导致 TIME 回执被另一线程抢走、本线程超时误判 TIMEOUT）。
        # 只需等待板级 TIME 回执被读取线程解析并刷新到状态中。
        deadline = time.time() + 3.0  # 整个事务 3 秒截止
        result = "TIMEOUT"
        while time.time() < deadline:
            with LOCK:
                res = STATE.get("sync_result")
                res_time = STATE.get("sync_time")
            if res and res.startswith("TIME,") and res_time != base_time:
                result = res
                break
            time.sleep(0.05)
    except Exception as exc:
        with LOCK:
            STATE["sync_result"] = "TIME,ERROR"
            STATE["sync_time"] = _now_iso()
        return {"ok": False, "result": "error", "detail": str(exc)}

    with LOCK:
        STATE["sync_result"] = result
        if result != "TIMEOUT":
            STATE["sync_time"] = _now_iso()
    return {"ok": result == "TIME,OK", "result": result}


def _sync_worker():
    global SYNC_INFLIGHT
    try:
        do_sync()
    finally:
        with LOCK:
            SYNC_INFLIGHT = False


def request_sync():
    """排队一次校时事务。HTTP 202 只表示已排队，不等于校时成功；
    成败以 /api/data 中板级回传的 TIME 结果为准。"""
    global SYNC_INFLIGHT
    with LOCK:
        if SYNC_INFLIGHT:
            return {"status": "busy", "detail": "上一次校时尚未结束"}
        SYNC_INFLIGHT = True
    threading.Thread(target=_sync_worker, daemon=True).start()
    return {"status": "queued", "detail": "校时请求已排队，结果以 TIME 确认回执为准"}


# --------------------------------------------------------------------------- #
# 深色科技风网页
# --------------------------------------------------------------------------- #
PAGE = """<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>ENV / STATION</title>
<style>
  :root {
    --bg: #0b111c; --card: #131c2b; --line: #223047;
    --text: #e6edf3; --muted: #8aa0b6;
    --mint: #5eead4; --blue: #82b8ff; --warn: #ff8a8a;
  }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body { background: var(--bg); color: var(--text);
         font-family: -apple-system, "Microsoft YaHei", sans-serif;
         padding: 16px; max-width: 480px; margin: 0 auto; }
  .head { display: flex; justify-content: space-between; align-items: baseline; }
  .head .brand { font-size: 18px; font-weight: 700; letter-spacing: 2px; }
  .head .brand b { color: var(--mint); }
  .head .chip { color: var(--muted); font-size: 13px; }
  .sub { color: var(--mint); font-size: 12px; letter-spacing: 2px; margin-top: 14px; }
  h1 { font-size: 26px; margin: 6px 0 8px; }
  .desc { color: var(--muted); font-size: 14px; }
  .live { margin: 12px 0 18px; font-size: 13px; color: var(--muted); }
  .live i { display: inline-block; width: 8px; height: 8px; border-radius: 50%;
            background: var(--mint); margin-right: 6px; }
  .card { background: var(--card); border: 1px solid var(--line);
          border-radius: 16px; padding: 16px; margin-bottom: 14px; }
  .card .row { display: flex; justify-content: space-between; align-items: flex-end; }
  .label { color: var(--muted); font-size: 13px; }
  .en { color: var(--muted); font-size: 12px; letter-spacing: 1px; }
  .big { font-size: 42px; font-weight: 700; line-height: 1; }
  .big small { font-size: 16px; color: var(--muted); font-weight: 400; }
  .t .big { color: var(--mint); }
  .h .big { color: var(--blue); }
  .minmax { color: var(--muted); font-size: 12px; margin-top: 8px; }
  .chart svg { width: 100%; height: 56px; display: block; }
  .trend svg { width: 100%; height: 160px; display: block; }
  .legend { font-size: 12px; color: var(--muted); margin-top: 6px; }
  .legend i { display: inline-block; width: 14px; height: 2px; margin-right: 5px; }
  .grid { display: grid; grid-template-columns: 1fr 1fr; gap: 12px; }
  .grid .item .label { font-size: 12px; }
  .grid .item .val { font-size: 16px; margin-top: 4px; }
  button { width: 100%; background: #16383a; color: var(--mint); border: 1px solid var(--mint);
           border-radius: 12px; padding: 13px; font-size: 15px; cursor: pointer; margin-top: 4px; }
  button:disabled { opacity: .5; }
  .syncnote { text-align: center; font-size: 13px; color: var(--muted); margin-top: 10px; }
  .syncnote.ok { color: var(--mint); }
  .foot { text-align: center; color: var(--muted); font-size: 11px; letter-spacing: 1px; margin-top: 18px; }
  .ok { color: var(--mint); } .err { color: var(--warn); } .none { color: var(--muted); }
</style>
</head>
<body>
  <div class="head">
    <div class="brand">ENV <b>/</b> STATION</div>
    <div class="chip">STM32 · DHT11</div>
  </div>
  <div class="sub">LOCAL ENVIRONMENT TELEMETRY</div>
  <h1>感知此刻的环境</h1>
  <div class="desc">温度与湿度，来自开发板的实时测量。</div>
  <div class="live"><i id="dot"></i><span id="liveText">实时连接 · 每秒刷新</span></div>

  <div class="card t">
    <div class="row">
      <div>
        <div class="label">环境温度</div>
        <div class="big" id="temp">-- <small>℃</small></div>
        <div class="minmax" id="tempMM">MIN -- / MAX --</div>
      </div>
      <div class="chart"><svg id="tempSpark" viewBox="0 0 120 56"></svg></div>
    </div>
  </div>

  <div class="card h">
    <div class="row">
      <div>
        <div class="label">相对湿度</div>
        <div class="big" id="humi">-- <small>%RH</small></div>
        <div class="minmax" id="humiMM">MIN -- / MAX --</div>
      </div>
      <div class="chart"><svg id="humiSpark" viewBox="0 0 120 56"></svg></div>
    </div>
  </div>

  <div class="card">
    <div class="row">
      <div class="label">环境趋势</div>
      <div class="en" id="sampleCount">0 SAMPLES</div>
    </div>
    <div class="trend"><svg id="trend" viewBox="0 0 400 160"></svg></div>
    <div class="legend">
      <i style="background:var(--mint)"></i>温度 ℃
      <i style="background:var(--blue);margin-left:14px"></i>湿度 %RH
      <span style="margin-left:14px;color:var(--muted)">各曲线独立量程</span>
    </div>
  </div>

  <div class="card grid">
    <div class="item"><div class="label">电脑收到数据时间</div><div class="val" id="rxTime">--</div></div>
    <div class="item"><div class="label">采集序号</div><div class="val" id="seq">--</div></div>
    <div class="item"><div class="label">传感器状态</div><div class="val" id="sStatus">-</div></div>
    <div class="item"><div class="label">数据时效</div><div class="val" id="age">-</div></div>
  </div>

  <button id="syncBtn" onclick="doSync()">使用上位机时间校准开发板</button>
  <div class="syncnote" id="syncNote"></div>
  <div class="foot">SERIAL TO WEB · LOCAL NETWORK · 115200 BPS</div>

<script>
function fnum(v) { var n = parseFloat(v); return isNaN(n) ? null : n; }

function sparkline(svgId, values, color) {
  var svg = document.getElementById(svgId);
  svg.innerHTML = "";
  if (values.length < 2) return;
  var min = Math.min.apply(null, values), max = Math.max.apply(null, values);
  var w = 120, h = 56, pad = 4;
  var pts = values.map(function (v, i) {
    var x = pad + i * (w - pad * 2) / (values.length - 1);
    var y = max === min ? h / 2 : h - pad - (v - min) * (h - pad * 2) / (max - min);
    return x.toFixed(1) + "," + y.toFixed(1);
  });
  var pl = document.createElementNS("http://www.w3.org/2000/svg", "polyline");
  pl.setAttribute("points", pts.join(" "));
  pl.setAttribute("fill", "none"); pl.setAttribute("stroke", color);
  pl.setAttribute("stroke-width", "2");
  svg.appendChild(pl);
}

function trendChart(history) {
  var svg = document.getElementById("trend");
  svg.innerHTML = "";
  var W = 400, H = 160, pad = 10;
  function series(key) {
    return history.map(function (h) { return fnum(h[key]); }).filter(function (v) { return v !== null; });
  }
  var t = series("temp"), hu = series("humi");
  function draw(vals, color) {
    if (vals.length < 2) return;
    var min = Math.min.apply(null, vals), max = Math.max.apply(null, vals);
    var pts = vals.map(function (v, i) {
      var x = pad + i * (W - pad * 2) / (vals.length - 1);
      var y = max === min ? H / 2 : H - pad - (v - min) * (H - pad * 2) / (max - min);
      return x.toFixed(1) + "," + y.toFixed(1);
    });
    var pl = document.createElementNS("http://www.w3.org/2000/svg", "polyline");
    pl.setAttribute("points", pts.join(" "));
    pl.setAttribute("fill", "none"); pl.setAttribute("stroke", color);
    pl.setAttribute("stroke-width", "2");
    svg.appendChild(pl);
  }
  draw(t, "#5eead4"); draw(hu, "#82b8ff");
}

function refresh() {
  fetch("/api/data").then(function (r) { return r.json(); }).then(function (d) {
    var hist = d.history || [];
    document.getElementById("temp").innerHTML = (d.temp != null ? d.temp : "--") + ' <small>℃</small>';
    document.getElementById("humi").innerHTML = (d.humi != null ? d.humi : "--") + ' <small>%RH</small>';

    var tv = hist.map(function (h) { return fnum(h.temp); }).filter(function (v) { return v !== null; });
    var hv = hist.map(function (h) { return fnum(h.humi); }).filter(function (v) { return v !== null; });
    var tMM = tv.length ? "MIN " + Math.min.apply(null, tv).toFixed(1) + " / MAX " + Math.max.apply(null, tv).toFixed(1) : "MIN -- / MAX --";
    var hMM = hv.length ? "MIN " + Math.min.apply(null, hv).toFixed(1) + " / MAX " + Math.max.apply(null, hv).toFixed(1) : "MIN -- / MAX --";
    document.getElementById("tempMM").textContent = tMM;
    document.getElementById("humiMM").textContent = hMM;
    sparkline("tempSpark", tv.slice(-20), "#5eead4");
    sparkline("humiSpark", hv.slice(-20), "#82b8ff");
    trendChart(hist);
    document.getElementById("sampleCount").textContent = hist.length + " SAMPLES";

    document.getElementById("rxTime").textContent = d.last_valid || "--";
    document.getElementById("seq").textContent = d.seq || "--";

    var statusText, statusCls;
    if (!d.connected) { statusText = "未连接"; statusCls = "none"; }
    else if (d.sensor_status === "OK") { statusText = "采集正常"; statusCls = "ok"; }
    else if (d.sensor_status === "ERR") { statusText = "采集异常"; statusCls = "err"; }
    else { statusText = "等待采样"; statusCls = "none"; }
    var sEl = document.getElementById("sStatus");
    sEl.textContent = statusText; sEl.className = "val " + statusCls;

    var age = "-";
    if (d.last_valid) {
      var sec = Math.max(0, Math.round((new Date() - new Date(d.last_valid)) / 1000));
      age = d.stale ? "已过期" : sec + " 秒前";
    }
    var ageEl = document.getElementById("age");
    ageEl.textContent = age; ageEl.className = "val " + (d.stale ? "err" : "ok");

    var live = document.getElementById("liveText");
    live.textContent = d.connected ? "实时连接 · 每秒刷新" : "串口未连接";
    document.getElementById("dot").style.background = d.connected ? "var(--mint)" : "var(--muted)";

    var note = document.getElementById("syncNote");
    if (d.sync_result === "TIME,OK") {
      note.textContent = "开发板已确认校时成功：" + (d.sync_time || "");
      note.className = "syncnote ok";
    } else if (d.sync_result && d.sync_result !== "TIME,OK") {
      note.textContent = "校时未确认：" + d.sync_result;
      note.className = "syncnote err";
    } else {
      note.textContent = "";
    }
  });
}

async function doSync() {
  var btn = document.getElementById("syncBtn");
  btn.disabled = true;
  var note = document.getElementById("syncNote");
  note.textContent = "校时请求已排队…";
  var r = await fetch("/api/sync", { method: "POST" });
  var d = await r.json();
  note.textContent = d.detail || d.status;
  btn.disabled = false;
  refresh();
}
refresh();
setInterval(refresh, 1000);
</script>
</body>
</html>"""


class Handler(BaseHTTPRequestHandler):
    def _send(self, code, body, ctype="application/json; charset=utf-8"):
        data = body.encode("utf-8") if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def log_message(self, fmt, *args):
        pass  # 静默访问日志

    def do_GET(self):
        if self.path in ("/", "/index.html"):
            self._send(200, PAGE, "text/html; charset=utf-8")
        elif self.path == "/api/data":
            with LOCK:
                stale = bool(STATE["last_valid"] and
                             (datetime.datetime.now() -
                              datetime.datetime.fromisoformat(STATE["last_valid"]))
                             .total_seconds() > STALE_SECONDS)
                payload = dict(STATE)
                payload["stale"] = stale
                payload["lan_ip"] = _lan_ip()
            self._send(200, json.dumps(payload, ensure_ascii=False))
        else:
            self._send(404, json.dumps({"error": "not found"}))

    def do_POST(self):
        if self.path == "/api/sync":
            # 202 Accepted：仅表示校时请求已排队，不等于校时成功；
            # 成败由开发板回传的 TIME 回执决定，经 /api/data 查询。
            result = request_sync()
            self._send(202, json.dumps(result, ensure_ascii=False))
        else:
            self._send(404, json.dumps({"error": "not found"}))


def main():
    parser = argparse.ArgumentParser(description="STM32 ENV 串口上报 + 网页监测上位机")
    parser.add_argument("--port", help="串口，例如 COM5")
    parser.add_argument("--http", default="8765", help="HTTP 端口，默认 8765")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--list", action="store_true", help="列出串口后退出")
    args = parser.parse_args()

    if args.list:
        if list_ports is None:
            print("未安装 pyserial：py -m pip install pyserial")
            return 2
        for p in list_ports.comports():
            print(p.device, p.description)
        return 0

    global PORT, BAUD
    PORT = args.port
    BAUD = args.baud

    if PORT is None:
        print("提示：未指定串口，网页可访问但处于未连接状态；用 --list 查看后以 --port COMx 指定。")

    threading.Thread(target=reader_loop, daemon=True).start()
    threading.Thread(target=auto_sync_loop, daemon=True).start()
    server = ThreadingHTTPServer(("0.0.0.0", int(args.http)), Handler)
    lan = _lan_ip()
    print("上位机已启动：串口 %s @ %d，HTTP 端口 %s" % (PORT or "未指定", BAUD, args.http))
    print("本机访问：http://127.0.0.1:%s/" % args.http)
    print("手机访问（手机须连同一 WiFi）：http://%s:%s/" % (lan, args.http))
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    raise SystemExit(main())
