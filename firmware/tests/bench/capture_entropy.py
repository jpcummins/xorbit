#!/usr/bin/env python3
# Bench entropy capture for the xorbit-pi `pico-bench` firmware (RP2350 USB CDC)
# SPDX-License-Identifier: BSD-3-Clause
#
# Drives the unlocked bench firmware's USB CDC serial CLI
# (firmware/src/apps/main_bench.c) and captures its raw binary entropy streams
# (`trng-raw`, `trng-restart`, `rng90-raw`, `combined`) into files for offline
# statistical analysis with `ent`, NIST SP 800-90B, NIST SP 800-22, and
# PractRand, per firmware/PLAN.md section 5 ("Statistical & Hardware
# Validation Plan").
#
# Protocol properties this script relies on (see main_bench.c):
#   - Each capture command makes the device write exactly the requested number
#     of raw bytes to the CDC port with no framing, then return to the CLI.
#   - The CLI is fail-closed: any TRNG/RNG90 error mid-stream aborts the
#     stream and prints `ERR <command>: <code>` (an xorbit_err_t value) on the
#     same port. The script detects that marker, decodes the code, keeps the
#     partial capture as `<name>.incomplete.bin`, and exits non-zero.
#   - An unknown command prints a usage banner; the script uses that as a
#     handshake to prove it is talking to pico-bench before capturing, and to
#     resynchronize after an interrupted capture (the device keeps streaming
#     the interrupted request, and an aborted stream leaves stale bytes in the
#     device's stdout buffer that flush ahead of the next response).
#   - `tier N` runs the PLAN.md recommended capture set for that tier,
#     auto-detecting the optional RNG90 from the bench `selftest` report and
#     skipping 3-board-only streams on 2-board stacks.
#
# Host requirements: Linux or macOS (or WSL), Python 3.8+, stdlib only (raw
# termios + select(2); no pyserial). USB CDC ignores the baud rate; 115200 is
# configured for form only. Binary-safe raw mode is required because the
# captured streams are unframed entropy bytes, and the port's DTR line is
# asserted explicitly on open (pico-sdk only enables its CDC stdio once the
# host raises DTR, so without this the device never sees any command). The
# Pico's CDC port is auto-detected by USB vendor ID (Raspberry Pi 2e8a) via
# sysfs when available, so unrelated CDC devices (audio interfaces, modems)
# are skipped; pass --port to override.
#
# Exit status: 0 = all captures completed; 1 = port/handshake/argument error;
# 2 = capture failed (device ERR or stall); 3 = selftest reported FAIL;
# 130 = interrupted by Ctrl-C (partial capture kept).

import argparse
import fcntl
import glob
import hashlib
import json
import os
import re
import select
import struct
import sys
import time
from datetime import datetime, timezone

try:
    import termios
except ImportError:  # pragma: no cover - non-POSIX host without WSL
    sys.stderr.write("capture_entropy.py requires a POSIX host (Linux, macOS, or WSL)\n")
    sys.exit(1)

# ---------------------------------------------------------------------------
# Constants
# ---------------------------------------------------------------------------

MB = 1 << 20

# No-data stall windows before a capture is declared dead (device errors abort
# instantly with an ERR line; these only catch a wedged bus/USB link).
STALL_TRNG_S = 30.0   # TRNG streams flow at USB speed
STALL_RNG90_S = 60.0  # RNG90 awake: ~20 ms per 32-byte read; sleep: ~60 ms

ERR_PROBE_S = 1.5        # quiet window confirming an ERR marker is real
PROGRESS_INTERVAL_S = 2.0
HANDSHAKE_MAX_S = 300.0  # stale-stream drain can take minutes after a ^C

USAGE_MARKER = b"Commands:"  # pico-bench reply to any unknown command line
SELFTEST_DONE = b"=== SELFTEST DONE ==="
LOCKDOWN_DONE = b"=== STATUS DONE ==="
HANDSHAKE_TOKEN = b"capture-entropy-handshake"  # unknown to the CLI by design

# Fail-closed device error marker emitted by main_bench.c on stream abort.
ERR_TEXT_RE = re.compile(rb"ERR (?:trng-raw|trng-restart|rng90-raw|combined): (-?\d+)\r?\n")
# Bytes held back unwritten so a marker split across reads is never emitted
# into the capture file (max marker length minus one).
ERR_TEXT_HOLD = len(b"ERR trng-restart: -21\r\n") - 1

# xorbit_err_t (firmware/src/entropy/xorbit_entropy.h) for friendly reports.
ERR_NAMES = {
    0: "XORBIT_OK",
    -1: "XORBIT_ERR_INVALID_ARG",
    -2: "XORBIT_ERR_DICE_CHAR",
    -3: "XORBIT_ERR_DICE_TOO_FEW",
    -4: "XORBIT_ERR_SHA256_MISMATCH",
    -5: "XORBIT_ERR_TRNG_TIMEOUT",
    -6: "XORBIT_ERR_TRNG_VN",
    -7: "XORBIT_ERR_TRNG_CRNGT",
    -8: "XORBIT_ERR_TRNG_AUTOCORR",
    -9: "XORBIT_ERR_TRNG_FAULT",
    -10: "XORBIT_ERR_RNG90_NACK",
    -11: "XORBIT_ERR_RNG90_WAKE",
    -12: "XORBIT_ERR_RNG90_TIMEOUT",
    -13: "XORBIT_ERR_RNG90_LEN",
    -14: "XORBIT_ERR_RNG90_CRC",
    -15: "XORBIT_ERR_RNG90_SELFTEST",
    -16: "XORBIT_ERR_RNG90_HEALTH",
    -17: "XORBIT_ERR_RNG90_EXEC",
    -18: "XORBIT_ERR_CONSENT_REQUIRED",
    -19: "XORBIT_ERR_SOURCE_FAILED",
    -20: "XORBIT_ERR_CANCELLED",
    -21: "XORBIT_ERR_SHA256_TIMEOUT",
}

