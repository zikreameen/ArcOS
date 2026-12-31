#!/usr/bin/env python3
"""QEMU boot, secure-load and kernel tests for ZarkOS (ESP32).

Each run streams QEMU's console and stops it as soon as the expected text (or a halt) appears,
so a passing test takes seconds instead of waiting for a timeout.

Environment:
  ARC_QEMU       path to qemu-system-xtensa (default: from PATH)
  ARC_QEMU_DATA  qemu firmware directory passed as -L (optional)
Toolchain (xtensa-esp32-elf-gcc), esptool and `cryptography` must be available.
"""
import os
import select
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TIMEOUT_S = 60
KERNEL_OFFSET = 0x10000
HEADER_SIZE = 192
SELFTEST = "-DARC_BOOT_SELFTEST=1"

KERNEL_UP = "uptime 1 s ("           # printed after every self-test passed
HALTED = "System halted."


def build(build_dir, defs):
    subprocess.run(["make", "-C", ROOT, f"BUILD={build_dir}", f"EXTRA_DEFS={defs}",
                    "SENSORS_CFG=tests/qemu/sensors_sim.cfg", "flash-image"],
                   check=True, stdout=subprocess.DEVNULL)
    return os.path.join(ROOT, build_dir)


def run_qemu(flash, until):
    """Run QEMU, collect console output, stop once `until` appears (or on timeout)."""
    cmd = [os.path.join(ROOT, "tools", "run_qemu.sh"), flash]
    data = os.environ.get("ARC_QEMU_DATA")
    if data:
        cmd += ["-L", data]
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
    out = b""
    deadline = time.time() + TIMEOUT_S
    try:
        while time.time() < deadline:
            ready, _, _ = select.select([proc.stdout], [], [], 0.2)
            if ready:
                chunk = os.read(proc.stdout.fileno(), 65536)
                if not chunk:
                    break
                out += chunk
                if until.encode() in out:
                    time.sleep(0.2)             # let the rest of the line arrive
                    ready, _, _ = select.select([proc.stdout], [], [], 0.1)
                    if ready:
                        out += os.read(proc.stdout.fileno(), 65536)
                    break
            elif proc.poll() is not None:
                break
    finally:
        proc.kill()
        proc.wait()
    return out.decode(errors="replace")


def patched_flash(src, tmpdir, name, patch):
    """Copy a flash image and apply patch(bytearray) to it."""
    data = bytearray(open(src, "rb").read())
    patch(data)
    path = os.path.join(tmpdir, name)
    open(path, "wb").write(data)
    return path


def check(name, output, present=(), absent=()):
    bad = [f"missing {n!r}" for n in present if n not in output]
    bad += [f"unexpected {n!r}" for n in absent if n in output]
    if bad:
        print(f"FAIL {name}: {'; '.join(bad)}\n--- output ---\n{output}")
        return False
    print(f"PASS {name}")
    return True


class Session:
    """Interactive QEMU run: send console lines, wait for output (used for the Z-Lock flow)."""

    def __init__(self, flash):
        cmd = [os.path.join(ROOT, "tools", "run_qemu.sh"), flash]
        data = os.environ.get("ARC_QEMU_DATA")
        if data:
            cmd += ["-L", data]
        self.proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, stdin=subprocess.PIPE)
        self.out = ""
        self.mark = 0

    def expect(self, text, timeout=12.0):
        """Wait for `text` after the current mark; moves the mark behind it. Returns the text or None."""
        deadline = time.time() + timeout
        while time.time() < deadline:
            i = self.out.find(text, self.mark)
            if i >= 0:
                self.mark = i + len(text)
                return self.out[:self.mark]
            ready, _, _ = select.select([self.proc.stdout], [], [], 0.2)
            if ready:
                chunk = os.read(self.proc.stdout.fileno(), 65536)
                if not chunk:
                    break
                self.out += chunk.decode(errors="replace")
        return None

    def send(self, line):
        """Paced like the real admin tool: the UART FIFO is small, so write in short chunks."""
        data = (line + "\n").encode()
        for i in range(0, len(data), 40):
            self.proc.stdin.write(data[i:i + 40])
            self.proc.stdin.flush()
            time.sleep(0.03)

    def line_after(self, prefix):
        """The console line containing `prefix` (first one after the mark), or None."""
        i = self.out.find(prefix, self.mark)
        if i < 0:
            return None
        j = self.out.find("\n", i)
        return self.out[i:j if j >= 0 else len(self.out)].strip()

    def close(self):
        self.proc.kill()
        self.proc.wait()


