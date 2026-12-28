#!/usr/bin/env python3
"""
TAPP Mini-Program CLI Toolchain (Build / Pack / Install / New)
Matches Tuya T5-E1 WAMR .tapp binary format (16B Header + Index Table + Payload + CRC32).
"""

import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

TAPP_MAGIC = b"TAPP"
TAPP_VERSION = 2
TAPP_FLAG_WASM = 0x0001
ENTRY_NAME_MAX = 64
ENTRY_STRUCT_FMT = "<64sII"
ENTRY_STRUCT_SIZE = 72

ROOT_DIR = Path(__file__).resolve().parent.parent
SDK_INCLUDE_DIR = ROOT_DIR / "sdk" / "c"


def find_wasm_clang() -> str:
    candidates = [
        os.environ.get("WASM_CLANG"),
        "/opt/homebrew/opt/llvm/bin/clang",
        "/usr/local/opt/llvm/bin/clang",
        "/opt/wasi-sdk/bin/clang",
        str(Path.home() / "wasi-sdk/bin/clang"),
    ]
    for c in candidates:
        if c and Path(c).is_file():
            return c
    raise RuntimeError(
        "Could not find a wasm32-capable clang (e.g. /opt/homebrew/opt/llvm/bin/clang).\n"
        "Install with: brew install llvm  (or set WASM_CLANG=/path/to/clang)"
    )


def find_wasm_opt():
    for c in [shutil.which("wasm-opt"), "/opt/homebrew/bin/wasm-opt", "/usr/local/bin/wasm-opt"]:
        if c and Path(c).is_file():
            return c
    return None


def validate_manifest(app_dir: Path) -> dict:
    manifest_path = app_dir / "manifest.json"
    if not manifest_path.is_file():
        raise RuntimeError(f"Missing manifest.json in {app_dir}")
    data = json.loads(manifest_path.read_text(encoding="utf-8"))
    for req in ("id", "name", "version", "entry", "runtime"):
        if req not in data or not data[req]:
            raise RuntimeError(f"manifest.json missing required field '{req}'")
    if data["runtime"] != "wasm":
        raise RuntimeError(f"Unsupported runtime '{data['runtime']}' (expected 'wasm')")
    return data


def cmd_build(args):
    app_dir = Path(args.app_dir).resolve()
    manifest = validate_manifest(app_dir)
    entry = manifest["entry"]
    out_wasm = app_dir / entry

    c_files = sorted(str(p) for p in app_dir.glob("*.c"))
    if not c_files:
        raise RuntimeError(f"No .c source files found in {app_dir}")

    clang = find_wasm_clang()
    llvm_bin = str(Path(clang).parent)
    env = os.environ.copy()
    env["PATH"] = llvm_bin + os.pathsep + env.get("PATH", "")

    mem_pages = int(manifest.get("memoryPages", 2))
    max_mem_bytes = max(1, mem_pages) * 65536

    cmd = [
        clang,
        "--target=wasm32",
        "-O3",
        "-nostdlib",
        f"-I{SDK_INCLUDE_DIR}",
        "-Wl,--no-entry",
        "-Wl,--export-dynamic",
        "-Wl,--allow-undefined",
        f"-Wl,--max-memory={max_mem_bytes}",
        "-o",
        str(out_wasm),
        *c_files,
    ]
    print(f"[BUILD] {' '.join(cmd)}")
    subprocess.run(cmd, check=True, env=env)

    wasm_opt = find_wasm_opt()
    if wasm_opt and not args.no_opt:
        opt_cmd = [wasm_opt, "-Oz", str(out_wasm), "-o", str(out_wasm)]
        print(f"[OPT]   {' '.join(opt_cmd)}")
        subprocess.run(opt_cmd, check=True)

    print(f"[BUILD] Built {out_wasm} ({out_wasm.stat().st_size} bytes)")


def cmd_pack(args):
    app_dir = Path(args.app_dir).resolve()
    manifest = validate_manifest(app_dir)
    entry = manifest["entry"]

    files_to_pack = ["manifest.json", entry]
    icon = manifest.get("icon")
    if icon and (app_dir / icon).is_file():
        files_to_pack.append(icon)

    # Recursively include all files under assets/
    assets_dir = app_dir / "assets"
    if assets_dir.is_dir():
        for p in sorted(assets_dir.rglob("*")):
            if p.is_file() and not p.name.startswith("."):
                rel = p.relative_to(app_dir).as_posix()
                files_to_pack.append(rel)

    payloads = []
    for fname in files_to_pack:
        fpath = app_dir / fname
        if not fpath.is_file():
            raise RuntimeError(f"Required file missing: {fpath} (run 'build' first?)")
        if len(fname.encode("utf-8")) >= ENTRY_NAME_MAX:
            raise RuntimeError(f"Path too long (max {ENTRY_NAME_MAX - 1} bytes): {fname}")
        payloads.append((fname, fpath.read_bytes()))

    file_count = len(payloads)
    header_size = 16
    index_size = file_count * ENTRY_STRUCT_SIZE
    cur_offset = header_size + index_size

    index_bytes = bytearray()
    data_bytes = bytearray()
    for fname, raw in payloads:
        name_field = fname.encode("utf-8").ljust(ENTRY_NAME_MAX, b"\x00")
        index_bytes += struct.pack(ENTRY_STRUCT_FMT, name_field, cur_offset, len(raw))
        data_bytes += raw
        cur_offset += len(raw)

    body = bytes(index_bytes) + bytes(data_bytes)
    crc = zlib.crc32(body) & 0xFFFFFFFF
    header = struct.pack(
        "<4sHHHHI",
        TAPP_MAGIC,
        TAPP_VERSION,
        TAPP_FLAG_WASM,
        file_count,
        0,
        crc,
    )

    out_path = Path(args.output).resolve()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(header + body)
    print(f"[PACK]  Created {out_path} ({len(header) + len(body)} bytes, CRC32=0x{crc:08X})")


