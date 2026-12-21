#!/usr/bin/env python3
"""Serves a web build on this machine, cross-origin isolated.

    python3 tools/web_serve.py [DIR] [--port PORT] [--bind ADDRESS]

DIR is the folder a web build left (build/web by default); open
http://localhost:PORT/<name>.html. A game that starts threads ([web] threads =
true) gets a SharedArrayBuffer only from a server that says
Cross-Origin-Opener-Policy: same-origin and Cross-Origin-Embedder-Policy:
require-corp, and `python3 -m http.server` says neither: the game does not
start. This one says both, for every build -- a page with one thread and
nothing from another origin does not mind them -- and serves .wasm as
application/wasm, which the browser's streaming compile asks for.

On 127.0.0.1 unless --bind says otherwise: it is for trying a build here, not
for hosting one. Standard library only.
"""

from __future__ import annotations

import argparse
import functools
import http.server
import sys
from pathlib import Path

# What makes a page cross-origin isolated (`self.crossOriginIsolated`), the
# condition for SharedArrayBuffer and so for Emscripten's threads.
ISOLATION = {"Cross-Origin-Opener-Policy": "same-origin",
             "Cross-Origin-Embedder-Policy": "require-corp",
             "Cross-Origin-Resource-Policy": "same-origin"}


class Handler(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map,
                      ".wasm": "application/wasm", ".js": "text/javascript",
                      ".data": "application/octet-stream"}

    def end_headers(self):
        for name, value in ISOLATION.items():
            self.send_header(name, value)
        # A build is rebuilt and reloaded: never the copy from before.
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


def server(folder: Path, port: int, bind: str = "127.0.0.1") -> http.server.ThreadingHTTPServer:
    """The server, bound and not yet serving (port 0 picks a free one)."""
    return http.server.ThreadingHTTPServer(
        (bind, port), functools.partial(Handler, directory=str(folder)))


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("folder", nargs="?", default="build/web")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--bind", default="127.0.0.1")
    args = parser.parse_args(argv)
    folder = Path(args.folder)
    if not folder.is_dir():
        print(f"web_serve: no folder {folder}: build the web first (rmp web)", file=sys.stderr)
        return 1
    with server(folder, args.port, args.bind) as httpd:
        host, port = httpd.server_address[:2]
        pages = sorted(p.name for p in folder.glob("*.html"))
        print(f"web_serve: {folder} on http://{'localhost' if host == '127.0.0.1' else host}:"
              f"{port}/{pages[0] if pages else ''} -- cross-origin isolated; Ctrl+C stops it",
              flush=True)
        try:
            httpd.serve_forever()
        except KeyboardInterrupt:
            pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
