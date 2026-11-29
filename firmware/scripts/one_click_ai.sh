#!/usr/bin/env bash
#
# 完全独立的一键：编译 -> 烧录 -> 监视
# 不依赖 VS Code ESP-IDF 插件的 Build/Flash/Monitor 按钮。
#
# 用法：
#   bash scripts/one_click_ai.sh                 # 自动找原生 USB 口
#   bash scripts/one_click_ai.sh /dev/cu.usbmodem31301
#
# 退出监视：Ctrl + ]
#
set -euo pipefail

cd "$(dirname "$0")/.."
source ~/esp/esp-idf/export.sh >/dev/null 2>&1

PORT="${1:-}"
if [ -z "$PORT" ]; then
    PORT="$(python3 scripts/find_ai_port.py)" || {
        echo "❌ 没找到 AI 板（MAC <DEVICE_MAC>）。"
        echo "   现在插着的是：$(ls /dev/cu.usbmodem* 2>/dev/null | tr '\n' ' ')"
        exit 1
    }
fi

if [ -z "$PORT" ] || [ ! -e "$PORT" ]; then
    echo "❌ 没有可用的 USB 串口。请只插 AI 板下面那个 USB 口。"
    exit 1
fi

echo "== 1/3 编译 =="
python3 scripts/build.py alientek/atk-dnesp32s3m-wifi --name atk-dnesp32s3m-wifi

echo
echo "== 2/3 烧录：$PORT =="
cd build
python -m esptool --chip esp32s3 -p "$PORT" --before usb-reset --after hard-reset \
    write-flash @flash_args
cd ..

echo
echo "== 3/3 监视（Ctrl+] 退出） =="
idf.py -p "$PORT" monitor --no-reset
