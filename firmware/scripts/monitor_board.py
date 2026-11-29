#!/usr/bin/env python3
"""串口监视小智主板：时间戳 + 关键信息过滤。

用法：
    source ~/esp/esp-idf/export.sh      # 让 python 能 import serial
    python scripts/monitor_board.py --port /dev/cu.usbmodem31301
    python scripts/monitor_board.py --port /dev/cu.usbmodem31301 --raw
    python scripts/monitor_board.py --port /dev/cu.usbmodem31301 --out /tmp/board.log

默认只打印"板子信息"相关行（状态机、Wi-Fi、IP、MQTT、内存、舵机、PTZ、
继电器、视觉、错误），并过滤掉视觉模块每 2 秒一次的"重试探测"刷屏。
Ctrl+C 退出。
"""
import argparse
import datetime
import glob
import sys
import time

import serial

KEYWORDS = (
    "StateMachine",
    "WifiStation",
    "wifi:",
    "MQTT",
    "SystemInfo: free sram",
    "Application",
    "Sh1106Faces",
    "servo_head",
    "PTZ",
    "relay_bridge",
    "vision_cam",
    "AudioCodec",
    "AfeAudioEngine",
    "CustomWakeWord",
    "E (",
    "W (",
)

SKIP = (
    "视觉模块当前标记为离线，重试探测",
)


def autodetect_port():
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    if not ports:
        raise SystemExit("没有找到 /dev/cu.usbmodem*，请检查 USB 线和板子")
    return ports[0]


def main():
    ap = argparse.ArgumentParser(description="监视小智主板串口日志")
    ap.add_argument("--port", help="串口，默认自动找 /dev/cu.usbmodem*")
    ap.add_argument("--baud", type=int, default=115200, help="波特率，默认 115200")
    ap.add_argument("--raw", action="store_true", help="不过滤，打印全部日志")
    ap.add_argument("--out", help="同时追加写入这个文件")
    args = ap.parse_args()

    port = args.port or autodetect_port()
    out = open(args.out, "a", buffering=1) if args.out else None

    try:
        ser = serial.Serial(port, args.baud, timeout=1)
    except Exception as e:
        raise SystemExit(f"打开 {port} 失败：{e}")
    try:
        ser.dtr = False
        ser.rts = False
    except Exception:
        pass

    print(f"# 监视 {port} @ {args.baud}（Ctrl+C 退出）", flush=True)
    try:
        while True:
            try:
                line = ser.readline()
            except Exception as e:
                print(f"# 读串口失败：{e}", flush=True)
                time.sleep(1)
                continue
            if not line:
                continue
            text = line.decode("utf-8", "replace").rstrip()
            if not args.raw:
                if not any(k in text for k in KEYWORDS):
                    continue
                if any(k in text for k in SKIP):
                    continue
            stamped = f"[{datetime.datetime.now().strftime('%H:%M:%S')}] {text}"
            print(stamped, flush=True)
            if out is not None:
                out.write(stamped + "\n")
    except KeyboardInterrupt:
        pass
    finally:
        ser.close()
        if out is not None:
            out.close()
        print("# 已停止", flush=True)


if __name__ == "__main__":
    main()
