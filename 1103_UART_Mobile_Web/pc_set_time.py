#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
独立校时命令行工具（修订版协议）。

流程（与 server.py 的 /api/sync 一致）：
  1. 发送 0xFF 探测，补齐接收组包边界；
  2. 读取探测应答（ACK,0,INVALID 属正常步骤）；
  3. 发送 7 字节电脑本地日期时间包；
  4. 回收 ACK 计数与板级 TIME 结果（TIME,OK / TIME,INVALID）。

用法：
  py pc_set_time.py --list
  py pc_set_time.py --port COM5
  py pc_set_time.py --port COM5 --repeat 3 --interval 1
"""
import argparse
import datetime
import sys
import time


def make_packet(now):
    if not 2000 <= now.year <= 2099:
        raise ValueError('协议仅支持 2000 年至 2099 年')
    return bytes([
        now.year - 2000, now.month, now.day, now.isoweekday(),
        now.hour, now.minute, now.second,
    ])


def sync_once(ser, repeat_index, interval):
    now = datetime.datetime.now()
    packet = make_packet(now)

    ser.write(b"\xff")                     # 0xFF 探测，恢复分组边界
    ser.flush()
    time.sleep(0.15)
    probe = ser.readline().decode("ascii", "ignore").strip()

    ser.write(packet)                      # 真正的七字节日期时间包
    ser.flush()

    replies = []
    deadline = time.time() + 3.0           # 整个事务 3 秒截止
    while time.time() < deadline:
        line = ser.readline().decode("ascii", "ignore").strip()
        if not line:
            continue
        replies.append(line)
        if line.startswith("TIME,"):
            break

    result = next((r for r in replies if r.startswith("TIME,")), "TIMEOUT")
    print(f"{repeat_index}: {now.isoformat(timespec='seconds')}  "
          f"PROBE={probe or '-'}  REPLIES={replies}  -> {result}")
    if result != "TIME,OK":
        raise RuntimeError(f"校时未被开发板确认：{result}")
    if interval:
        time.sleep(interval)


def main():
    parser = argparse.ArgumentParser(description="STM32 修订版协议校时（0xFF 探测 + 7 字节日期包）")
    parser.add_argument("--port", help="串口，例如 COM5")
    parser.add_argument("--list", action="store_true", help="列出串口")
    parser.add_argument("--dry-run", action="store_true", help="只显示数据，不打开串口")
    parser.add_argument("--repeat", type=int, default=1)
    parser.add_argument("--interval", type=float, default=1.0)
    args = parser.parse_args()

    if not 1 <= args.repeat <= 100 or args.interval < 0:
        parser.error("repeat 须为 1 至 100，interval 不得为负")

    if args.dry_run:
        print("本机时间:", datetime.datetime.now().isoformat(timespec="seconds"))
        print("HEX:", make_packet(datetime.datetime.now()).hex(" ").upper())
        return 0

    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        print("请先安装: py -m pip install pyserial", file=sys.stderr)
        return 2

    if args.list:
        for port in list_ports.comports():
            print(port.device, port.description)
        return 0
    if not args.port:
        parser.error("请指定 --port，或先执行 --list")

    try:
        with serial.Serial(args.port, 115200, timeout=1, write_timeout=2) as ser:
            ser.reset_input_buffer()
            for i in range(args.repeat):
                sync_once(ser, i + 1, args.interval if i + 1 < args.repeat else 0)
    except (serial.SerialException, OSError, RuntimeError, ValueError) as exc:
        print("校时未完成:", exc, file=sys.stderr)
        return 1

    print("TIME,OK 已确认。请观察 LCD 日期时间是否与电脑一致。")
    return 0


if __name__ == "__main__":
    sys.exit(main())
