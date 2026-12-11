#!/usr/bin/env python3
"""Serve the kernel/proc prototype with COOP/COEP for SharedArrayBuffer.

    python3 wasm/kernel/serve.py [port]
"""
import http.server
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


class Handler(http.server.SimpleHTTPRequestHandler):
	def __init__(self, *a, **kw):
		super().__init__(*a, directory=str(ROOT), **kw)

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
	port = int(sys.argv[1]) if len(sys.argv) > 1 else 8766
	http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()


if __name__ == "__main__":
	main()