TIER_ANALYSIS = {
    1: "ent + NIST SP 800-90B (ea_non_iid / ea_iid); restart-independence on the "
       "trng-restart 1000x1000 capture; rng90 duplicate check (host-side, done)",
    2: "NIST SP 800-22 (100 x 1M-bit streams per file; canonical minimum 12.5 MB)",
    3: "PractRand: cat <capture> | RNG_test stdin -tlmax 64MB",
}


class BenchError(Exception):
    """Setup or protocol error (reported as exit status 1)."""


# ---------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------

def parse_size(text):
    """Byte count like '1048576', '1MB', '16m', '64MB' (powers of 1024)."""
    m = re.fullmatch(r"(\d+)\s*([kKmMgG]?)[bB]?", text.strip())
    if m is None:
        raise argparse.ArgumentTypeError(
            "bad size %r (examples: 1048576, 1MB, 16m)" % text)
    mult = {"": 1, "k": 1024, "m": MB, "g": 1024 ** 3}[m.group(2).lower()]
    n = int(m.group(1)) * mult
    if n <= 0 or n > 0xFFFFFFFF:
        raise argparse.ArgumentTypeError(
            "size %r out of range (device size_t is 32-bit)" % text)
    return n


def positive_int(text):
    n = int(text)
    if n <= 0 or n > 0xFFFFFFFF:
        raise argparse.ArgumentTypeError("expected an integer in 1..4294967295")
    return n


