#!/usr/bin/env python3
"""
Local HTTP App Store Server for T5-E1 WAMR Simulator.
Auto-generates /index.json from all .tapp packages in ./build (or --dir)
and serves them over HTTP on port 9000.
"""

import argparse
import http.server
import json
import socketserver
import struct
from pathlib import Path

TAPP_MAGIC = b"TAPP"
TAPP_VERSION = 2
ENTRY_FMT = "<64sII"
ENTRY_SIZE = 72


def peek_tapp(path: Path):
    raw = path.read_bytes()
    if len(raw) < 16:
        return None
    magic, version, flags, file_count, _, _ = struct.unpack("<4sHHHHI", raw[:16])
    if magic != TAPP_MAGIC or version != TAPP_VERSION:
        return None
    pos = 16
    for _ in range(file_count):
        name_b, offset, size = struct.unpack(ENTRY_FMT, raw[pos : pos + ENTRY_SIZE])
        pos += ENTRY_SIZE
        name = name_b.split(b"\x00", 1)[0].decode("utf-8", errors="ignore")
        if name == "manifest.json":
            mf = json.loads(raw[offset : offset + size].decode("utf-8"))
            return {
                "id": mf["id"],
                "name": mf.get("name", mf["id"]),
                "version": mf.get("version", "1.0.0"),
                "file": path.name,
                "size": len(raw),
            }
    return None


def make_handler(repo_dir: Path, port: int):
    class StoreHandler(http.server.SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=str(repo_dir), **kwargs)

        def do_GET(self):
            if self.path == "/index.json":
                host = self.headers.get("Host") or f"127.0.0.1:{port}"
                if ":" not in host:
                    host = f"{host}:{port}"
                apps = []
                for p in sorted(repo_dir.glob("*.tapp")):
                    info = peek_tapp(p)
                    if info:
                        info["url"] = f"http://{host}/{p.name}"
                        apps.append(info)
                body = json.dumps({"apps": apps}, indent=2, ensure_ascii=False).encode("utf-8")
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            super().do_GET()

    return StoreHandler


def main():
    parser = argparse.ArgumentParser(description="TAPP HTTP App Store Server")
    parser.add_argument("--dir", default="store", help="Directory containing .tapp packages")
    parser.add_argument("--host", default="0.0.0.0", help="Bind host (default: 0.0.0.0)")
    parser.add_argument("--port", type=int, default=9000, help="HTTP port (default: 9000)")
    args = parser.parse_args()

    repo = Path(args.dir).resolve()
    repo.mkdir(parents=True, exist_ok=True)
    socketserver.TCPServer.allow_reuse_address = True
    with socketserver.TCPServer((args.host, args.port), make_handler(repo, args.port)) as httpd:
        print(f"[STORE] Serving {repo} at http://{args.host}:{args.port}/index.json", flush=True)
        httpd.serve_forever()


if __name__ == "__main__":
    main()
