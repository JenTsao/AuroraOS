#!/usr/bin/env python3
"""driver_htl_runner.py — AuroraOS Driver Hardware Test Loop (HTL / HIL) Runner.

This script executes on-target driver tests under QEMU emulation. It validates:
  1. Driver boot sequence and hardware initialization.
  2. Character/Block device VFS node responsiveness (/dev/uart0, /proc/*).
  3. Real hardware watchdog (SP805 / SoftWdt) periodic petting and stability.
  4. Driver stress and concurrency integrity under simulated peripherals.
  5. Absence of guest hardware faults and invalid register accesses.
"""

import argparse
import re
import socket
import subprocess
import sys
import time


class SerialSession:
    """Lightweight, cross-platform serial socket session (replaces pexpect for portable HTL)."""

    def __init__(self, sock, logfile=None):
        self.sock = sock
        self.logfile = logfile
        self.buffer = ""
        self.match = None

    def send(self, data):
        if isinstance(data, str):
            data = data.encode("utf-8")
        self.sock.sendall(data)

    def expect(self, pattern, timeout=10):
        regex = re.compile(pattern)
        deadline = time.time() + timeout
        while time.time() < deadline:
            match = regex.search(self.buffer)
            if match:
                self.match = match
                self.buffer = self.buffer[match.end():]
                return
            remaining = max(0.05, deadline - time.time())
            self.sock.settimeout(min(remaining, 0.5))
            try:
                chunk = self.sock.recv(4096)
                if not chunk:
                    raise EOFError("Socket closed by remote")
                decoded = chunk.decode("utf-8", errors="replace")
                if self.logfile:
                    self.logfile.write(decoded)
                    self.logfile.flush()
                self.buffer += decoded
            except socket.timeout:
                continue
        raise TimeoutError(f"Pattern '{pattern}' not matched within {timeout}s. Trailing buffer: {repr(self.buffer[-200:])}")

    def close(self):
        try:
            self.sock.close()
        except Exception:
            pass


def build_qemu_cmd(args, port):
    cmd = [args.qemu, "-M", args.machine]
    if args.cpu:
        cmd += ["-cpu", args.cpu]
    if args.bios_none:
        cmd += ["-bios", "none"]
    cmd += [
        "-display", "none",
        "-monitor", "none",
        "-serial", f"tcp:127.0.0.1:{port},server",
        "-kernel", args.elf,
    ]
    if args.qemu_log:
        cmd += ["-d", "guest_errors", "-D", args.qemu_log]
    return cmd


def drain_prompt(child, timeout=5):
    """Wait for prompt and drain trailing output.

    A TimeoutError simply means there was no trailing prompt output to drain
    within `timeout` (normal when output already ended).  Fatal pipe/socket
    errors such as EOFError or OSError must NOT be swallowed silently: they
    propagate to the caller's iteration error handler and fail the run.
    """
    try:
        child.expect(r"aurora> ", timeout=timeout)
    except TimeoutError:
        pass


GUEST_ERROR_KEYWORDS = ("unhandled", "invalid")


def find_guest_error_lines(log_content):
    """Return non-empty log lines indicating QEMU guest_errors (pure function)."""
    return [
        line for line in log_content.splitlines()
        if line.strip() and any(k in line.lower() for k in GUEST_ERROR_KEYWORDS)
    ]


def evaluate_guest_errors(log_content, allow_guest_errors=False):
    """Return (ok: bool, detail: str) for QEMU guest_errors content (pure function)."""
    lines = find_guest_error_lines(log_content)
    if not lines:
        return True, "no guest_errors keywords found"
    detail = f"{len(lines)} guest error line(s) detected: " + " | ".join(lines[:5])
    if allow_guest_errors:
        return True, "allowed via --allow-guest-errors: " + detail
    return False, detail