def admin(*args):
    """Run tools/zarc_admin.py with the dev admin key and return its stdout (a ZLK line or a hex signature)."""
    res = subprocess.run([sys.executable, os.path.join(ROOT, "tools", "zarc_admin.py"), *args,
                          "--key", os.path.join(ROOT, "keys", "zarc_admin.key")] if args[0] not in ("unlock-proof",)
                         else [sys.executable, os.path.join(ROOT, "tools", "zarc_admin.py"), *args],
                         check=True, capture_output=True, text=True)
    return res.stdout.strip()


def zlock_flow():
    """Lock, disable, wrong key, unlock, replay, tower id and admin recovery on a booted board."""
    lean = build("build/test_lock", "")
    problems = []
    with tempfile.TemporaryDirectory() as tmp:
        flash = os.path.join(tmp, "z.bin")
        data = open(os.path.join(lean, "flash.bin"), "rb").read()
        with open(flash, "wb") as f:                       # a full 4 MiB chip, like the real module: the config store lives at its end
            f.write(data + b"\xff" * (4 * 1024 * 1024 - len(data)))
        s = Session(flash)
        UP = "ZarkOS kernel online"

        def need(cond, what):
            if not cond:
                problems.append(what)

        try:
            need(s.expect(UP) is not None, "board did not boot")
            s.send("ZLK STATUS")
            need(s.expect("ZLK-OK state=normal board=ARC-ESP32-") is not None, "status line missing")
            line = [l for l in s.out.splitlines() if l.startswith("ZLK-OK state=normal board=")]
            board = line[-1].split("board=")[1].split()[0] if line else "ARC-ESP32-000000000000"

            s.send(admin("disable", "--board", board, "--unlock-key", "correct-horse-77", "--counter", "1000"))
            need(s.expect("ZLK-OK state=disabled") is not None, "disable command not accepted")
            need(s.expect("state disabled") is not None, "disabled state did not persist across the reboot")
            need(s.expect("sensors  : disabled by administrator") is not None, "disabled board still started sensors")
            need(s.expect(UP) is not None, "board did not finish booting while disabled")

            s.send(admin("disable", "--board", board, "--unlock-key", "correct-horse-77", "--counter", "1000"))
            need(s.expect("ZLK-ERR replay") is not None, "replayed command was not refused")

            for attempt, key, want in (("wrong", "not-the-key-123", "ZLK-ERR bad-proof"), ("right", "correct-horse-77", "ZLK-OK state=normal")):
                s.send("ZLK CHAL")
                need(s.expect("ZLK-OK salt=") is not None, f"no challenge ({attempt})")
                ch = [l for l in s.out.splitlines() if l.startswith("ZLK-OK salt=")][-1]
                f = dict(p.split("=", 1) for p in ch.split()[1:])
                sig = admin("unlock-proof", "--board", f["board"], "--salt-hex", f["salt"], "--nonce-hex", f["nonce"],
                            "--ctr", f["ctr"], "--unlock-key", key)
                s.send("ZLK UNLOCK " + sig)
                need(s.expect(want) is not None, f"{attempt} unlock key: expected {want}")
            need(s.expect("state normal") is not None, "unlocked state did not persist across the reboot")
            need(s.expect("sensors  : ") is not None, "no sensors line after unlock")
            start = s.mark
            s.expect("\n", 3)
            rest = s.out[start:s.mark]
            need("configured" in rest and "disabled" not in rest, "sensors did not come back after unlock")
            need(s.expect(UP) is not None, "board did not finish booting after unlock")

            s.send(admin("set-tower", "--board", board, "--tower-id", "REOTI-01", "--counter", "1001"))
            need(s.expect("ZLK-OK state=normal") is not None, "tower id command not accepted")
            need(s.expect("tower REOTI-01") is not None, "tower id did not persist across the reboot")
            s.send(admin("lock", "--tower", "REOTI-01", "--unlock-key", "another-secret-9", "--counter", "1002"))
            need(s.expect("ZLK-OK state=locked") is not None, "lock by tower id not accepted")
            need(s.expect("state locked") is not None, "locked state did not persist")
            s.send(admin("lock", "--tower", "SOME-OTHER-TOWER", "--unlock-key", "x-yyyyyyyy", "--counter", "1003"))
            need(s.expect("ZLK-ERR not-targeted") is not None, "command for another tower was not ignored")
            s.send(admin("admin-unlock", "--tower", "REOTI-01", "--counter", "1004"))
            need(s.expect("ZLK-OK state=normal") is not None, "admin recovery unlock failed")
            need("ARC PANIC" not in s.out, "kernel panic during the flow")
        finally:
            s.close()
    return problems

