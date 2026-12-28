#!/usr/bin/env python3
# End-to-end pty regression tests for firmware/tests/bench/capture_entropy.py
# SPDX-License-Identifier: BSD-3-Clause
"""End-to-end tests for capture_entropy.py against a fake pico-bench on a pty.

Emulates the bench CLI protocol from firmware/src/apps/main_bench.c closely
enough to exercise every host-side code path: usage-banner handshake (with
stale residue), exact-count binary streams, ERR marker split across reads,
mid-stream marker false positives, stalls, excess trailing bytes / CR/LF
expansion detection, RNG90 trickle, selftest/lockdown, diag verdicts, port
selection, and the tier flow with RNG90 auto-detection.
"""
import hashlib
import importlib.util
import json
import os
import pty
import select
import shutil
import subprocess
import sys
import tempfile
import threading
import time

SCRIPT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "capture_entropy.py")

USAGE_LINE = (b"Commands: selftest | lockdown | glitch-bench <0..3> [ms] | "
              b"fault-test <mode> [reboot] | trng-raw <B> | trng-restart <N> <B> "
              b"| rng90-raw <B> [sleep|awake] | combined <B> | rng90-test\n")
ERR_MARKER = b"ERR trng-raw: -5\n"  # 17 bytes


class FakeBench:
    def __init__(self, crlf=False):
        self.master, self.slave = pty.openpty()
        self.port = os.ttyname(self.slave)
        self.stop = False
        self.crlf = crlf
        self.first_handshake = True
        self.sent = {}  # command -> (total_bytes, sha256_hex)
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def w(self, data):
        if self.crlf:
            data = data.replace(b"\n", b"\r\n")
        view = memoryview(data)
        while view:
            try:
                n = os.write(self.master, view)
            except BlockingIOError:
                select.select([], [self.master], [], 5.0)
                continue
            view = view[n:]

    def record_and_stream(self, cmd, data, chunk=4096):
        self.sent[cmd] = (len(data), hashlib.sha256(data).hexdigest())
        for off in range(0, len(data), chunk):
            self.w(data[off:off + chunk])

    def stream_trickle(self, cmd, n, delay=0.003):
        data = os.urandom(n)
        self.sent[cmd] = (n, hashlib.sha256(data).hexdigest())
        for off in range(0, n, 32):
            self.w(data[off:off + 32])
            time.sleep(delay)

    def run(self):
        buf = b""
        while not self.stop:
            r, _, _ = select.select([self.master], [], [], 0.2)
            if not r:
                continue
            try:
                data = os.read(self.master, 4096)
            except OSError:
                break
            if not data:
                continue
            buf += data
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                try:
                    self.handle(line.decode("ascii", "replace").strip())
                except Exception as e:  # keep the fake alive no matter what
                    sys.stderr.write("fake handler error: %s\n" % e)

    def handle(self, line):
        known = ("selftest", "lockdown", "glitch-bench", "fault-test",
                 "trng-raw", "trng-restart", "rng90-raw", "combined", "rng90-test")
        if not any(line == k or line.startswith(k + " ") for k in known):
            if self.first_handshake:
                # Residue of an aborted earlier stream, flushed ahead of the
                # banner by the device's stdout buffer (main_bench.c behavior).
                self.first_handshake = False
                self.w(os.urandom(5000))
            self.w(USAGE_LINE)
        elif line == "selftest":
            self.w(b"=== xorbit-pi BENCH SELFTEST ===\n")
            self.w(b"Secret BSS  : PASS (4096 bytes zeroed at boot)\n")
            self.w(b"Fault Traps : PASS (SHCSR=0x000F0000)\n")
            self.w(b"Dual SHA-256: PASS (err=0)\n")
            self.w(b"RP2350 TRNG : PASS (err=0)\n")
            self.w(b"RNG90 Probe : ABSENT\n")
            self.w(b"Board       : Pico-LCD-1.3 (240x240, profile=lcd13, bl=90%)\n")
            self.w(b"=== SELFTEST DONE ===\n")
        elif line == "lockdown":
            self.w(b"=== xorbit-pi SECURITY & LOCKDOWN STATUS ===\n")
            self.w(b"OTP Lockdown: DEV_UNLOCKED (CRITICAL=0x000000 ...)\n")
            self.w(b"=== STATUS DONE ===\n")
        elif line.startswith("trng-raw "):
            n = int(line.split()[1])
            cmd = "trng-raw %d" % n
            if n == 111111:
                # Two ERR-lookalike byte sequences inside a healthy stream:
                # one mid-chunk, one straddling the host's 64KB read boundary
                # (bytes 65530..65546). The capture must complete with every
                # byte preserved.
                body = os.urandom(n - 2 * len(ERR_MARKER))
                data = (body[:50000] + ERR_MARKER
                        + body[50000:65513] + ERR_MARKER + body[65513:])
                assert len(data) == n
                self.record_and_stream(cmd, data)
            elif n == 222222:
                data = os.urandom(100000)
                self.sent[cmd] = (len(data), hashlib.sha256(data).hexdigest())
                self.w(data)
                self.w(b"ERR trng-raw: -6\n")  # fail-closed abort mid-stream
            elif n == 333333:
                data = os.urandom(66666)
                self.sent[cmd] = (len(data), hashlib.sha256(data).hexdigest())
                self.w(data)  # then silence: wedge/stall emulation
            elif n == 44444:
                # Simulate excess trailing bytes (e.g. pico_stdio CR/LF expansion).
                data = os.urandom(n + 50)
                self.record_and_stream(cmd, data)
            else:
                self.record_and_stream(cmd, os.urandom(n))
        elif line.startswith("trng-restart "):
            _, a, b = line.split()
            self.record_and_stream(line, os.urandom(int(a) * int(b)))
        elif line.startswith("rng90-raw "):
            n = int(line.split()[1])
            cmd = "rng90-raw %d awake" % n
            if n == 4096:
                data = os.urandom(1024)
                self.sent[cmd] = (len(data), hashlib.sha256(data).hexdigest())
                self.w(data)
                self.w(b"ERR rng90-raw: -14\n")
            else:
                self.stream_trickle(cmd, n)
        elif line.startswith("combined "):
            n = int(line.split()[1])
            self.record_and_stream(line, os.urandom(n))

    def close(self):
        self.stop = True
        self.thread.join(timeout=5.0)
        os.close(self.master)
        os.close(self.slave)


