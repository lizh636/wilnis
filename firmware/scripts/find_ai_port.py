#!/usr/bin/env python3
"""Print the /dev/cu.usbmodem* port of the AI board (MAC <DEVICE_MAC>).

Two ESP32-S3 boards can be plugged in at once; the usbmodem suffix changes
with the physical USB port, so never hard-code it in scripts.
"""
import re
import subprocess
import sys
from pathlib import Path

AI_MACS = {"<DEVICE_MAC_1>", "<DEVICE_MAC_2>"}   # 填你自己板子的 USB 序列号（可用 system_profiler 查）

def main() -> int:
    try:
        out = subprocess.check_output(["ioreg", "-p", "IOUSB", "-w0", "-l"], text=True)
    except Exception as exc:  # noqa: BLE001
        print(f"ioreg failed: {exc}", file=sys.stderr)
        return 1

    # Blocks look like:
    #   +-o USB JTAG/serial debug unit@03120000 ...
    #         "USB Serial Number" = "<DEVICE_MAC_1>"
    pattern = re.compile(
        r"USB JTAG/serial debug unit@([0-9A-Fa-f]+)(.*?)(?=USB JTAG/serial debug unit@|\Z)",
        re.S,
    )
    for match in pattern.finditer(out):
        location = match.group(1)
        body = match.group(2)
        serial = re.search(r'"USB Serial Number"\s*=\s*"([^"]+)"', body)
        if not serial or serial.group(1).upper() not in AI_MACS:
            continue
        # 03120000 -> suffix 31201, 03130000 -> 31301
        suffix = location[1:4] + "01"
        port = f"/dev/cu.usbmodem{suffix}"
        if Path(port).exists():
            print(port)
            return 0
        print(f"found AI board at {location}, but {port} does not exist", file=sys.stderr)
        return 1

    print("AI board not found (expected one of " + ", ".join(sorted(AI_MACS)) + ")", file=sys.stderr)
    return 1

if __name__ == "__main__":
    raise SystemExit(main())
