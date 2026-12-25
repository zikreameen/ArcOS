#!/usr/bin/env python3
"""Compile a .zarc.txt script into a runnable .zarc app file for Zikriyonium Arc.

  python3 tools/zarc_build.py apps/rain_alarm.zarc.txt --name rain_alarm -o rain_alarm.zarc
"""
import argparse
import struct
import zlib

OPS = {
    "HALT": 0x00, "PUSH": 0x01, "ADD": 0x02, "SUB": 0x03, "MUL": 0x04, "DIV": 0x05,
    "GT": 0x06, "LT": 0x07, "EQ": 0x08, "JMP": 0x09, "JZ": 0x0A, "LOAD": 0x0B, "STORE": 0x0C,
}
SYSCALLS = {"SLEEP_MS": 0x01, "LOG": 0x02, "GPIO_SET": 0x03, "GPIO_GET": 0x04, "ADC_READ": 0x05}


def assemble(lines):
    labels = {}
    code = bytearray()
    fixups = []
    for raw in lines:
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        if line.endswith(":"):
            labels[line[:-1].strip()] = len(code)
            continue
        parts = line.split()
        op = parts[0].upper()
        if op == "PUSH":
            code.append(OPS["PUSH"])
            code.extend(struct.pack("<i", int(parts[1], 0)))
        elif op in ("JMP", "JZ"):
            code.append(OPS[op])
            fixups.append((len(code), parts[1]))
            code.extend(b"\x00\x00")
        elif op in ("LOAD", "STORE"):
            code.append(OPS[op])
            code.append(int(parts[1]))
        elif op in SYSCALLS:
            code.append(0x10)
            code.append(SYSCALLS[op])
        elif op in OPS:
            code.append(OPS[op])
        else:
            raise ValueError(f"Unknown instruction: {line}")
    for pos, lbl in fixups:
        if lbl not in labels:
            raise ValueError(f"Unknown label: {lbl}")
        struct.pack_into("<H", code, pos, labels[lbl])
    return bytes(code)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("src", help="input .zarc.txt assembly file")
    ap.add_argument("--name", required=True, help="app name (max 15 chars)")
    ap.add_argument("-o", "--output", required=True, help="output .zarc file")
    a = ap.parse_args()
    code = assemble(open(a.src, "r", encoding="utf-8").read().splitlines())
    crc = zlib.crc32(code) & 0xFFFFFFFF
    name_b = a.name.encode("ascii")[:15].ljust(16, b"\x00")
    hdr = struct.pack("<IHHII", 0x4352415A, 1, 0, len(code), crc) + name_b
    with open(a.output, "wb") as f:
        f.write(hdr + code)
    print(f"{a.output}: {len(hdr + code)} bytes (app={a.name}, code={len(code)}B, crc32=0x{crc:08x})")


if __name__ == "__main__":
    main()
