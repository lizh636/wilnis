#!/usr/bin/env python3
"""小程序云台方向 -> 巴法云 camera ctrl -> 串口云台（gimbal_handoff 固件）。

适配 `<数据目录>/gimbal_handoff` 里的电机代码：
  串口命令 m1/r1/m2/r2/p/s/z，115200，\r 结尾。
  小程序仍发：{"cmd":"gimbal","value":"left/right/up/down/center"}

用法：
  export BEMFA_UID=你的巴法云私钥
  python3 tools/gimbal_bridge_handoff.py \
    --serial /dev/cu.usbserial-XXXX \
    --topic labsensor004ctrl \
    --step 8 --speed 60
"""
import argparse, json, os, sys, time, urllib.parse, urllib.request

INFO = 'https://apis.bemfa.com/vb/api/v2/topicInfo'


def latest(uid, topic, timeout=8):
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


class Gimbal:
    def __init__(self, port, baud=115200):
        import serial
        self.ser = serial.Serial(port, baud, timeout=0.2, write_timeout=1)
        time.sleep(0.6)
        # 丢掉上电前残留的串口数据，避免把旧字符当命令
        self.ser.reset_input_buffer()
        self.ser.reset_output_buffer()
        # 停止两轴，避免上电时残留动作
        self.send('s1')
        self.send('s2')
        # 以当前位置为 0，先小步测试更安全
        # self.send('z1'); self.send('z2')

    def send(self, cmd):
        self.ser.write((cmd + '\r').encode('ascii'))
        self.ser.flush()
        print('->', cmd)

    def move(self, axis, deg, speed, accel=400):
        # 固件：r<轴> <角度> [速度] [加速度]
        self.send(f'r{axis} {deg:.2f} {speed:.0f} {accel:.0f}')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--serial', required=True, help='USB转串口，如 /dev/cu.usbserial-1120')
    ap.add_argument('--baud', type=int, default=115200)
    ap.add_argument('--uid', default=os.environ.get('BEMFA_UID', ''))
    ap.add_argument('--topic', default='labsensor004ctrl')
    ap.add_argument('--step', type=float, default=8.0, help='每次按键转多少度')
    ap.add_argument('--speed', type=float, default=60.0, help='度/秒')
    ap.add_argument('--poll', type=float, default=0.8)
    ap.add_argument('--invert-yaw', action='store_true', help='左右方向反了加这个')
    ap.add_argument('--invert-pitch', action='store_true', help='上下方向反了加这个')
    args = ap.parse_args()
    if not args.uid:
        print('缺少 BEMFA_UID', file=sys.stderr)
        return 2

    g = Gimbal(args.serial, args.baud)
    # 先读一次当前游标，启动时不执行历史指令，避免云台突然动
    try:
        _, last_unix = latest(args.uid, args.topic)
    except Exception:
        last_unix = 0
    print(f'[gimbal] topic={args.topic} serial={args.serial} step={args.step}°/key')

    while True:
        try:
            payload, unix = latest(args.uid, args.topic)
            if payload and unix > last_unix and payload.get('cmd') == 'gimbal':
                val = str(payload.get('value', '')).strip()
                yaw = -args.step if val == 'left' else (args.step if val == 'right' else 0)
                pitch = -args.step if val == 'up' else (args.step if val == 'down' else 0)
                if args.invert_yaw: yaw = -yaw
                if args.invert_pitch: pitch = -pitch
                if yaw: g.move(1, yaw, args.speed)
                if pitch: g.move(2, pitch, args.speed)
                elif val == 'center':
                    g.send('m1 0 60 400')
                    g.send('m2 0 60 400')
                last_unix = unix
        except Exception as e:
            print('[gimbal] error:', e)
        time.sleep(max(0.3, args.poll))


if __name__ == '__main__':
    raise SystemExit(main())
