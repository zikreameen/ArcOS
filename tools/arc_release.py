#!/usr/bin/env python3
"""
Package a Zikriyonium Arc build into a release folder + zip anyone can flash.

  python3 tools/arc_release.py --version 0.1.0 --chip esp32 \
      --boot build/wroom32_devkit/boot/arc_boot.bin \
      --kernel build/wroom32_devkit/kernel/arc_kernel.arcimg \
      --flash-script tools/flash.ps1 --out dist

Output: dist/zikriyonium-arc-<version>-<chip>/{boot,kernel,flash.ps1,flash.sh,manifest.json,
SHA256SUMS,README.txt} and dist/zikriyonium-arc-<version>-<chip>.zip. Set SOURCE_DATE_EPOCH for
byte-identical re-packaging.
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import time
import zipfile

BOOT_OFFSET = 0x1000
KERNEL_OFFSET = 0x10000
IMAGE_MAGIC = b"ARCK"

FLASH_SH = """#!/usr/bin/env bash
# Flash Zikriyonium Arc {version} ({chip}). Usage: ./flash.sh /dev/ttyUSB0 [--monitor]
set -euo pipefail
PORT="${{1:?usage: ./flash.sh <serial-port>}}"
cd "$(dirname "$0")"
python3 -m esptool --chip {chip} --port "$PORT" --baud 460800 write_flash \\
    0x{boot_off:x} boot/arc_boot.bin 0x{kernel_off:x} kernel/arc_kernel.arcimg
echo "Done. Open a serial monitor at 115200 baud to see the boot log."
"""

README = """Zikriyonium Arc {version} for {chip}
===================================
Contents
  boot/arc_boot.bin          boot stage  (flash at 0x{boot_off:x})
  kernel/arc_kernel.arcimg   signed kernel image (flash at 0x{kernel_off:x})
  manifest.json, SHA256SUMS  integrity information

Install (Windows, PowerShell):
  1. Install Python 3 and esptool:  pip install esptool
  2. Plug in the board and find its COM port (Device Manager).
  3. powershell -ExecutionPolicy Bypass -File .\\flash.ps1 -Port COM4 -Dir . -Monitor

Install (Linux / macOS):
  pip install esptool
  ./flash.sh /dev/ttyUSB0

The boot stage verifies the kernel's Ed25519 signature before running it; an image that was
modified after signing will refuse to boot.
Verify your download first:  sha256sum -c SHA256SUMS
"""


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(65536), b""):
            h.update(block)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", required=True)
    ap.add_argument("--chip", default="esp32")
    ap.add_argument("--boot", required=True)
    ap.add_argument("--kernel", required=True)
    ap.add_argument("--flash-script", help="Windows flasher to include (tools/flash.ps1)")
    ap.add_argument("--out", default="dist")
    ap.add_argument("--prod-pub", help="production public key (.pub); verifies kernel signature and blocks dev-signed releases")
    a = ap.parse_args()

    for p in (a.boot, a.kernel):
        if not os.path.isfile(p) or os.path.getsize(p) == 0:
            sys.exit(f"error: missing or empty file: {p}")
    with open(a.kernel, "rb") as f:
        kbytes = f.read()
        if len(kbytes) < 192 or kbytes[:4] != IMAGE_MAGIC:
            sys.exit("error: kernel image does not start with the ARCK magic - is this a signed kernel image?")
    key_id = None
    if a.prod_pub:
        if not os.path.isfile(a.prod_pub):
            sys.exit(f"error: missing production public key: {a.prod_pub}")
        from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PublicKey
        pub_bytes = bytes.fromhex(open(a.prod_pub, "r", encoding="utf-8").read().strip())
        if len(pub_bytes) != 32:
            sys.exit(f"error: invalid production public key length in {a.prod_pub}")
        try:
            Ed25519PublicKey.from_public_bytes(pub_bytes).verify(kbytes[128:192], kbytes[:128])
        except Exception:
            sys.exit(f"REFUSED: {a.kernel} is NOT signed by the production key for {a.prod_pub} (dev-signed release blocked!)")
        key_id = pub_bytes[:4].hex()
    if not all(c.isdigit() or c in ".-+_abcdefghijklmnopqrstuvwxyz" for c in a.version.lower()):
        sys.exit("error: --version may only contain letters, digits and . - + _")

    epoch = int(os.environ.get("SOURCE_DATE_EPOCH", time.time()))
    name = f"zikriyonium-arc-{a.version}-{a.chip}"
    root = os.path.join(a.out, name)
    if os.path.exists(root):
        shutil.rmtree(root)
    os.makedirs(os.path.join(root, "boot"))
    os.makedirs(os.path.join(root, "kernel"))
    shutil.copyfile(a.boot, os.path.join(root, "boot", "arc_boot.bin"))
    shutil.copyfile(a.kernel, os.path.join(root, "kernel", "arc_kernel.arcimg"))
    if a.flash_script:
        shutil.copyfile(a.flash_script, os.path.join(root, "flash.ps1"))
    fmt = dict(version=a.version, chip=a.chip, boot_off=BOOT_OFFSET, kernel_off=KERNEL_OFFSET)
    with open(os.path.join(root, "flash.sh"), "w", newline="\n") as f:
        f.write(FLASH_SH.format(**fmt))
    os.chmod(os.path.join(root, "flash.sh"), 0o755)
    with open(os.path.join(root, "README.txt"), "w", newline="\n") as f:
        f.write(README.format(**fmt))

    files = {}
    for rel in ("boot/arc_boot.bin", "kernel/arc_kernel.arcimg"):
        p = os.path.join(root, rel)
        files[rel] = {"size": os.path.getsize(p), "sha256": sha256(p)}
    manifest = {
        "name": "Zikriyonium Arc",
        "version": a.version,
        "chip": a.chip,
        "built_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(epoch)),
        "flash": [
            {"offset": BOOT_OFFSET, "file": "boot/arc_boot.bin"},
            {"offset": KERNEL_OFFSET, "file": "kernel/arc_kernel.arcimg"},
        ],
        **({"key_id": key_id} if key_id else {}),
        "files": files,
    }
    with open(os.path.join(root, "manifest.json"), "w", newline="\n") as f:
        json.dump(manifest, f, indent=2, sort_keys=True)
        f.write("\n")

    listing = sorted(r for r in ("boot/arc_boot.bin", "kernel/arc_kernel.arcimg", "manifest.json", "flash.sh",
                                  "README.txt") + (("flash.ps1",) if a.flash_script else ()))
    with open(os.path.join(root, "SHA256SUMS"), "w", newline="\n") as f:
        for rel in listing:
            f.write(f"{sha256(os.path.join(root, rel))}  {rel}\n")

    zpath = os.path.join(a.out, name + ".zip")
    with zipfile.ZipFile(zpath, "w", zipfile.ZIP_DEFLATED) as z:
        for rel in listing + ["SHA256SUMS"]:
            info = zipfile.ZipInfo(f"{name}/{rel}", date_time=time.gmtime(epoch)[:6])
            info.external_attr = (0o755 if rel == "flash.sh" else 0o644) << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            with open(os.path.join(root, rel), "rb") as src:
                z.writestr(info, src.read())
    print(f"release folder: {root}")
    print(f"release zip   : {zpath} ({os.path.getsize(zpath)} bytes, sha256 {sha256(zpath)[:16]}...)")


if __name__ == "__main__":
    main()
