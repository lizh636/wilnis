#!/usr/bin/env python3
"""把 ESP32-S3-CAM 的 /capture 定时上传到巴法云图云，供小程序观察室显示。

用法：
  export BEMFA_UID=你的巴法云私钥
  python3 tools/camera_upload.py --cam http://192.168.5.1/capture --topic cam01 --interval 3

仅本机运行，不要把 UID 写进小程序或公开仓库。
"""
import argparse, os, sys, time, urllib.request, urllib.error

API = 'https://apis.bemfa.com/vb/api/v1/imagesUploadBin'

def fetch(url, timeout=10):
    req = urllib.request.Request(url, headers={'User-Agent': 'wilnis-cam/1.0'})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()

def upload(jpg, uid, topic, timeout=20):
    req = urllib.request.Request(API, data=jpg, method='POST', headers={
        'Content-Type': 'image/jpg',
        'Authorization': uid,
        'Authtopic': topic,
    })
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read().decode('utf-8', 'replace')

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cam', default='http://192.168.5.1/capture', help='ESP32-CAM /capture')
    ap.add_argument('--topic', default='cam01', help='巴法云图云图片主题')
    ap.add_argument('--interval', type=float, default=3.0, help='上传间隔秒')
    ap.add_argument('--uid', default=os.environ.get('BEMFA_UID', ''), help='巴法云私钥')
    ap.add_argument('--test-image', default='', help='不上摄像头，上传本地图片测试')
    args = ap.parse_args()
    if not args.uid:
        print('缺少 BEMFA_UID 环境变量或 --uid', file=sys.stderr)
        return 2
    print(f'[cam] camera={args.cam} topic={args.topic} interval={args.interval}s')
    while True:
        try:
            jpg = open(args.test_image, 'rb').read() if args.test_image else fetch(args.cam)
            if len(jpg) < 1000:
                raise RuntimeError('图片太小')
            res = upload(jpg, args.uid, args.topic)
            print(time.strftime('%H:%M:%S'), 'uploaded', len(jpg), 'bytes', res[:180], flush=True)
            if args.test_image:
                break
        except Exception as e:
            print(time.strftime('%H:%M:%S'), 'failed:', e, flush=True)
        time.sleep(max(1.0, args.interval))
    return 0

if __name__ == '__main__':
    raise SystemExit(main())
