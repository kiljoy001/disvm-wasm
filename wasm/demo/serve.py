#!/usr/bin/env python3
"""Serve the wasm demo with the headers SharedArrayBuffer needs.

    python3 util/wasm/demo/serve.py [port]

/dom9p.js and /disvm.wasm are mapped to their real files so the demo
directory stays a plain static artifact.
"""
import http.server
import os
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
WASM = ROOT / "build/wasm-emu/disvm.wasm"
DOM9P = HERE.parent / "dom9p.js"


class Handler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *a, **kw):
        super().__init__(*a, directory=str(HERE), **kw)

    def translate_path(self, path):
        p = path.split("?", 1)[0].split("#", 1)[0]
        if p == "/disvm.wasm":
            return str(WASM)
        if p == "/dom9p.js":
            return str(DOM9P)
        return super().translate_path(path)

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, fmt, *args):
        if os.environ.get("QUIET"):
            return
        super().log_message(fmt, *args)


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8765
    if not WASM.exists():
        raise SystemExit(f"missing {WASM}; run util/wasm/build_wasm.py first")
    http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()


if __name__ == "__main__":
    main()