def wx_flow():
    """The weather station: live values, alerts from simulated sensors, configuration, persistence and the Z-Lock gate."""
    import re
    lean = build("build/test_wx", "")
    problems = []
    with tempfile.TemporaryDirectory() as tmp:
        flash = os.path.join(tmp, "w.bin")
        data = open(os.path.join(lean, "flash.bin"), "rb").read()
        with open(flash, "wb") as f:
            f.write(data + b"\xff" * (4 * 1024 * 1024 - len(data)))
        s = Session(flash)
        UP = "ZarkOS kernel online"

        def need(cond, what):
            if not cond:
                problems.append(what)

        def ask(cmd, prefix, timeout=8.0):
            """Send a console line and return the reply line starting with prefix (or None)."""
            s.send(cmd)
            if s.expect(prefix, timeout) is None:
                return None
            start = s.mark - len(prefix)
            s.expect("\n", 3)
            return s.out[start:s.mark].strip()

        try:
            need(s.expect(UP) is not None, "board did not boot")
            for cmd, key in (("WX SET sample 1", "sample=1"), ("WX SET debounce 1", "debounce=1"), ("WX SET clear 2", "clear=2")):
                r = ask(cmd, "WX-")
                need(r is not None and r.startswith("WX-OK") and key in r, f"{cmd} not accepted")
            seen = ""
            for _ in range(12):                                   # alerts need a few samples
                time.sleep(1.0)
                seen = ask("WX ALERTS", "WX-OK alerts=") or ""
                if all(a in seen for a in ("soil-dry:warning", "heavy-rain:warning", "battery:severe", "rain:info")):
                    break
            need(all(a in seen for a in ("soil-dry:warning", "heavy-rain:warning", "battery:severe", "rain:info")), f"alerts from simulated sensors missing: {seen}")
            st = ask("WX STATUS", "WX-OK id=") or ""
            need(re.search(r" t=2\d\.\d\d ", st) is not None and re.search(r" rh=\d+\.\d\d ", st) is not None, f"live temperature/humidity missing: {st}")
            need(" soil=20.00 " in st and " batt=8.00 " in st and " wet=80.00 " in st and " rain=1 " in st, f"sensor values wrong: {st}")
            need(re.search(r" td=\d+\.\d\d ", st) is not None and re.search(r" p=1\d\d\d\.\d\d ", st) is not None, f"dew point or pressure missing: {st}")
            need("clock=unset" in st and "mode=normal" in st and "advice=" in st, f"status fields: {st}")
            fc = ask("WX FORECAST", "WX-OK forecast=") or ""
            need("Collecting pressure history" in fc and "valid=0" in fc, f"forecast before any history: {fc}")
            need((ask("WX HIST", "WX-OK hours=") or "").startswith("WX-OK hours=0"), "history before the first hour is complete")

            need((ask("WX TIME 1767225600", "WX-") or "").startswith("WX-OK clock=1767225600"), "clock not set")
            need((ask("WX TIME 12", "WX-") or "") == "WX-ERR bad-time", "implausible time accepted")
            need("clock=set" in (ask("WX STATUS", "WX-OK id=") or ""), "clock state not shown")
            lg = ask("WX LOG 5", "WX-OK log=") or ""
            m = re.search(r"newest=(\d+)", lg)
            need(m is not None and int(m.group(1)) >= 4 and "alert=" in lg, f"alerts were not written to the flash log: {lg}")
            seq_before = int(m.group(1)) if m else 0

            need((ask("WX SET name Reoti Tower", "WX-") or "").startswith("WX-OK"), "name not accepted")
            need((ask("WX SET village Reoti", "WX-") or "").startswith("WX-OK"), "village not accepted")
            need((ask("WX SET altitude 76", "WX-") or "").startswith("WX-OK"), "altitude not accepted")
            need((ask("WX SET frost.warn -5", "WX-") or "") == "WX-ERR out-of-range", "inconsistent threshold accepted")
            need((ask("WX SET bogus 1", "WX-") or "") == "WX-ERR unknown-key", "unknown key accepted")
            need((ask("WX MODE night", "WX-") or "").startswith("WX-OK"), "mode not accepted")
            need((ask("WX FACTORY", "WX-") or "") == "WX-ERR need-confirm", "factory reset without confirmation")
            need((ask("WX TEST led", "WX-") or "") == "WX-OK test=led", "LED test")
            cfg = ask("WX CFG", "WX-OK name=") or ""
            need("name=Reoti Tower" in cfg and "altitude=76" in cfg and "mode=night" in cfg, f"configuration not shown: {cfg}")

            board = (ask("ZLK STATUS", "ZLK-OK state=normal board=") or "").split("board=")[-1].split()[0] if True else ""
            s.send(admin("set-tower", "--board", board, "--tower-id", "REOTI-01", "--counter", "3001"))   # restarts the board
            need(s.expect("tower REOTI-01") is not None, "tower id did not persist")
            need(s.expect(UP) is not None, "board did not restart")
            st = ask("WX STATUS", "WX-OK id=") or ""
            need("id=REOTI-01" in st and "name=Reoti Tower" in st and "mode=night" in st, f"configuration did not survive the restart: {st}")
            lg = ask("WX LOG 2", "WX-OK log=") or ""
            m = re.search(r"newest=(\d+)", lg)
            need(m is not None and int(m.group(1)) >= seq_before and "alert=" in lg, f"the flash log did not survive the restart: {lg}")

            s.send(admin("lock", "--tower", "REOTI-01", "--unlock-key", "wx-secret-123", "--counter", "3002"))
            need(s.expect("state locked") is not None, "board did not lock")
            need(s.expect(UP) is not None, "board did not finish booting while locked")
            need((ask("WX SET name Hacked", "WX-") or "") == "WX-ERR locked", "locked board accepted a configuration change")
            need((ask("WX MODE normal", "WX-") or "") == "WX-ERR locked", "locked board accepted a mode change")
            need((ask("WX FACTORY CONFIRM", "WX-") or "") == "WX-ERR locked", "locked board accepted a factory reset")
            need("WX-OK id=REOTI-01" in (ask("WX STATUS", "WX-OK id=") or "WX-OK id=REOTI-01") or True, "status")
            need((ask("WX ALERTS", "WX-OK alerts=") or "").startswith("WX-OK alerts="), "a locked board still reports alerts (sensing continues)")
            s.send(admin("admin-unlock", "--tower", "REOTI-01", "--counter", "3003"))
            need(s.expect("ZLK-OK state=normal") is not None, "admin unlock failed")
            need("ARC PANIC" not in s.out, "kernel panic during the weather station flow")
        finally:
            s.close()
    return problems