def size_label(n):
    if n % MB == 0:
        return "%dMB" % (n // MB)
    if n % 1024 == 0:
        return "%dKB" % (n // 1024)
    return "%dB" % n


def human_bytes(n):
    f = float(n)
    for unit in ("B", "KB", "MB", "GB"):
        if f < 1024.0 or unit == "GB":
            if unit == "B":
                return "%dB" % int(f)
            return "%.2f%s" % (f, unit)
        f /= 1024.0
    return "%.2fGB" % f  # unreachable


def fmt_eta(sec):
    if sec is None or sec < 0:
        return "--"
    sec = int(sec)
    if sec < 60:
        return "%ds" % sec
    if sec < 3600:
        return "%dm%02ds" % (sec // 60, sec % 60)
    return "%dh%02dm" % (sec // 3600, (sec % 3600) // 60)


def fmt_duration(sec):
    if sec < 60.0:
        return "%.1fs" % sec
    total = int(sec)
    m, s = divmod(total, 60)
    if m < 60:
        return "%dm%02ds" % (m, s)
    return "%dh%02dm" % (divmod(m, 60)[0], m % 60)


def hexdump(data, base=0):
    """16-bytes-per-line hex+ASCII dump for diagnostics."""
    lines = []
    for off in range(0, len(data), 16):
        chunk = data[off:off + 16]
        hexpart = " ".join("%02x" % b for b in chunk)
        asc = "".join(chr(b) if 32 <= b < 127 else "." for b in chunk)
        lines.append("%04x  %-47s  |%s|" % (base + off, hexpart, asc))
    return lines


# ---------------------------------------------------------------------------
# Raw serial I/O (USB CDC, binary-safe)
# ---------------------------------------------------------------------------

RASPBERRY_PI_VID = "2e8a"  # pico-sdk default USB vendor ID for Pico CDC

# sysfs USB identity is readable on Linux, so port selection can be strict
# there; other hosts (macOS has no sysfs) fall back to the single-CDC-port
# heuristic and let the CLI handshake verify.
CAN_READ_USB_IDS = sys.platform.startswith("linux")


def usb_ids_for_tty(dev_path):
    """Best-effort USB identity (vid, pid, manufacturer, product) for a tty
    via sysfs; None when the tty has no USB ancestry (ptys, plain UARTs) or
    sysfs is unavailable (non-Linux)."""
    sysfs = "/sys/class/tty/%s" % os.path.basename(dev_path.rstrip("/"))
    if not os.path.exists(sysfs):
        return None
    cur = os.path.realpath(sysfs)
    for _ in range(8):
        if os.path.isfile(os.path.join(cur, "idVendor")):
            def _read(name, default=""):
                try:
                    with open(os.path.join(cur, name)) as f:
                        return f.read().strip()
                except OSError:
                    return default
            return (_read("idVendor"), _read("idProduct"),
                    _read("manufacturer"), _read("product"))
        parent = os.path.dirname(cur)
        if parent == cur or parent == "/":
            break
        cur = parent
    return None


def describe_port(path):
    ids = usb_ids_for_tty(path)
    if ids is None:
        return "%s (no USB id)" % path
    vid, pid, manufacturer, product = ids
    name = " ".join(x for x in (manufacturer, product) if x)
    return "%s (%s [%s:%s])" % (path, name or "USB device", vid, pid)


def is_pico_port(path):
    ids = usb_ids_for_tty(path)
    return ids is not None and ids[0] == RASPBERRY_PI_VID


def resolve_port(explicit):
    if explicit:
        return explicit
    candidates = sorted(glob.glob("/dev/ttyACM*") + glob.glob("/dev/cu.usbmodem*"))
    if not candidates:
        raise BenchError(
            "no USB CDC serial port found (looked for /dev/ttyACM* and "
            "/dev/cu.usbmodem*). If the bench Pico is plugged in, it is not "
            "enumerating: the release firmware holds USB in hardware reset, "
            "so flash the bench image first "
            "(picotool load -x dist/xorbit_bench_lcd114.uf2 -- "
            "docs/PROVISIONING.md section 1.1).")
    picos = [c for c in candidates if is_pico_port(c)]
    if len(picos) == 1:
        return picos[0]
    if len(picos) > 1:
        raise BenchError("multiple Pico (VID 2e8a) ports found:\n  %s\n"
                         "pass --port PATH explicitly"
                         % "\n  ".join(describe_port(c) for c in picos))
    if len(candidates) == 1 and not CAN_READ_USB_IDS:
        return candidates[0]
    raise BenchError(
        "no Raspberry Pi Pico (USB VID 2e8a) among the CDC ports on this "
        "host:\n  %s\nIf the bench Pico is plugged in, a host daemon may be "
        "claiming its serial port (Ubuntu's brltty famously hijacks Pico "
        "boards; check `systemctl is-active brltty brltty-udev` and `dmesg | "
        "grep -iE 'cdc_acm|2e8a' | tail`). Otherwise the Pico is not "
        "enumerating: flash the bench image (docs/PROVISIONING.md section "
        "1.1) or pass --port PATH explicitly."
        % "\n  ".join(describe_port(c) for c in candidates))


def assert_dtr_rts(fd):
    """Assert DTR (and RTS) on the CDC control line.

    pico-sdk gates USB CDC stdio on the host raising DTR (TinyUSB's
    tud_cdc_connected): until then the device neither reads commands nor
    emits output. A normal blocking tty open usually raises DTR via the
    kernel, but an O_NONBLOCK open does not, so do it explicitly. Best
    effort: hosts without modem-control ioctls (e.g. ptys) skip this
    harmlessly.
    """
    dtr = getattr(termios, "TIOCM_DTR", 0x002)
    rts = getattr(termios, "TIOCM_RTS", 0x004)
    cur = 0
    try:
        cur = struct.unpack(
            "I", fcntl.ioctl(fd, termios.TIOCMGET, struct.pack("I", 0)))[0]
    except (OSError, AttributeError):
        pass
    try:
        fcntl.ioctl(fd, termios.TIOCMSET, struct.pack("I", cur | dtr | rts))
    except (OSError, AttributeError):
        pass


def open_serial(port):
    """Open the CDC tty in fully raw, binary-safe mode (8N1, no flow control,
    no CR/LF translation, no echo, no canonical processing)."""
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        iflag, oflag, cflag, lflag, _ispd, _ospd, cc = attrs
        # Input: keep every byte verbatim (IXON/IXOFF would eat 0x11/0x13 bytes
        # that occur naturally in entropy streams; ISTRIP/INLCR/ICRNL would
        # mangle 8-bit data).
        iflag &= ~(termios.IGNBRK | termios.BRKINT | termios.PARMRK
                   | termios.ISTRIP | termios.INLCR | termios.IGNCR
                   | termios.ICRNL | termios.IXON
                   | getattr(termios, "IXOFF", 0) | getattr(termios, "IXANY", 0))
        oflag &= ~termios.OPOST
        cflag &= ~(termios.CSIZE | termios.PARENB | getattr(termios, "CRTSCTS", 0))
        cflag |= termios.CS8 | termios.CREAD | termios.CLOCAL
        lflag &= ~(termios.ECHO | termios.ECHONL | termios.ICANON
                   | termios.ISIG | termios.IEXTEN)
        cc[termios.VMIN] = 0
        cc[termios.VTIME] = 0
        speed = getattr(termios, "B115200", termios.B9600)  # ignored by CDC
        termios.tcsetattr(fd, termios.TCSANOW,
                          [iflag, oflag, cflag, lflag, speed, speed, cc])
        # Drop any stale bytes from an earlier interrupted session so the
        # handshake below starts from a quiet line.
        termios.tcflush(fd, termios.TCIFLUSH)
        # Bring the device's CDC stdio up (see assert_dtr_rts), then give its
        # USB task a moment to observe the control line before talking.
        assert_dtr_rts(fd)
        time.sleep(0.2)
    except Exception:
        os.close(fd)
        raise
    return fd


def write_all(fd, data):
    view = memoryview(data)
    while view:
        try:
            n = os.write(fd, view)
        except BlockingIOError:
            select.select([], [fd], [], 1.0)
            continue
        except InterruptedError:
            continue
        view = view[n:]


def read_chunk(fd, nbytes=65536):
    while True:
        try:
            return os.read(fd, nbytes)
        except BlockingIOError:
            return b""
        except InterruptedError:
            continue


def drain_pending(fd, wait_s):
    """Read everything that arrives within wait_s; return the bytes."""
    out = bytearray()
    deadline = time.monotonic() + wait_s
    while True:
        rem = deadline - time.monotonic()
        if rem <= 0.0:
            return bytes(out)
        if not select.select([fd], [], [], rem)[0]:
            return bytes(out)
        data = read_chunk(fd)
        if data:
            out += data


# ---------------------------------------------------------------------------
# Bench CLI protocol
# ---------------------------------------------------------------------------

def handshake(fd, port):
    """Prove the port is a live pico-bench CLI and resynchronize with it.

    Sends an empty line (flushing any half-typed line left by a previous
    session), then a deliberately unknown command. The CLI answers with its
    usage banner; everything before it (residue of an aborted stream's stdout
    buffer, or the remainder of a capture interrupted by an earlier host
    process) is discarded until the banner's newline. After the banner the CLI
    is back at a fresh line and the stream is clean.
    """
    write_all(fd, b"\n")
    write_all(fd, HANDSHAKE_TOKEN + b"\n")
    buf = bytearray()
    t0 = time.monotonic()
    last_data = t0
    discarded = 0
    warned = False
    noted = False

    while True:
        now = time.monotonic()
        if now - t0 > HANDSHAKE_MAX_S:
            raise BenchError(
                "no pico-bench CLI banner on %s within %.0fs (wrong port, or the "
                "device is still streaming a capture interrupted by an earlier "
                "run -- power-cycle the bench board and rerun)"
                % (port, HANDSHAKE_MAX_S))
        if not noted and discarded > 0 and now - t0 > 15.0:
            noted = True
            sys.stderr.write(
                "note: %s received without a bench CLI banner after 15s; still "
                "waiting -- Ctrl-C and run `capture_entropy.py diag` to inspect "
                "the stream\n" % human_bytes(discarded))
        if now - last_data > 10.0:
            # Ten seconds of silence at any point means dead: a real bench
            # answers within milliseconds, and a legitimate stale-stream
            # drain keeps the data flowing (keeping last_data fresh).
            raise BenchError(
                "no response from %s within 10s. Checks: (1) is the bench image "
                "flashed? `picotool info` should report program "
                "'xorbit-pi-bench-lcd114'; (2) does a normal terminal work? "
                "Run `tio %s`, press Enter, and type `selftest` -- if that is "
                "also silent, this is not a capture script problem; (3) "
                "power-cycle the stack and rerun" % (port, port))
        if not warned and discarded > 1 * MB and now - t0 > 60.0:
            warned = True
            sys.stderr.write(
                "note: discarding leftovers of a capture interrupted by an "
                "earlier run (%s so far); power-cycle the bench board to abort "
                "the stale stream immediately\n" % human_bytes(discarded))

        if not select.select([fd], [], [], 2.0)[0]:
            continue
        data = read_chunk(fd)
        if not data:
            continue
        last_data = time.monotonic()
        buf += data
        discarded += len(data)
        i = bytes(buf).find(USAGE_MARKER)
        if i >= 0 and bytes(buf).find(b"\n", i) >= 0:
            # If the leading '\n' flushed a half-typed line from an earlier
            # session, the CLI may emit a second usage banner right behind the
            # first; drain it briefly so it never lands in the next capture.
            drain_pending(fd, 0.05)
            return
        # Keep only the tail so a marker split across reads is still found,
        # while bounding memory during a long stale-stream drain.
        if len(buf) > 65536:
            del buf[:len(buf) - 4096]


def read_text_until(fd, marker, timeout_s, max_collect=262144):
    """Collect CLI text output through the end of the line containing marker."""
    buf = bytearray()
    deadline = time.monotonic() + timeout_s
    while True:
        rem = deadline - time.monotonic()
        if rem <= 0.0:
            raise BenchError("timeout (%.0fs) waiting for %r in bench CLI output"
                             % (timeout_s, marker.decode("ascii", "replace")))
        if not select.select([fd], [], [], min(rem, 1.0))[0]:
            continue
        data = read_chunk(fd)
        if not data:
            continue
        buf += data
        i = bytes(buf).find(marker)
        if i >= 0:
            nl = bytes(buf).find(b"\n", i)
            if nl >= 0:
                return bytes(buf[:nl + 1])
        if len(buf) > max_collect:
            del buf[:len(buf) - 4096]


def run_selftest(fd):
    """Run `selftest` + `lockdown` (docs/PROVISIONING.md section 1.1) and
    return the combined CLI report text."""
    write_all(fd, b"selftest\n")
    text = read_text_until(fd, SELFTEST_DONE, 120.0)
    write_all(fd, b"lockdown\n")
    text += read_text_until(fd, LOCKDOWN_DONE, 120.0)
    return text


def parse_rng90_present(selftest_text):
    m = re.search(rb"RNG90 Probe\s*:\s*(PRESENT|ABSENT)", selftest_text)
    return None if m is None else m.group(1) == b"PRESENT"


# ---------------------------------------------------------------------------
# Binary stream capture
# ---------------------------------------------------------------------------

def last_err_match(window):
    last = None
    for m in ERR_TEXT_RE.finditer(window):
        last = m
    return last


def decode_err_line(match):
    code = int(match.group(1))
    return {
        "code": code,
        "name": ERR_NAMES.get(code, "XORBIT_ERR_UNKNOWN"),
        "line": match.group(0).decode("ascii", "replace").strip(),
    }


def capture_stream(fd, spec, out_path):
    """Send one capture command and stream exactly spec['expected'] raw bytes
    to out_path.

    The device writes exactly the requested byte count, or aborts with an
    `ERR <command>: <code>` text line. Unwritten bytes are held back by
    ERR_TEXT_HOLD so an ERR marker split across reads never lands in the
    capture file; a marker found flush at the end of the stream is probed for
    ERR_PROBE_S so random bytes that merely resemble the marker do not abort
    a healthy capture.
    """
    expected = spec["expected"]
    stall_s = spec["stall"]
    label = spec["file_base"]
    started = time.monotonic()
    started_utc = datetime.now(timezone.utc).isoformat(timespec="seconds")
    hasher = hashlib.sha256()
    written = 0        # bytes durably in the capture file
    held = b""         # newest received bytes held back for marker lookback
    status = None
    err_info = None
    tail_discarded = 0
    extra_bytes = 0
    progress_shown = False
    last_print = started

    write_all(fd, spec["command"].encode("ascii") + b"\n")

    with open(out_path, "wb") as f:
        def emit(chunk):
            nonlocal written
            if chunk:
                f.write(chunk)
                hasher.update(chunk)
                written += len(chunk)

        try:
            while status is None:
                if written + len(held) >= expected:
                    need = expected - written
                    emit(held[:need])
                    extra_bytes += len(held) - need
                    held = b""
                    trailing = drain_pending(fd, 0.15)
                    extra_bytes += len(trailing)
                    status = "protocol_error" if extra_bytes > 0 else "complete"
                    break

                if not select.select([fd], [], [], stall_s)[0]:
                    # No data for stall_s: the stream is dead or wedged. Give
                    # a pending ERR marker 2s to complete, then decide.
                    window = held + drain_pending(fd, 2.0)
                    m = last_err_match(window)
                    if m is not None and m.end() == len(window):
                        emit(window[:m.start()])
                        err_info = decode_err_line(m)
                        status = "device_error"
                    else:
                        # held bytes cannot be trusted (may be the start of a
                        # truncated error line); discard and report the stall.
                        tail_discarded = len(held)
                        status = "stalled"
                    held = b""
                    break

                data = read_chunk(fd)
                if not data:
                    continue

                window = held + data
                err = None
                while True:
                    m = last_err_match(window)
                    if m is not None and m.end() == len(window):
                        # Marker flush at stream end: real device errors stop
                        # the stream here; entropy bytes that coincidentally
                        # resemble the marker keep flowing.
                        more = drain_pending(fd, ERR_PROBE_S)
                        if not more:
                            err = m
                            break
                        window += more
                        continue
                    break
                if err is not None:
                    emit(window[:err.start()])
                    err_info = decode_err_line(err)
                    status = "device_error"
                    break

                if written + len(window) >= expected:
                    need = expected - written
                    emit(window[:need])
                    extra_bytes += len(window) - need
                    held = b""
                    trailing = drain_pending(fd, 0.15)
                    extra_bytes += len(trailing)
                    status = "protocol_error" if extra_bytes > 0 else "complete"
                    break

                if len(window) > ERR_TEXT_HOLD:
                    emit(window[:len(window) - ERR_TEXT_HOLD])
                    held = window[-ERR_TEXT_HOLD:]
                else:
                    held = window

                now = time.monotonic()
                if now - last_print >= PROGRESS_INTERVAL_S:
                    last_print = now
                    done = written + len(held)
                    elapsed = max(now - started, 1e-9)
                    rate = done / elapsed
                    eta = (expected - done) / rate if rate > 0 else None
                    sys.stderr.write(
                        "\r  %s: %s / %s (%.1f%%, %s/s, eta %s)   "
                        % (label, human_bytes(done), human_bytes(expected),
                           100.0 * done / expected, human_bytes(rate),
                           fmt_eta(eta)))
                    sys.stderr.flush()
                    progress_shown = True
        except KeyboardInterrupt:
            if status is None:
                # The stream was flowing cleanly; keep the held-back bytes.
                need = max(0, expected - written)
                emit(held[:need])
                status = "interrupted"
            held = b""

    if progress_shown:
        sys.stderr.write("\n")

    return {
        "status": status,
        "received_bytes": written,
        "duration_s": time.monotonic() - started,
        "sha256": hasher.hexdigest(),
        "device_error": err_info,
        "tail_discarded": tail_discarded,
        "extra_bytes": extra_bytes,
        "started_utc": started_utc,
    }


def scan_duplicate_blocks(path, block_bytes):
    """Host-side duplicate-read check (PLAN.md tier 1: rng90-raw duplicate
    check; also flags repeated bursts in trng-restart captures). A 64MB / 32
    byte capture holds ~2M block values in RAM; acceptable for a bench host."""
    seen = set()
    duplicates = 0
    first_offset = None
    offset = 0
    with open(path, "rb") as f:
        while True:
            block = f.read(block_bytes)
            if len(block) < block_bytes:
                break
            if block in seen:
                duplicates += 1
                if first_offset is None:
                    first_offset = offset
            else:
                seen.add(block)
            offset += block_bytes
    return duplicates, first_offset


# ---------------------------------------------------------------------------
# Capture orchestration
# ---------------------------------------------------------------------------

def spec(file_base, command, expected, stall, dup_block, needs_rng90=False):
    return {
        "file_base": file_base,
        "command": command,
        "expected": expected,
        "stall": stall,
        "dup_block": dup_block,
        "needs_rng90": needs_rng90,
    }


def tier_specs(tier):
    """Recommended capture tiers from firmware/PLAN.md section 5."""
    if tier == 1:
        return [
            spec("trng_raw_1MB", "trng-raw %d" % (1 * MB), 1 * MB,
                 STALL_TRNG_S, None),
            spec("trng_restart_1000x1000", "trng-restart 1000 1000", 1000 * 1000,
                 STALL_TRNG_S, 1000),
            spec("rng90_raw_1MB_awake", "rng90-raw %d awake" % (1 * MB), 1 * MB,
                 STALL_RNG90_S, 32, needs_rng90=True),
        ]
    if tier == 2:
        return [
            spec("trng_raw_16MB", "trng-raw %d" % (16 * MB), 16 * MB,
                 STALL_TRNG_S, None),
            spec("rng90_raw_16MB_awake", "rng90-raw %d awake" % (16 * MB),
                 16 * MB, STALL_RNG90_S, 32, needs_rng90=True),
            spec("combined_16MB", "combined %d" % (16 * MB), 16 * MB,
                 STALL_RNG90_S, None, needs_rng90=True),
        ]
    return [
        spec("trng_raw_64MB", "trng-raw %d" % (64 * MB), 64 * MB,
             STALL_TRNG_S, None),
        spec("rng90_raw_64MB_awake", "rng90-raw %d awake" % (64 * MB), 64 * MB,
             STALL_RNG90_S, 32, needs_rng90=True),
    ]


def spec_from_args(args):
    if args.command == "trng-raw":
        return spec("trng_raw_%s" % size_label(args.bytes),
                    "trng-raw %d" % args.bytes, args.bytes, STALL_TRNG_S, None)
    if args.command == "trng-restart":
        total = args.bursts * args.bytes
        if total > 0xFFFFFFFF:
            raise BenchError("trng-restart %dx%d = %d bytes exceeds the device's "
                             "32-bit size_t" % (args.bursts, args.bytes, total))
        return spec("trng_restart_%dx%d" % (args.bursts, args.bytes),
                    "trng-restart %d %d" % (args.bursts, args.bytes), total,
                    STALL_TRNG_S, args.bytes if args.bursts > 1 else None)
    if args.command == "rng90-raw":
        return spec("rng90_raw_%s_%s" % (size_label(args.bytes), args.mode),
                    "rng90-raw %d %s" % (args.bytes, args.mode), args.bytes,
                    STALL_RNG90_S, 32)
    # combined
    return spec("combined_%s" % size_label(args.bytes),
                "combined %d" % args.bytes, args.bytes, STALL_RNG90_S, None)


def write_sidecar(path, payload):
    with open(path, "w") as f:
        json.dump(payload, f, indent=2)
        f.write("\n")


def print_summary(spec, res, final_path, dup_info):
    if res["status"] == "complete":
        sys.stderr.write("PASS %s\n" % final_path)
        sys.stderr.write("     %s bytes in %s (avg %s/s), sha256 %s\n"
                         % (human_bytes(res["received_bytes"]),
                            fmt_duration(res["duration_s"]),
                            human_bytes(res["received_bytes"] / res["duration_s"]
                                        if res["duration_s"] > 0 else 0.0),
                            res["sha256"]))
        if dup_info is not None:
            blocks = res["received_bytes"] // dup_info["block_bytes"]
            if dup_info["duplicates"] == 0:
                sys.stderr.write("     duplicate %d-byte blocks: none "
                                 "(%d checked)\n"
                                 % (dup_info["block_bytes"], blocks))
            else:
                sys.stderr.write("WARNING duplicate %d-byte blocks: %d of %d "
                                 "(first at offset %s)\n"
                                 % (dup_info["block_bytes"],
                                    dup_info["duplicates"], blocks,
                                    str(dup_info["first_duplicate_offset"])))
        return
    if res["status"] == "device_error":
        de = res["device_error"]
        sys.stderr.write("FAIL %s: device error %s (%d) after %s bytes\n"
                         % (spec["command"], de["name"], de["code"],
                            human_bytes(res["received_bytes"])))
    elif res["status"] == "stalled":
        sys.stderr.write("FAIL %s: stalled (no data for %ss) after %s bytes\n"
                         % (spec["command"], spec["stall"],
                            human_bytes(res["received_bytes"])))
    elif res["status"] == "protocol_error":
        sys.stderr.write(
            "FAIL %s: device sent %d unexpected trailing byte(s) past %s "
            "(likely CR/LF translation in bench firmware -- rebuild with "
            "PICO_STDIO_ENABLE_CRLF_SUPPORT=0)\n"
            % (spec["command"], res["extra_bytes"],
               human_bytes(spec["expected"])))
    else:  # interrupted
        sys.stderr.write("INTERRUPTED %s after %s bytes\n"
                         % (spec["command"], human_bytes(res["received_bytes"])))
        sys.stderr.write("     the device may still be streaming; the next run "
                         "resyncs automatically (or power-cycle the bench "
                         "board to abort it now)\n")
    sys.stderr.write("     partial capture kept: %s\n" % final_path)


def run_one(fd, port, sp, out_dir, ts):
    """Capture one spec; write the .bin (or .incomplete.bin) plus a JSON
    sidecar; print a summary; return the capture result dict."""
    base = "%s_%s" % (sp["file_base"], ts)
    bin_path = os.path.join(out_dir, base + ".bin")
    sys.stderr.write("capturing: %s -> %s\n" % (sp["command"], bin_path))

    res = capture_stream(fd, sp, bin_path)

    final_path = bin_path
    if res["status"] != "complete" and os.path.exists(bin_path):
        final_path = os.path.join(out_dir, base + ".incomplete.bin")
        os.replace(bin_path, final_path)

    dup_info = None
    if res["status"] == "complete" and sp["dup_block"]:
        dups, first_off = scan_duplicate_blocks(final_path, sp["dup_block"])
        dup_info = {"block_bytes": sp["dup_block"], "duplicates": dups,
                    "first_duplicate_offset": first_off}

    sidecar = {
        "tool": "tests/bench/capture_entropy.py",
        "firmware_cli": "pico-bench",
        "command": sp["command"],
        "port": port,
        "session": ts,
        "started_utc": res["started_utc"],
        "duration_s": round(res["duration_s"], 3),
        "requested_bytes": sp["expected"],
        "received_bytes": res["received_bytes"],
        "complete": res["status"] == "complete",
        "status": res["status"],
        "sha256": res["sha256"],
        "avg_bytes_per_s": round(res["received_bytes"] / res["duration_s"], 1)
                           if res["duration_s"] > 0 else 0.0,
        "stall_timeout_s": sp["stall"],
        "file": os.path.basename(final_path),
    }
    if sp["dup_block"] is not None:
        sidecar["duplicate_block_bytes"] = sp["dup_block"]
    if dup_info is not None:
        sidecar["duplicates"] = dup_info
    if res["device_error"] is not None:
        sidecar["device_error"] = res["device_error"]
    if res["tail_discarded"]:
        sidecar["stalled_tail_bytes_discarded"] = res["tail_discarded"]
    if res["extra_bytes"]:
        sidecar["unexpected_trailing_bytes"] = res["extra_bytes"]
    if res["status"] == "interrupted":
        sidecar["interrupted"] = True
    write_sidecar(final_path + ".json", sidecar)

    print_summary(sp, res, final_path, dup_info)
    return res


# ---------------------------------------------------------------------------
# Subcommands
# ---------------------------------------------------------------------------

def cmd_diag(fd, port, args):
    """Interactive diagnostic for a dead handshake: probe the port and dump
    everything the device sends back, so the failure can be attributed to the
    device, the firmware, the port, or an interfering host daemon."""
    listen_s = max(1.0, min(float(args.seconds), 60.0))
    t0 = time.monotonic()
    dump_off = 0
    dumped = 0

    def report(msg):
        sys.stderr.write("[%6.2fs] %s\n" % (time.monotonic() - t0, msg))
        sys.stderr.flush()

    report("port %s opened: raw mode configured, DTR/RTS asserted" % port)
    try:
        bits = struct.unpack(
            "I", fcntl.ioctl(fd, termios.TIOCMGET, struct.pack("I", 0)))[0]
        report("control lines: DTR=%d RTS=%d (TIOCMGET readback)"
               % (1 if bits & getattr(termios, "TIOCM_DTR", 0x002) else 0,
                  1 if bits & getattr(termios, "TIOCM_RTS", 0x004) else 0))
    except (OSError, AttributeError):
        report("control lines: TIOCMGET not supported on this port")

    pending = drain_pending(fd, 0.5)
    if pending:
        report("WARNING %d bytes already queued before any command -- "
               "something is already streaming on this port" % len(pending))
        for line in hexdump(pending[:256])[:16]:
            sys.stderr.write("    %s\n" % line)
        sys.stderr.flush()
    else:
        report("input queue clean before probing")

    for token in (b"\n", HANDSHAKE_TOKEN + b"\n"):
        write_all(fd, token)
        report("sent: %r" % token)

    got_banner = False
    saw_crlf = False
    received = 0
    carry = b""
    sent_log = b"\n" + HANDSHAKE_TOKEN + b"\n"
    recv_prefix = bytearray()
    deadline = time.monotonic() + listen_s
    while True:
        rem = deadline - time.monotonic()
        if rem <= 0.0:
            break
        if not select.select([fd], [], [], min(rem, 0.5))[0]:
            continue
        data = read_chunk(fd)
        if not data:
            continue
        received += len(data)
        if len(recv_prefix) < len(sent_log):
            recv_prefix += data[:len(sent_log) - len(recv_prefix)]
        window = carry + data
        if USAGE_MARKER in window:
            got_banner = True
        if b"\r\n" in window:
            saw_crlf = True
        carry = window[-32:]
        if dumped < 4096:
            for line in hexdump(data, dump_off):
                sys.stderr.write("[%6.2fs] %s\n"
                                 % (time.monotonic() - t0, line))
            dumped += len(data)
        else:
            sys.stderr.write("[%6.2fs] ... +%d bytes (flood; not dumped)\n"
                             % (time.monotonic() - t0, len(data)))
        dump_off += len(data)
        sys.stderr.flush()

    if got_banner:
        report("VERDICT: bench CLI is ALIVE -- usage banner received")
        if saw_crlf:
            report(
                "WARNING: device emitted CR/LF (0x0d 0x0a) -- raw binary "
                "entropy streams will be corrupted! Rebuild bench firmware "
                "with PICO_STDIO_ENABLE_CRLF_SUPPORT=0 and reflash.")
    elif received and bytes(recv_prefix) == sent_log:
        report(
            "VERDICT: the port is ECHOING our own bytes back -- no firmware is "
            "answering. This is a loopback-style device or a Pico flashed with "
            "non-bench firmware. Identify the device: `udevadm info -q property "
            "-n %s | grep ID_USB`; unplug the xorbit stack and see whether this "
            "port disappears; hold BOOTSEL and run `picotool info` to check "
            "what is actually in the Pico's flash." % port)
    elif received:
        report("VERDICT: %d bytes received but NO bench CLI banner -- whatever "
               "is on this port is not a pico-bench CLI; dump above"
               % received)
    else:
        report(
            "VERDICT: device is SILENT on %s. Next checks: (1) `picotool info` "
            "in BOOTSEL mode should show program 'xorbit-pi-bench-lcd114'; "
            "(2) `tio %s`, press Enter, type `selftest`; (3) host daemons "
            "known to hijack Pico serial: `systemctl is-active brltty "
            "brltty-udev ModemManager`; (4) `dmesg | grep -iE 'cdc.acm|"
            "ttyACM' | tail -5`" % (port, port))

    if got_banner:
        write_all(fd, b"selftest\n")
        report("sent: selftest")
        tail = b""
        deadline = time.monotonic() + 15.0
        while True:
            rem = deadline - time.monotonic()
            if rem <= 0.0:
                break
            if not select.select([fd], [], [], min(rem, 0.5))[0]:
                continue
            data = read_chunk(fd)
            if not data:
                continue
            sys.stderr.write(data.decode("ascii", "replace"))
            sys.stderr.flush()
            tail = (tail + data)[-64:]
            if SELFTEST_DONE in tail:
                report("selftest completed")
                break

    return 0 if got_banner else 1


def cmd_selftest(fd, args, ts):
    text = run_selftest(fd)
    path = os.path.join(args.out_dir, "%s_selftest.txt" % ts)
    with open(path, "wb") as f:
        f.write(text)
    sys.stderr.write(text.decode("ascii", "replace"))
    sys.stderr.write("saved: %s\n" % path)
    if b"FAIL" in text:
        sys.stderr.write("SELFTEST: FAIL\n")
        return 3
    sys.stderr.write("SELFTEST: PASS\n")
    return 0


def cmd_single(fd, port, args, ts):
    sp = spec_from_args(args)
    if args.stall is not None:
        sp["stall"] = args.stall
    res = run_one(fd, port, sp, args.out_dir, ts)
    if res["status"] == "complete":
        return 0
    return 130 if res["status"] == "interrupted" else 2


def cmd_tier(fd, port, args, ts):
    specs = tier_specs(args.tier)
    if args.stall is not None:
        for s in specs:
            s["stall"] = args.stall

    sys.stderr.write("=== Tier %d captures (firmware/PLAN.md section 5) ===\n"
                     % args.tier)
    text = run_selftest(fd)
    st_path = os.path.join(args.out_dir, "%s_selftest.txt" % ts)
    with open(st_path, "wb") as f:
        f.write(text)
    sys.stderr.write(text.decode("ascii", "replace"))
    sys.stderr.write("selftest report saved: %s\n" % st_path)

    if b"FAIL" in text:
        sys.stderr.write("FAIL: bench selftest reported FAIL; aborting tier "
                         "captures\n")
        return 3

    present = parse_rng90_present(text)
    if present is None:
        sys.stderr.write("warning: RNG90 probe line not found in selftest "
                         "output; attempting 3-board captures anyway\n")
    elif not present:
        sys.stderr.write("RNG90 absent (2-board build): skipping rng90-raw/"
                         "combined captures\n")

    for s in specs:
        if s["needs_rng90"] and not args.no_rng90 and present is False:
            continue
        if s["needs_rng90"] and args.no_rng90:
            sys.stderr.write("skipping %s (--no-rng90)\n" % s["command"])
            continue
        res = run_one(fd, port, s, args.out_dir, ts)
        if res["status"] != "complete":
            sys.stderr.write("FAIL: stopping remaining tier captures "
                             "(fail-closed)\n")
            return 130 if res["status"] == "interrupted" else 2

    sys.stderr.write("tier %d complete. Suggested analysis: %s\n"
                     % (args.tier, TIER_ANALYSIS[args.tier]))
    return 0


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

EXAMPLES = """\
examples:
  capture_entropy.py diag                            # port not responding? start here
  capture_entropy.py selftest
  capture_entropy.py trng-raw 1MB
  capture_entropy.py trng-restart 1000 1000      # 1MB for the SP 800-90B restart test
  capture_entropy.py rng90-raw 1MB                # awake mode (3-board stacks only)
  capture_entropy.py rng90-raw 1MB --mode sleep
  capture_entropy.py combined 16MB                # 3-board stacks only
  capture_entropy.py tier 1                       # PLAN.md tier 1 (~15 min)
  capture_entropy.py tier 3 --no-rng90            # overnight TRNG burn-in
  capture_entropy.py --port /dev/ttyACM0 trng-raw 64MB

capture tiers (firmware/PLAN.md section 5):
  1   1MB trng-raw + 1MB trng-restart (+ 1MB rng90-raw)   -> ent + NIST SP 800-90B
  2   16MB of each stream (+ combined)                    -> NIST SP 800-22
  3   64MB trng-raw (+ 64MB rng90-raw)                    -> PractRand

rng90-raw and combined fail immediately on 2-board stacks (the bench CLI is
fail-closed); use "tier N --no-rng90" or the trng commands there.

global options (--port, --out-dir, --stall) must precede the subcommand.
"""


def build_argparser():
    p = argparse.ArgumentParser(
        prog="capture_entropy.py",
        description="Capture raw entropy streams from the xorbit-pi pico-bench "
                    "firmware over USB CDC for statistical analysis "
                    "(ent, NIST SP 800-90B / 800-22, PractRand).",
        epilog=EXAMPLES,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", metavar="PATH",
                   help="USB CDC serial port (default: auto-detect the Pico "
                        "by USB vendor ID 2e8a, skipping unrelated CDC "
                        "devices; falls back to the only CDC port)")
    p.add_argument("--out-dir", default="captures", metavar="DIR",
                   help="directory for capture files (default: ./captures)")
    p.add_argument("--stall", type=float, metavar="SEC",
                   help="abort a capture when no bytes arrive for SEC seconds "
                        "(default: %.0fs for TRNG streams, %.0fs for "
                        "rng90-raw/combined)"
                        % (STALL_TRNG_S, STALL_RNG90_S))
    sub = p.add_subparsers(dest="command", required=True)

    q = sub.add_parser("diag",
                       help="diagnostic: probe the port and dump exactly what "
                            "the bench CLI sends back (for troubleshooting a "
                            "dead connection)")
    q.add_argument("--seconds", type=float, default=8.0, metavar="SEC",
                   help="seconds to listen after sending the probe "
                        "(default: 8)")
    sub.add_parser("selftest",
                   help="run bench selftest + lockdown and save the report")

    q = sub.add_parser("trng-raw",
                       help="capture raw unhashed RP2350 TRNG bytes (EHR data)")
    q.add_argument("bytes", type=parse_size, metavar="BYTES",
                   help="total bytes to stream, e.g. 1048576, 1MB, 64MB")

    q = sub.add_parser("trng-restart",
                       help="capture bursts separated by TRNG resets "
                            "(NIST SP 800-90B restart-independence test)")
    q.add_argument("bursts", type=positive_int, metavar="N",
                   help="number of bursts (e.g. 1000)")
    q.add_argument("bytes", type=parse_size, metavar="BYTES",
                   help="bytes per burst (e.g. 1000)")

    q = sub.add_parser("rng90-raw",
                       help="capture raw 32-byte RNG90 Random outputs "
                            "(3-board stacks only)")
    q.add_argument("bytes", type=parse_size, metavar="BYTES")
    q.add_argument("--mode", choices=("awake", "sleep"), default="awake",
                   help="RNG90 keep-awake mode (default: awake; sleep "
                        "exercises the wake path on every read)")

    q = sub.add_parser("combined",
                       help="capture 32-byte SHA-256(TRNG) XOR RNG90 outputs "
                            "(3-board stacks only)")
    q.add_argument("bytes", type=parse_size, metavar="BYTES")

    q = sub.add_parser("tier",
                       help="run a PLAN.md section 5 recommended capture tier")
    q.add_argument("tier", type=int, choices=(1, 2, 3),
                   help="1: ent + SP 800-90B (~15 min); 2: SP 800-22 (~3 h); "
                        "3: PractRand burn-in (overnight)")
    q.add_argument("--no-rng90", action="store_true",
                   help="skip rng90-raw/combined captures (2-board stacks)")
    return p


def main():
    args = build_argparser().parse_args()
    if args.stall is not None and args.stall <= 0:
        sys.stderr.write("FAIL: --stall must be positive\n")
        return 1

    ts = time.strftime("%Y%m%d_%H%M%S")
    try:
        os.makedirs(args.out_dir, exist_ok=True)
    except OSError as e:
        sys.stderr.write("FAIL: cannot create %s: %s\n" % (args.out_dir, e))
        return 1

    try:
        port = resolve_port(args.port)
    except BenchError as e:
        sys.stderr.write("FAIL: %s\n" % e)
        return 1
    sys.stderr.write("port: %s\n" % describe_port(port))

    try:
        fd = open_serial(port)
    except OSError as e:
        sys.stderr.write("FAIL: cannot open %s: %s\n" % (port, e))
        return 1

    try:
        if args.command == "diag":
            return cmd_diag(fd, port, args)
        try:
            handshake(fd, port)
        except KeyboardInterrupt:
            sys.stderr.write(
                "\ninterrupted during handshake\n"
                "run `capture_entropy.py diag` to see exactly what the port is "
                "sending, and check `tio %s` + `picotool info` as in "
                "docs/PROVISIONING.md section 1.1\n" % port)
            return 130
        if args.command == "selftest":
            return cmd_selftest(fd, args, ts)
        if args.command == "tier":
            return cmd_tier(fd, port, args, ts)
        return cmd_single(fd, port, args, ts)
    finally:
        try:
            os.close(fd)
        except OSError:
            pass


if __name__ == "__main__":
    try:
        sys.exit(main())
    except BenchError as e:
        sys.stderr.write("FAIL: %s\n" % e)
        sys.exit(1)
    except KeyboardInterrupt:
        sys.stderr.write("\ninterrupted\n")
        sys.exit(130)
