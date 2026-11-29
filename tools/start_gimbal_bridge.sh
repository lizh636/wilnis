#!/bin/bash
# 启动云台桥接：小程序 -> 巴法云 -> 串口 -> gimbal_handoff 固件
# 用法：
#   export BEMFA_UID=你的巴法云私钥
#   ./tools/start_gimbal_bridge.sh /dev/cu.usbmodem11201
set -e
cd "$(dirname "$0")/.."
PORT="${1:-/dev/cu.usbmodem11201}"
UID="${BEMFA_UID:-}"
if [ -z "$UID" ]; then echo "缺少 BEMFA_UID"; exit 2; fi
exec /usr/bin/python3 tools/gimbal_bridge_handoff.py \
  --serial "$PORT" \
  --topic labsensor004ctrl \
  --step 8 \
  --speed 60 \
  --uid "$UID"
