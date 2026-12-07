#!/usr/bin/env python3
"""Local dev server for the sanmaAI play UI.

Serves web/ with the Cross-Origin-Opener/Embedder headers that
SharedArrayBuffer requires (window.crossOriginIsolated).

  python3 serve.py [port]     # default 8321
Then open http://localhost:8321/ on this machine, or via the VM's
reachable address. Note: browsers only treat localhost (or HTTPS)
as a secure context, which SharedArrayBuffer also requires.
"""
import http.server
import os
import sys

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8321
ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "web")


class Handler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=ROOT, **kwargs)

    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        super().end_headers()

    def log_message(self, fmt, *args):
        pass


if __name__ == "__main__":
    with http.server.ThreadingHTTPServer(("0.0.0.0", PORT), Handler) as srv:
        print(f"serving {ROOT} on http://0.0.0.0:{PORT}/")
        srv.serve_forever()