def _self_test():
    """Offline self-tests (pure strings + stub objects, never launches QEMU)."""
    failures = 0
    total = 0

    def check(name, cond, detail=""):
        nonlocal failures, total
        total += 1
        if not cond:
            failures += 1
            print(f"FAIL [{name}] {detail}")

    ok, _ = evaluate_guest_errors("")
    check("empty guest log ok", ok)
    # Only flag lines carrying unhandled/invalid keywords ('guest_errors' alone is a benign header)
    ok_header, _ = evaluate_guest_errors("[INFO] guest_errors tracing enabled\n")
    check("benign log header ok", ok_header)
    ok_unhandled, _ = evaluate_guest_errors("Unhandled MMIO write to 0x40000000\n")
    check("unhandled line fails by default", not ok_unhandled)
    ok_invalid, detail = evaluate_guest_errors("Invalid read at addr 0x1234, size 4\n")
    check("invalid line fails by default", not ok_invalid and "Invalid read" in detail, detail)
    ok_allow, _ = evaluate_guest_errors("Invalid read at addr 0x1234\n", allow_guest_errors=True)
    check("--allow-guest-errors overrides failure", ok_allow)

    class _ChildOk:
        def expect(self, pattern, timeout=5):
            return None

    class _ChildTimeout:
        def expect(self, pattern, timeout=5):
            raise TimeoutError("no more output")

    class _ChildEOF:
        def expect(self, pattern, timeout=5):
            raise EOFError("remote closed socket")

    class _ChildReset:
        def expect(self, pattern, timeout=5):
            raise ConnectionResetError("connection reset")

    try:
        drain_prompt(_ChildOk(), timeout=0.01)
        drain_prompt(_ChildTimeout(), timeout=0.01)
        drained_ok = True
    except Exception:
        drained_ok = False
    check("drain_prompt handles normal and TimeoutError", drained_ok)

    for label, child in (("EOFError", _ChildEOF()), ("OSError", _ChildReset())):
        propagated = False
        try:
            drain_prompt(child, timeout=0.01)
        except (EOFError, OSError):
            propagated = True
        check(f"drain_prompt propagates {label}", propagated)

    if failures:
        print(f"self-test FAILED ({failures}/{total})")
        return 1
    print(f"self-test OK ({total} cases)")
    return 0