RESULTS = []


def check(name, cond, detail=""):
    RESULTS.append((name, bool(cond), detail))
    print("%-4s %s%s" % ("OK" if cond else "FAIL", name,
                         ("  [%s]" % detail) if detail and not cond else ""))


def run_script(fake, out_dir, *cli):
    shutil.rmtree(out_dir, ignore_errors=True)
    os.makedirs(out_dir, exist_ok=True)
    argv = [sys.executable, SCRIPT, "--port", fake.port, "--out-dir", out_dir]
    argv += list(cli)
    p = subprocess.run(argv, capture_output=True, timeout=300)
    return p.returncode, p.stdout.decode(errors="replace"), p.stderr.decode(errors="replace")


def find(out_dir, pattern, suffix=".bin"):
    """File whose name starts with pattern and ends with suffix, preferring
    .incomplete.bin when both exist."""
    inc = None
    plain = None
    for name in sorted(os.listdir(out_dir)):
        if not name.startswith(pattern):
            continue
        if name.endswith(".incomplete" + suffix):
            inc = os.path.join(out_dir, name)
        elif name.endswith(suffix):
            plain = os.path.join(out_dir, name)
    return inc or plain


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        h.update(f.read())
    return h.hexdigest()


def sidecar(out_dir, pattern):
    for name in sorted(os.listdir(out_dir)):
        if name.startswith(pattern) and name.endswith(".json"):
            with open(os.path.join(out_dir, name)) as f:
                return json.load(f)
    return None


