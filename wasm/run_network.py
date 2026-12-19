#!/usr/bin/env python3
"""Integrated namespace/9P/network tests for the C DisVM host.

    python3 wasm/run_network.py

Two layers are exercised:

  * wasm/9p/test_p9.c: the 9P server codec/tag-mux/cross-connection event
    semantics, compiled natively with ASan+UBSan.
  * wasm/net/host.js + test_client.js: the net-profile wasm (DisVM + #D +
    9P export) behind the Node host, driven by a real 9P2000 TCP client
    (version/attach/walk/open/read/write, parked reads, screen bytes).
"""
from __future__ import annotations

import json
import os
import socket
import subprocess
import sys
import tempfile
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build/wasm-net"
WASM = OUT / "disvm.wasm"
P9_TEST = OUT / "test_p9"


def free_port() -> int:
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def run_p9_test() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    cflags = ["-O1", "-g", "-fsanitize=address,undefined",
              "-I", str(ROOT / "wasm/9p"),
              "-I", str(ROOT / "wasm/9p/libixp"),
              "-I", str(ROOT / "wasm/9p/compat")]
    sources = [
        ROOT / "wasm/9p/test_p9.c",
        ROOT / "wasm/9p/p9.c",
        ROOT / "wasm/9p/tree.c",
        ROOT / "wasm/9p/libixp/message.c",
        ROOT / "wasm/9p/libixp/convert.c",
    ]
    cc = os.environ.get("CC") or "gcc"
    r = subprocess.run([cc, *cflags, *map(str, sources), "-o", str(P9_TEST)],
                       cwd=ROOT, capture_output=True, text=True)
    if r.returncode != 0:
        print("FAIL p9 test build")
        print(r.stderr[:3000])
        return 1
    env = os.environ.copy()
    env.update({
        "ASAN_OPTIONS": "detect_leaks=0:abort_on_error=1",
        "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=1",
    })
    r = subprocess.run([str(P9_TEST)], cwd=ROOT, env=env,
                       capture_output=True, text=True, timeout=30)
    expected = [
        "pending A read: s2c=0",
        "A read: 1 type=117 tag=10 n=6",
        "B write: 1 type=119 tag=20 n=6",
        "reverse: ok",
        "queued read: 1 tag=11",
        "flush: 1 type=109 tag=31",
        "ok",
    ]
    if r.returncode != 0 or any(line not in r.stdout for line in expected):
        print("FAIL 9P server test")
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr[:3000])
        return 1
    print("PASS 9P server codec/tag-mux test")
    return 0


def wait_log(path: Path, marker: str, timeout: float = 15.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            if marker in path.read_text():
                return True
        except OSError:
            pass
        time.sleep(0.05)
    return False


def run_net_host() -> int:
    env = os.environ.copy()
    env["WASM_PROFILE"] = "net"
    env["WASM_OUT"] = str(OUT)
    r = subprocess.run([sys.executable, str(ROOT / "wasm/build_wasm.py")],
                       cwd=ROOT, env=env, capture_output=True, text=True)
    if r.returncode != 0:
        print("FAIL net profile build")
        sys.stdout.write(r.stdout)
        sys.stderr.write(r.stderr)
        return 1
    http_port = free_port()
    p9_port = free_port()
    while p9_port == http_port:
        p9_port = free_port()
    log = OUT / "net-host.log"
    log.parent.mkdir(parents=True, exist_ok=True)
    with log.open("w") as lf:
        host = subprocess.Popen(
            ["node", str(ROOT / "wasm/net/host.js")],
            cwd=ROOT, env={**env, "PORT": str(http_port),
                           "P9PORT": str(p9_port)},
            stdout=lf, stderr=subprocess.STDOUT)
        try:
            if not wait_log(log, "backplane: wasm ready"):
                print("FAIL net host did not become ready")
                try:
                    print(log.read_text()[-4000:])
                except OSError:
                    pass
                return 1
            # HTTP canvas endpoint/status is up alongside 9P.
            with urllib.request.urlopen(
                    f"http://127.0.0.1:{http_port}/status", timeout=5) as resp:
                status = json.loads(resp.read().decode())
            if not status.get("ready"):
                print(f"FAIL net host status: {status}")
                return 1
            r = subprocess.run(
                ["node", str(ROOT / "wasm/net/test_client.js"),
                 "127.0.0.1", str(p9_port)],
                cwd=ROOT, capture_output=True, text=True, timeout=20)
            expected = [
                "version: msize=8192 9P2000",
                "attach:  qid path=1n",
                'count:   "0"',
                'write:   6 bytes; reader got "click\\n"',
                'count:   "1"',
                'set:     "42"',
                "screen:  16 bytes, first pixel 246,244,239,255",
            ]
            if r.returncode != 0 or any(line not in r.stdout for line in expected):
                print("FAIL net 9P client integration")
                sys.stdout.write(r.stdout)
                sys.stderr.write(r.stderr[:2000])
                try:
                    print(log.read_text()[-4000:])
                except OSError:
                    pass
                return 1
            print("PASS net host 9P/canvas integration")
            return 0
        finally:
            if host.poll() is None:
                host.terminate()
                try:
                    host.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    host.kill()
                    host.wait()


def main() -> int:
    rc = run_p9_test()
    if rc:
        return rc
    return run_net_host()


if __name__ == "__main__":
    raise SystemExit(main())