def cmd_install(args):
    tapp_path = Path(args.tapp_file).resolve()
    apps_dir = Path(args.apps_dir).resolve()

    raw = tapp_path.read_bytes()
    if len(raw) < 16:
        raise RuntimeError("Invalid .tapp file (too small)")

    magic, version, flags, file_count, _, expected_crc = struct.unpack("<4sHHHHI", raw[:16])
    if magic != TAPP_MAGIC or version != TAPP_VERSION or (flags & TAPP_FLAG_WASM) == 0:
        raise RuntimeError("Invalid .tapp header")

    calc_crc = zlib.crc32(raw[16:]) & 0xFFFFFFFF
    if calc_crc != expected_crc:
        raise RuntimeError(f"CRC32 mismatch: got 0x{calc_crc:08X}, expected 0x{expected_crc:08X}")

    entries = []
    pos = 16
    manifest_raw = None
    for _ in range(file_count):
        name_b, offset, size = struct.unpack(ENTRY_STRUCT_FMT, raw[pos : pos + ENTRY_STRUCT_SIZE])
        pos += ENTRY_STRUCT_SIZE
        name = name_b.split(b"\x00", 1)[0].decode("utf-8")
        content = raw[offset : offset + size]
        entries.append((name, content))
        if name == "manifest.json":
            manifest_raw = content

    if manifest_raw is None:
        raise RuntimeError("Package missing manifest.json")
    manifest = json.loads(manifest_raw.decode("utf-8"))
    app_id = manifest["id"]

    dest = apps_dir / app_id
    dest.mkdir(parents=True, exist_ok=True)
    for name, content in entries:
        out_f = dest / name
        out_f.parent.mkdir(parents=True, exist_ok=True)
        out_f.write_bytes(content)

    print(f"[INST]  Installed {app_id} -> {dest}")


def cmd_new(args):
    app_dir = Path(args.app_dir).resolve()
    app_dir.mkdir(parents=True, exist_ok=True)

    manifest = {
        "id": args.id,
        "name": args.name,
        "version": "1.0.0",
        "icon": "icon.png",
        "entry": "app.wasm",
        "runtime": "wasm",
        "memoryPages": 2,
        "stackSizeKB": 16,
        "tickMs": 0,
        "minApiVersion": 1,
    }
    (app_dir / "manifest.json").write_text(
        json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8"
    )

    template_c = f'''#include "tapp_sdk.h"

static int32_t g_lbl = -1;
static int32_t g_clicks = 0;

static void int_to_str(int32_t v, char *buf) {{
    char tmp[16];
    int n = 0;
    if (v == 0) {{ buf[0] = '0'; buf[1] = '\\0'; return; }}
    if (v < 0) {{ *buf++ = '-'; v = -v; }}
    while (v > 0) {{ tmp[n++] = (char)('0' + (v % 10)); v /= 10; }}
    for (int i = n - 1; i >= 0; i--) *buf++ = tmp[i];
    *buf = '\\0';
}}

TAPP_EXPORT void app_on_launch(void) {{}}
TAPP_EXPORT void app_on_destroy(void) {{}}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {{
    (void)page_id;
    (void)param;
    g_lbl = sys_ui_create_label(145, 160, "Hello {args.name}!");
    int32_t btn = sys_ui_create_button(143, 220, 180, 50, "Tap Me");
    sys_ui_on_click(btn, 1);
    int32_t exit_btn = sys_ui_create_button(163, 295, 140, 42, "Exit");
    sys_ui_set_color(exit_btn, 0x475569);
    sys_ui_on_click(exit_btn, 2);
}}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {{
    (void)event_type;
    if (cb_id == 1) {{
        g_clicks++;
        char msg[32] = "Clicks: ";
        int_to_str(g_clicks, msg + 8);
        sys_ui_set_text(g_lbl, msg);
    }} else if (cb_id == 2) {{
        sys_sys_exit();
    }}
}}
'''
    (app_dir / "main.c").write_text(template_c, encoding="utf-8")
    print(f"[NEW]   Created mini-program template at {app_dir}")


def main():
    parser = argparse.ArgumentParser(description="TAPP WAMR Mini-Program CLI")
    sub = parser.add_subparsers(dest="command", required=True)

    p_build = sub.add_parser("build", help="Compile C mini-program to app.wasm")
    p_build.add_argument("app_dir", help="Mini-program source directory")
    p_build.add_argument("--no-opt", action="store_true", help="Skip wasm-opt -Oz")
    p_build.set_defaults(func=cmd_build)

    p_pack = sub.add_parser("pack", help="Pack mini-program directory into .tapp")
    p_pack.add_argument("app_dir", help="Mini-program directory")
    p_pack.add_argument("-o", "--output", required=True, help="Output .tapp path")
    p_pack.set_defaults(func=cmd_pack)

    p_inst = sub.add_parser("install", help="Install .tapp package into simulator apps dir")
    p_inst.add_argument("tapp_file", help="Path to .tapp file")
    p_inst.add_argument("--apps-dir", default=str(ROOT_DIR / "apps"), help="Target apps dir")
    p_inst.set_defaults(func=cmd_install)

    p_new = sub.add_parser("new", help="Create a new C mini-program template")
    p_new.add_argument("app_dir", help="New mini-program directory")
    p_new.add_argument("--id", required=True, help="Reverse-DNS app id (e.g. com.demo.hello)")
    p_new.add_argument("--name", required=True, help="Display name")
    p_new.set_defaults(func=cmd_new)

    args = parser.parse_args()
    try:
        args.func(args)
    except Exception as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