def main():
    work = tempfile.mkdtemp(prefix="xorbit-capture-test-")
    try:
        fake = FakeBench()
        time.sleep(0.2)

        # --- 1. Clean capture (also exercises stale-residue handshake drain) ---
        d = os.path.join(work, "s1")
        rc, out, err = run_script(fake, d, "trng-raw", "65536")
        f1 = find(d, "trng_raw_64KB_")
        sc = sidecar(d, "trng_raw_64KB_")
        check("s1 rc==0", rc == 0, "rc=%d stderr=%s" % (rc, err[-300:]))
        check("s1 size", f1 and os.path.getsize(f1) == 65536,
              str(f1 and os.path.getsize(f1)))
        check("s1 sha matches device stream",
              f1 and sha256_file(f1) == fake.sent["trng-raw 65536"][1])
        check("s1 sidecar complete", sc and sc["complete"] is True
              and sc["received_bytes"] == 65536 and sc["status"] == "complete")

        # --- 2. ERR-lookalike bytes mid-stream are kept as entropy ---
        d = os.path.join(work, "s2")
        rc, out, err = run_script(fake, d, "trng-raw", "111111")
        f2 = find(d, "trng_raw_111111B_")
        check("s2 rc==0 (no false abort)", rc == 0, "rc=%d" % rc)
        check("s2 size 111111", f2 and os.path.getsize(f2) == 111111,
              str(f2 and os.path.getsize(f2)))
        check("s2 sha matches (markers preserved)",
              f2 and sha256_file(f2) == fake.sent["trng-raw 111111"][1])

        # --- 3. Fail-closed device error mid-stream ---
        d = os.path.join(work, "s3")
        rc, out, err = run_script(fake, d, "trng-raw", "222222")
        f3 = find(d, "trng_raw_222222B_")
        sc = sidecar(d, "trng_raw_222222B_")
        check("s3 rc==2", rc == 2, "rc=%d" % rc)
        check("s3 incomplete.bin", f3 and f3.endswith(".incomplete.bin"), str(f3))
        check("s3 exact clean prefix 100000",
              f3 and os.path.getsize(f3) == 100000 and sha256_file(f3)
              == fake.sent["trng-raw 222222"][1],
              str(f3 and os.path.getsize(f3)))
        check("s3 no ERR text in file",
              f3 and b"ERR trng" not in open(f3, "rb").read()[-64:])
        check("s3 sidecar device_error",
              sc and sc["complete"] is False and sc["device_error"]["code"] == -6
              and sc["device_error"]["name"] == "XORBIT_ERR_TRNG_VN",
              json.dumps(sc and sc.get("device_error")))
        check("s3 stderr names the error",
              "XORBIT_ERR_TRNG_VN (-6)" in err)

        # --- 4. Stall detection (wedge / silent death) ---
        d = os.path.join(work, "s4")
        rc, out, err = run_script(fake, d, "--stall", "2", "trng-raw", "333333")
        f4 = find(d, "trng_raw_333333B_")
        sc = sidecar(d, "trng_raw_333333B_")
        check("s4 rc==2", rc == 2, "rc=%d" % rc)
        check("s4 incomplete.bin kept", f4 and f4.endswith(".incomplete.bin"))
        # 66666 received minus the 22 marker-lookback bytes held back at stall.
        check("s4 size 66644 (lookback discarded)",
              f4 and os.path.getsize(f4) == 66666 - 22,
              str(f4 and os.path.getsize(f4)))
        check("s4 sidecar stalled + discarded note",
              sc and sc["status"] == "stalled"
              and sc.get("stalled_tail_bytes_discarded") == 22,
              json.dumps(sc and {k: sc.get(k) for k in ("status", "stalled_tail_bytes_discarded")}))

        # --- 5. RNG90 trickle stream + duplicate check ---
        d = os.path.join(work, "s5")
        rc, out, err = run_script(fake, d, "rng90-raw", "2048")
        f5 = find(d, "rng90_raw_2KB_awake_")
        sc = sidecar(d, "rng90_raw_2KB_awake_")
        check("s5 rc==0", rc == 0, "rc=%d" % rc)
        check("s5 size+sha", f5 and os.path.getsize(f5) == 2048
              and sha256_file(f5) == fake.sent["rng90-raw 2048 awake"][1])
        check("s5 duplicate check clean",
              sc and sc["duplicate_block_bytes"] == 32
              and sc["duplicates"]["duplicates"] == 0,
              json.dumps(sc and sc.get("duplicates")))

        # --- 6. RNG90 device error (CRC) ---
        d = os.path.join(work, "s6")
        rc, out, err = run_script(fake, d, "rng90-raw", "4096")
        f6 = find(d, "rng90_raw_4KB_awake_")
        sc = sidecar(d, "rng90_raw_4KB_awake_")
        check("s6 rc==2", rc == 2, "rc=%d" % rc)
        check("s6 clean prefix 1024",
              f6 and f6.endswith(".incomplete.bin") and os.path.getsize(f6) == 1024
              and sha256_file(f6) == fake.sent["rng90-raw 4096 awake"][1],
              str(f6 and os.path.getsize(f6)))
        check("s6 sidecar -14 CRC",
              sc and sc["device_error"]["code"] == -14
              and sc["device_error"]["name"] == "XORBIT_ERR_RNG90_CRC")

        # --- 7. combined stream ---
        d = os.path.join(work, "s7")
        rc, out, err = run_script(fake, d, "combined", "2048")
        f7 = find(d, "combined_2KB_")
        sc = sidecar(d, "combined_2KB_")
        check("s7 rc==0 size+sha", rc == 0 and f7 and os.path.getsize(f7) == 2048
              and sha256_file(f7) == fake.sent["combined 2048"][1], "rc=%d" % rc)
        check("s7 sidecar complete", sc and sc["complete"] is True)

        # --- 8. selftest subcommand ---
        d = os.path.join(work, "s8")
        rc, out, err = run_script(fake, d, "selftest")
        st = next((os.path.join(d, n) for n in sorted(os.listdir(d))
                   if n.endswith("_selftest.txt")), None)
        check("s8 rc==0", rc == 0, "rc=%d" % rc)
        check("s8 report saved", st and b"RNG90 Probe : ABSENT" in open(st, "rb").read()
              and "SELFTEST: PASS" in err)

        # --- 9. tier 1 on a 2-board build (RNG90 auto-detected absent) ---
        d = os.path.join(work, "s9")
        rc, out, err = run_script(fake, d, "tier", "1", "--no-rng90")
        t1 = find(d, "trng_raw_1MB_")
        t2 = find(d, "trng_restart_1000x1000_")
        sc1 = sidecar(d, "trng_raw_1MB_")
        sc2 = sidecar(d, "trng_restart_1000x1000_")
        check("s9 rc==0", rc == 0, "rc=%d stderr tail=%s" % (rc, err[-400:]))
        check("s9 trng_raw_1MB", t1 and os.path.getsize(t1) == 1 << 20
              and sha256_file(t1) == fake.sent["trng-raw %d" % (1 << 20)][1])
        check("s9 trng_restart_1000x1000", t2 and os.path.getsize(t2) == 1000000
              and sha256_file(t2) == fake.sent["trng-restart 1000 1000"][1])
        check("s9 rng90-raw skipped",
              find(d, "rng90_raw_1MB") is None
              and "RNG90 absent" in err)
        check("s9 sidecars complete + burst dup check",
              sc1 and sc1["complete"] is True
              and sc2 and sc2["complete"] is True
              and sc2.get("duplicate_block_bytes") == 1000
              and sc2["duplicates"]["duplicates"] == 0)

        # --- 10. Excess trailing bytes (e.g. CR/LF expansion) fail loudly ---
        d = os.path.join(work, "s10_excess")
        rc, out, err = run_script(fake, d, "trng-raw", "44444")
        fx = find(d, "trng_raw_44444B_")
        sc = sidecar(d, "trng_raw_44444B_")
        check("s10_excess rc==2", rc == 2, "rc=%d" % rc)
        check("s10_excess capped + incomplete",
              fx and fx.endswith(".incomplete.bin") and os.path.getsize(fx) == 44444,
              str(fx and os.path.getsize(fx)))
        check("s10_excess sidecar protocol_error",
              sc and sc["status"] == "protocol_error"
              and sc.get("unexpected_trailing_bytes") == 50
              and "PICO_STDIO_ENABLE_CRLF_SUPPORT=0" in err,
              json.dumps(sc))

        fake.close()

        # --- 11. diag against a live fake bench (clean LF) ---
        fake2 = FakeBench()
        time.sleep(0.2)
        d = os.path.join(work, "s11_diag")
        rc, out, err = run_script(fake2, d, "diag", "--seconds", "1")
        check("s11 diag rc==0 on live CLI", rc == 0, "rc=%d err tail=%s" % (rc, err[-300:]))
        check("s11 diag reports ALIVE + selftest without CRLF warning",
              "bench CLI is ALIVE" in err and "RNG90 Probe : ABSENT" in err
              and "selftest completed" in err and "CR/LF" not in err)
        fake2.close()

        # --- 12. diag warns on CR/LF-translating firmware ---
        fake_crlf = FakeBench(crlf=True)
        time.sleep(0.2)
        d = os.path.join(work, "s12_crlf")
        rc, out, err = run_script(fake_crlf, d, "diag", "--seconds", "1")
        check("s12 diag warns on CR/LF banner",
              rc == 0 and "WARNING: device emitted CR/LF" in err,
              err[-300:])
        fake_crlf.close()

        # --- 13. diag against a dead, silent port ---
        dm, ds = pty.openpty()
        dead_port = os.ttyname(ds)
        d = os.path.join(work, "s13_silent")
        os.makedirs(d, exist_ok=True)
        p = subprocess.run([sys.executable, SCRIPT, "--port", dead_port,
                            "--out-dir", d, "diag", "--seconds", "1"],
                           capture_output=True, timeout=60)
        os.close(dm)
        os.close(ds)
        err = p.stderr.decode(errors="replace")
        check("s13 diag rc==1 on silent port", p.returncode == 1,
              "rc=%d err tail=%s" % (p.returncode, err[-300:]))
        check("s13 diag reports SILENT with guidance",
              "SILENT" in err and "picotool info" in err)

        # --- 14. diag against a loopback/echo port ---
        em, es = pty.openpty()
        echo_port = os.ttyname(es)

        def echo_loop():
            while not stop_echo[0]:
                r, _, _ = select.select([em], [], [], 0.2)
                if not r:
                    continue
                try:
                    data = os.read(em, 4096)
                except OSError:
                    break
                if not data:
                    continue
                view = memoryview(data)
                while view:
                    try:
                        n = os.write(em, view)
                    except BlockingIOError:
                        select.select([], [em], [], 5.0)
                        continue
                    view = view[n:]

        stop_echo = [False]
        th = threading.Thread(target=echo_loop, daemon=True)
        th.start()
        d = os.path.join(work, "s14_echo")
        os.makedirs(d, exist_ok=True)
        p = subprocess.run([sys.executable, SCRIPT, "--port", echo_port,
                            "--out-dir", d, "diag", "--seconds", "1"],
                           capture_output=True, timeout=60)
        stop_echo[0] = True
        th.join(timeout=5.0)
        os.close(em)
        os.close(es)
        err = p.stderr.decode(errors="replace")
        check("s14 diag rc==1 on echo port", p.returncode == 1,
              "rc=%d err tail=%s" % (p.returncode, err[-300:]))
        check("s14 diag names the ECHO condition",
              "ECHOING" in err and "picotool info" in err and "loopback" in err)

        # --- unit checks: USB-identity port selection ---
        spec = importlib.util.spec_from_file_location("capture_entropy", SCRIPT)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)

        check("u1 usb_ids_for_tty on pty is None",
              mod.usb_ids_for_tty(echo_port) is None)
        check("u2 describe_port on pty",
              "(no USB id)" in mod.describe_port(echo_port))

        orig_glob = mod.glob.glob
        orig_ids = mod.usb_ids_for_tty
        try:
            mod.usb_ids_for_tty = lambda path: None
            mod.glob.glob = (lambda pat: ["/dev/ttyACM0", "/dev/ttyACM1"]
                             if pat == "/dev/ttyACM*" else [])
            try:
                mod.resolve_port(None)
                check("u3 resolve_port multiple unknown -> raises", False,
                      "no exception raised")
            except mod.BenchError as e:
                check("u3 resolve_port multiple unknown -> raises listing",
                      "/dev/ttyACM0" in str(e) and "/dev/ttyACM1" in str(e)
                      and "no USB id" in str(e), str(e))

            mod.glob.glob = lambda pat: ["/dev/ttyACM7"] if pat == "/dev/ttyACM*" else []
            try:
                mod.resolve_port(None)
                check("u4 resolve_port single unknown (Linux) -> raises", False,
                      "no exception raised")
            except mod.BenchError as e:
                check("u4 resolve_port single unknown (Linux) -> raises with hints",
                      "brltty" in str(e) and "no USB id" in str(e), str(e))

            mod.CAN_READ_USB_IDS = False
            try:
                got = mod.resolve_port(None)
                check("u5 resolve_port single unknown (no-sysfs host) -> fallback",
                      got == "/dev/ttyACM7")
            except mod.BenchError as e:
                check("u5 resolve_port single unknown (no-sysfs host) -> fallback",
                      False, str(e))
            finally:
                mod.CAN_READ_USB_IDS = True
        finally:
            mod.glob.glob = orig_glob
            mod.usb_ids_for_tty = orig_ids
    finally:
        shutil.rmtree(work, ignore_errors=True)

    failed = [r for r in RESULTS if not r[1]]
    print("\n%d/%d checks passed" % (len(RESULTS) - len(failed), len(RESULTS)))
    if failed:
        print("FAILED:")
        for name, _, detail in failed:
            print("  - %s %s" % (name, detail))
        sys.exit(1)
    print("ALL TESTS PASSED")


if __name__ == "__main__":
    main()