def run_driver_htl():
    ap = argparse.ArgumentParser(description="AuroraOS Driver HTL / HIL Test Runner")
    ap.add_argument("--qemu", default="qemu-system-arm", help="QEMU binary path")
    ap.add_argument("--machine", default="lm3s6965evb", help="QEMU target machine")
    ap.add_argument("--cpu", default="cortex-m3", help="Target CPU architecture")
    ap.add_argument("--bios-none", action="store_true", help="Pass -bios none")
    ap.add_argument("--elf", default="auroraOS.elf", help="Path to compiled firmware ELF")
    ap.add_argument("--port", type=int, default=1236, help="TCP port for QEMU serial socket")
    ap.add_argument("--qemu-log", default="qemu_driver_htl.log", help="Path for QEMU guest error log")
    ap.add_argument("--skip-selftest", action="store_true", help="Skip kernel selftest")
    ap.add_argument("--iterations", type=int, default=1, help="Number of test iterations")
    ap.add_argument("--allow-guest-errors", action="store_true",
                    help="Downgrade QEMU guest_errors (unhandled/invalid accesses) to warnings")
    ap.add_argument("--self-test", action="store_true",
                    help="Run offline self-tests (no QEMU boot) and exit")
    args = ap.parse_args()

    if args.self_test:
        sys.exit(_self_test())

    failures = []
    print(f"[Driver-HTL] Starting Driver Hardware Test Loop ({args.machine}, {args.iterations} iteration(s))...")

    for iteration in range(1, args.iterations + 1):
        if args.iterations > 1:
            print(f"\n[Driver-HTL] === Iteration {iteration}/{args.iterations} ===")

        cmd = build_qemu_cmd(args, args.port)
        print("[Driver-HTL] Launching QEMU:", " ".join(cmd))
        qemu = subprocess.Popen(cmd)

        sock = None
        for _ in range(60):
            try:
                sock = socket.create_connection(("127.0.0.1", args.port), timeout=1)
                break
            except OSError:
                time.sleep(0.1)

        if sock is None:
            print("[Driver-HTL] ERROR: Failed to connect to QEMU serial TCP socket.")
            if qemu.poll() is None:
                qemu.kill()
            sys.exit(1)

        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        child = SerialSession(sock, logfile=sys.stdout)

        try:
            # 1. Boot Verification (UART driver + early hardware setup)
            child.expect(r"aurora> ", timeout=15)
            print("\n[Driver-HTL] [PASS] Driver early boot & UART driver OK.")

            # 2. VFS / Device Subsystem verification
            child.send("help\r")
            child.expect(r"Show this message", timeout=10)
            drain_prompt(child)
            print("\n[Driver-HTL] [PASS] Shell command loop responsive.")

            # 3. ProcFS driver verification (/proc/taskinfo)
            child.send("ps\r")
            child.expect(r"TID", timeout=10)
            drain_prompt(child)
            print("\n[Driver-HTL] [PASS] ProcFS driver (/proc/taskinfo) operational.")

            # 4. Storage & Memory Allocation driver stress
            child.send("heap_stress 100\r")
            child.expect(r"Heap stress test finished", timeout=15)
            drain_prompt(child)
            print("\n[Driver-HTL] [PASS] Memory allocation driver stress test OK.")

            # 5. On-target Hardware self-test (Watchdog, traps, context switches)
            if not args.skip_selftest:
                child.send("selftest\r")
                child.expect(r"\[SELFTEST\] RESULT: (PASS|FAIL)", timeout=60)
                verdict = child.match.group(1)
                print(f"\n[Driver-HTL] On-target self-test verdict: {verdict}")
                if verdict != "PASS":
                    failures.append(f"selftest_iter_{iteration}")
                drain_prompt(child)

            # 6. Watchdog keep-alive check (ensure hardware watchdog does not trigger spurious resets)
            print("[Driver-HTL] Testing watchdog keep-alive over 3 seconds...")
            time.sleep(3)
            child.send("\r")
            child.expect(r"aurora> ", timeout=5)
            print("[Driver-HTL] [PASS] Watchdog periodic petting stable.")

        except (TimeoutError, EOFError, OSError) as e:
            print(f"\n[Driver-HTL] ERROR: Timeout/EOF/IO error in iteration {iteration}: {e}")
            failures.append(f"timeout_iter_{iteration}")
        finally:
            child.close()
            if qemu.poll() is None:
                qemu.terminate()
                try:
                    qemu.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    qemu.kill()

        # Inspect QEMU guest error log for unexpected hardware traps
        if args.qemu_log:
            try:
                with open(args.qemu_log, "r", encoding="utf-8", errors="replace") as f:
                    log_content = f.read()
            except FileNotFoundError:
                log_content = ""
            except OSError as exc:
                print(f"::error::[Driver-HTL] Cannot read QEMU guest log {args.qemu_log}: {exc}")
                failures.append(f"guest_log_read_error_iter_{iteration}")
                log_content = None

            if log_content is not None:
                ok, detail = evaluate_guest_errors(log_content, args.allow_guest_errors)
                if not ok:
                    print(f"\n::error::[Driver-HTL] Guest errors detected in {args.qemu_log}: {detail}")
                    print("\n".join(log_content.splitlines()[-20:]))
                    failures.append(f"guest_errors_iter_{iteration}")
                elif find_guest_error_lines(log_content):
                    print(f"\n[Driver-HTL] WARNING: {detail}")

        if failures:
            break

    print("\n" + "=" * 50)
    print(" DRIVER HTL / HIL TEST SUMMARY")
    print("=" * 50)
    if failures:
        print(f" RESULT: FAILED ({', '.join(failures)})")
        sys.exit(1)
    else:
        print(" RESULT: ALL DRIVER TESTS PASSED")
        sys.exit(0)


if __name__ == "__main__":
    run_driver_htl()
