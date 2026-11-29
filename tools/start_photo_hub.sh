#!/bin/bash
# 电脑图床一键启动：
#   1. 本地抓摄像头 /capture
#   2. Cloudflare Tunnel 暴露公网 HTTPS
#   3. 把公网 URL 发到巴法云 camera001，供小程序读取
#
# 用法：
#   export BEMFA_UID=你的巴法云私钥
#   ./tools/start_photo_hub.sh http://<CAMERA_IP>/capture
set -e
cd "$(dirname "$0")/.."
CAM="${1:-http://<CAMERA_IP>/capture}"
UID="${BEMFA_UID:-}"
if [ -z "$UID" ]; then
  echo "缺少 BEMFA_UID"; exit 2
fi

mkdir -p /tmp/wilnis_hub
if ! pgrep -f "photo_server.py" >/dev/null; then
  nohup python3 tools/photo_server.py --cam "$CAM" --port 8765 --interval 1 > /tmp/wilnis_hub/photo.log 2>&1 &
  echo $! > /tmp/wilnis_hub/photo.pid
  sleep 2
fi

nohup tools/bin/cloudflared tunnel --url http://127.0.0.1:8765 --no-autoupdate > /tmp/wilnis_hub/tunnel.log 2>&1 &
echo $! > /tmp/wilnis_hub/tunnel.pid
for i in $(seq 1 30); do
  URL=$(grep -oE 'https://[a-z0-9-]+\.trycloudflare\.com' /tmp/wilnis_hub/tunnel.log | tail -1 || true)
  [ -n "$URL" ] && break
  sleep 1
done

if [ -z "$URL" ]; then
  echo "没有拿到 tunnel URL，看 /tmp/wilnis_hub/tunnel.log"; exit 1
fi

IMG="$URL/latest.jpg"
curl -sS -m 15 -X POST "https://pro.bemfa.com/v1/createTopic" \
  -H "Content-Type: application/json" \
  -d "{\"uid\":\"$UID\",\"topic\":\"camera001\",\"type\":1}" >/dev/null 2>&1 || true
curl -sS -m 15 -X POST "https://apis.bemfa.com/va/postJsonMsg" \
  -H "Content-Type: application/json" \
  -d "{\"uid\":\"$UID\",\"topic\":\"camera001\",\"type\":1,\"msg\":\"$IMG\"}" >/dev/null

echo "本地图片: http://127.0.0.1:8765/latest.jpg"
echo "公网图片: $IMG"
echo
echo "把下面这个域名加到微信公众平台 downloadFile 合法域名："
echo "$(echo "$URL" | sed -E 's#https://##')"
echo
echo "手机/小程序打开后如果没图，先测："
echo "curl -I '$IMG'"