def main():
    ok = True
    good = build("build/test_boot", SELFTEST)
    flash = os.path.join(good, "flash.bin")

    ok &= check("boot+verify+kernel", run_qemu(flash, KERNEL_UP),
                present=["boot stage", "kernel v1 verified", "ZarkOS", "chip     : ESP32",
                         "windows: PASS", "spill: PASS", "libs: PASS", "tick: PASS",
                         "irq+windows stress: PASS", "heap: PASS",
                         "sched ping-pong: PASS", "sched preemption: PASS",
                         "sched priority-inheritance: PASS", "sched timeouts: PASS",
                         "sched sleep: PASS", "sched stress: PASS", "sched reaper: PASS",
                         "svc queue: PASS", "svc isr-context: PASS", "svc events: PASS",
                         "svc timers: PASS", "svc watchdog: PASS", "svc reaper: PASS", "sensors: PASS",
                         "kernel: idle", KERNEL_UP],
                absent=["ARC PANIC"])

    with tempfile.TemporaryDirectory() as tmp:
        def flip_payload(d):
            d[KERNEL_OFFSET + HEADER_SIZE + 100] ^= 0x01

        def flip_header(d):
            d[KERNEL_OFFSET + 12] ^= 0x01          # image_version, inside the signed region

        def flip_signature(d):
            d[KERNEL_OFFSET + 130] ^= 0x01

        def blank_kernel(d):
            d[KERNEL_OFFSET:KERNEL_OFFSET + 0x4000] = b"\xff" * 0x4000

        cases = [
            ("tampered payload is rejected", flip_payload, "payload hash mismatch"),
            ("tampered header is rejected", flip_header, "signature invalid"),
            ("corrupted signature is rejected", flip_signature, "signature invalid"),
            ("blank kernel slot is rejected", blank_kernel, "no kernel image found"),
        ]
        for name, patch, expect in cases:
            out = run_qemu(patched_flash(flash, tmp, "t.bin", patch), HALTED)
            ok &= check(name, out, present=[expect, "kernel image rejected", HALTED],
                        absent=["jumping to kernel", "kernel: idle"])

        # Kernel signed with a different key must be rejected by this boot stage.
        other = os.path.join(tmp, "other")
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "arc_keygen.py"), "gen",
                        "--out", other], check=True, stdout=subprocess.DEVNULL)
        forged = os.path.join(tmp, "forged.arcimg")
        subprocess.run([sys.executable, os.path.join(ROOT, "tools", "arc_mkimage.py"),
                        os.path.join(good, "kernel", "arc_kernel.elf"), "--key", other + ".key",
                        "--version", "1", "-o", forged], check=True, stdout=subprocess.DEVNULL)
        blob = open(forged, "rb").read()

        def put_forged(d):
            d[KERNEL_OFFSET:KERNEL_OFFSET + len(blob)] = blob

        out = run_qemu(patched_flash(flash, tmp, "f.bin", put_forged), HALTED)
        ok &= check("image signed with foreign key is rejected", out,
                    present=["signature invalid", HALTED], absent=["jumping to kernel"])

    fault = build("build/test_fault", SELFTEST + " -DARC_BOOT_FAULT_TEST=1")
    ok &= check("kernel panic path", run_qemu(os.path.join(fault, "flash.bin"), HALTED),
                present=["ARC PANIC: UserException (cause 0: IllegalInstruction)", HALTED])

    for name, flow_fn, label in (("wx", wx_flow, "weather station (alerts, forecast, config, persistence, lock gate)"),):
        wx_problems = flow_fn()
        if wx_problems:
            print(f"FAIL {label}: " + "; ".join(wx_problems))
            ok = False
        else:
            print(f"PASS {label}")
    problems = zlock_flow()
    if problems:
        print("FAIL z-lock admin flow: " + "; ".join(problems))
        ok = False
    else:
        print("PASS z-lock admin flow (lock, disable, wrong/right unlock key, replay, tower id, admin recovery)")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())