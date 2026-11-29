#!/usr/bin/env bash
#
# 让 VS Code ESP-IDF 插件在原生 USB 上能自动复位/烧录。
#
# 背景：插件从 build/flasher_args.json 读取 extra_esptool_args.before。
# ESP-IDF 只支持 default-reset / no-reset，而 Mac 的 USB-JTAG 上
# default-reset 会失败、no-reset 又要求手动进下载模式。
# 这里在每次 build 后把它改成 usb-reset：esptool 会通过 USB-JTAG 自动复位，
# 不需要按 BOOT，也不需要拔插。
#
set -euo pipefail

cd "$(dirname "$0")/.."
F="build/flasher_args.json"
[ -f "$F" ] || exit 0

python3 - "$F" <<'PY'
import json
import sys

path = sys.argv[1]
with open(path, "r", encoding="utf-8") as f:
    data = json.load(f)
args = data.setdefault("extra_esptool_args", {})
args["before"] = "usb-reset"
with open(path, "w", encoding="utf-8") as f:
    json.dump(data, f, indent=4)
print("patched flasher_args.json: before=usb-reset")
PY
