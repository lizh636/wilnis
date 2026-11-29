#!/usr/bin/env python3
"""Query an ATK-LORA-01 module in AT/configuration mode.

Wiring (module in AT mode):
    module MD0  -> GND          (AT/config mode)
    module AUX  -> leave open
    module TXD  -> USB-TTL RXD
    module RXD  -> USB-TTL TXD
    module GND  -> USB-TTL GND
    module VCC  -> 3.3V or 5V (module supports 3.3-5V)

AT mode UART is fixed at 115200 8N1. Commands must end with CRLF.
"""
import argparse
import sys
import time

import serial


DEFAULT_COMMANDS = [
    "AT",
    "AT+MODEL?",
    "AT+WLRATE?",
    "AT+ADDR?",
    "AT+UART?",
]


def main() -> int:
    parser = argparse.ArgumentParser(description="ATK-LORA-01 AT mode query tool")
    parser.add_argument("--port", required=True, help="e.g. /dev/cu.usbserial-1420")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--cmd", action="append", help="extra command; can repeat")
    parser.add_argument("--set-defaults", action="store_true",
                        help="write common defaults (channel 23, addr 0, 9600, 19.2K)")
    args = parser.parse_args()

    commands = list(DEFAULT_COMMANDS)
    if args.set_defaults:
        commands += [
            "AT+WLRATE=23,5",
            "AT+ADDR=0,0",
            "AT+UART=9600,0",
            "AT+FLASH=1",
            "AT+RESET",
        ]
    if args.cmd:
        commands += args.cmd

    try:
        ser = serial.Serial(args.port, args.baud, timeout=0.5)
    except Exception as exc:  # noqa: BLE001
        print(f"open {args.port} failed: {exc}", file=sys.stderr)
        return 1

    # Some USB-TTL adapters hold DTR/RTS; keep them deasserted so the module is not reset.
    try:
        ser.dtr = False
        ser.rts = False
    except Exception:  # noqa: BLE001
        pass
    time.sleep(0.2)
    ser.reset_input_buffer()

    print(f"port={args.port} baud={args.baud}  (MD0 must be GND)")
    for cmd in commands:
        ser.write((cmd + "\r\n").encode("ascii"))
        ser.flush()
        time.sleep(0.5)
        data = ser.read(4096)
        text = data.decode("utf-8", "replace").strip()
        print(f">>> {cmd}")
        print(text if text else "(no response)")
        print()

    ser.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
