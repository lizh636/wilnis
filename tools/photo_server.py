#!/usr/bin/env python3
"""电脑本地图片服务：每秒抓摄像头 /capture，供 Cloudflare Tunnel 暴露。
访问 http://127.0.0.1:8765/latest.jpg 永远是最新一张。
"""
import argparse, threading, time, urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

state = {'jpg': b'', 'at': 0, 'err': ''}

def grab_loop(url, interval):
    while True:
        try:
            with urllib.request.urlopen(url, timeout=5) as r:
                data = r.read()
            if len(data) > 500:
                state['jpg'] = data
                state['at'] = time.time()
                state['err'] = ''
        except Exception as e:
            state['err'] = str(e)
        time.sleep(interval)

class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path.startswith('/latest.jpg'):
            data = state['jpg']
            if not data:
                self.send_response(503); self.end_headers(); self.wfile.write(b'no frame'); return
            self.send_response(200)
            self.send_header('Content-Type', 'image/jpeg')
            self.send_header('Content-Length', str(len(data)))
            self.send_header('Cache-Control', 'no-store, no-cache, must-revalidate')
            self.send_header('Pragma', 'no-cache')
            self.end_headers()
            self.wfile.write(data)
            return
        if self.path == '/' or self.path.startswith('/index'):
            html = ('<!doctype html><meta charset="utf-8"><title>微边星域 · 现场</title>'
                    '<style>body{background:#0a0e17;color:#dfe7f3;text-align:center;font-family:sans-serif}'
                    'img{max-width:96vw;max-height:88vh;border:1px solid #34445c;border-radius:8px}</style>'
                    '<h2>微边星域 · 现场画面</h2><img src="/latest.jpg?t=' + str(int(time.time())) + '">'
                    '<script>setInterval(()=>{document.querySelector("img").src="/latest.jpg?t="+Date.now()},1000)</script>')
            b = html.encode('utf-8')
            self.send_response(200); self.send_header('Content-Type', 'text/html; charset=utf-8')
            self.send_header('Content-Length', str(len(b))); self.end_headers(); self.wfile.write(b)
            return
        self.send_response(404); self.end_headers()

    def log_message(self, *args):
        pass

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--cam', default='http://<CAMERA_IP>/capture')
    ap.add_argument('--port', type=int, default=8765)
    ap.add_argument('--interval', type=float, default=1.0)
    args = ap.parse_args()
    threading.Thread(target=grab_loop, args=(args.cam, args.interval), daemon=True).start()
    print(f'photo server http://127.0.0.1:{args.port}/latest.jpg  cam={args.cam}')
    ThreadingHTTPServer(('127.0.0.1', args.port), Handler).serve_forever()

if __name__ == '__main__':
    main()
