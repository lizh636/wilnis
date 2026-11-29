#!/usr/bin/env python3
"""小程序方向键 -> 巴法云 ctrl -> 串口云台（G yaw pitch）。

适用：另一块单片机（Arduino/ESP32）跑 04_云台固件_带电机_备用，
电脑通过 USB 串口连它；小程序发 gimbal 指令，本脚本转成串口行协议。

用法：
  export BEMFA_UID=你的巴法云私钥
  python3 tools/gimbal_bridge.py \
    --topic labsensor004ctrl \
    --serial /dev/cu.usbserial-XXXX \
    --baud 115200 --step 8
"""
import argparse, json, os, sys, time, urllib.request, urllib.parse

INFO = 'https://apis.bemfa.com/vb/api/v2/topicInfo'

def latest(uid, topic, timeout=10):
    url = INFO + '?openID=' + urllib.parse.quote(uid) + '&type=1&topic=' + urllib.parse.quote(topic)
    with urllib.request.urlopen(url, timeout=timeout) as r:
        obj = json.loads(r.read().decode('utf-8'))
    data = obj.get('data') or {}
    msg = data.get('msg') or ''
    try:
        payload = json.loads(msg)
    except Exception:
        return None, 0
    return payload, int(data.get('unix') or 0)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--topic', default='labsensor004ctrl')
    ap.add_argument('--uid', default=os.environ.get('BEMFA_UID', ''))
    ap.add_argument('--serial', required=True)
    ap.add_argument('--baud', type=int, default=115200)
    ap.add_argument('--step', type=float, default=8.0, help='每次方向键转动角度')
    ap.add_argument('--poll', type=float, default=0.8)
    args = ap.parse_args()
    if not args.uid:
        print('缺少 BEMFA_UID', file=sys.stderr); return 2
    try:
        import serial
    except ImportError:
        print('需要 pyserial: python3 -m pip install pyserial', file=sys.stderr); return 2
    ser = serial.Serial(args.serial, args.baud, timeout=0.2)
    time.sleep(0.3)
    ser.write(b'E 1\n')       # 使能
    ser.write(b'G 0 0\n')     # 回中
    yaw = pitch = 0.0
    last_unix = 0
    print(f'[gimbal] topic={args.topic} serial={args.serial} step={args.step}°')
    while True:
        try:
            payload, unix = latest(args.uid, args.topic)
            if payload and unix > last_unix and payload.get('cmd') == 'gimbal':
                val = str(payload.get('value', '')).strip()
                if val == 'left': yaw -= args.step
                elif val == 'right': yaw += args.step
                elif val == 'up': pitch += args.step
                elif val == 'down': pitch -= args.step
                elif val == 'center': yaw = pitch = 0.0
                yaw = max(-80, min(80, yaw)); pitch = max(-25, min(60, pitch))
                cmd = f'G {yaw:.1f} {pitch:.1f}\n'.encode()
                ser.write(cmd)
                print(f'[gimbal] {val} -> yaw={yaw:.1f} pitch={pitch:.1f}')
                last_unix = unix
        except Exception as e:
            print('[gimbal] error:', e)
        time.sleep(max(0.3, args.poll))

if __name__ == '__main__':
    raise SystemExit(main())
