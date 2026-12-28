#!/usr/bin/env python3
"""
Generate source/embedded/include/tapp_embedded_apps.h and
source/embedded/src/tapp_embedded_apps_data.c from built examples/*/app.wasm.
"""

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
EXAMPLES_DIR = ROOT / "examples"
HDR_PATH = ROOT / "source" / "embedded" / "include" / "tapp_embedded_apps.h"
SRC_PATH = ROOT / "source" / "embedded" / "src" / "tapp_embedded_apps_data.c"

# Ordered list of built-in firmware apps (all 14 mini-programs)
BUILTIN_ORDER = [
    "voice_chat",
    "game_2048",
    "cricket_battle",
    "aquarium",
    "particles",
    "wooden_fish",
    "imu_dice",
    "imu_level",
    "sound_radar",
    "breathing",
    "reaction",
    "stopwatch",
    "ui_demo",
    "net_toolbox",
]


def c_escape(s: str) -> str:
    return s.replace("\\", "\\\\").replace('"', '\\"')


def fmt_byte_array(name: str, data: bytes) -> str:
    lines = [f"static const uint8_t {name}[{len(data)}] = {{"]
    for i in range(0, len(data), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    return "\n".join(lines)


def main():
    apps = []
    for folder in BUILTIN_ORDER:
        app_dir = EXAMPLES_DIR / folder
        mpath = app_dir / "manifest.json"
        if not mpath.is_file():
            raise RuntimeError(f"Missing manifest: {mpath}")
        manifest = json.loads(mpath.read_text(encoding="utf-8"))
        wasm_path = app_dir / manifest["entry"]
        if not wasm_path.is_file():
            raise RuntimeError(f"Missing built wasm: {wasm_path} (run tapp.py build first)")
        wasm_bytes = wasm_path.read_bytes()

        assets = []
        assets_dir = app_dir / "assets"
        if assets_dir.is_dir():
            for p in sorted(assets_dir.rglob("*")):
                if p.is_file() and not p.name.startswith("."):
                    rel = p.relative_to(assets_dir).as_posix()
                    assets.append((rel, p.read_bytes()))

        apps.append({
            "folder": folder,
            "id": manifest["id"],
            "name": manifest["name"],
            "version": manifest.get("version", "1.0.0"),
            "memory_pages": int(manifest.get("memoryPages", 2)),
            "stack_size_kb": int(manifest.get("stackSizeKB", 16)),
            "tick_ms": int(manifest.get("tickMs", 0)),
            "wasm": wasm_bytes,
            "assets": assets,
        })

    hdr = f"""#ifndef TAPP_EMBEDDED_APPS_H
#define TAPP_EMBEDDED_APPS_H

#include <stdint.h>

typedef struct {{
    const char    *rel_path;
    const uint8_t *data;
    uint32_t       size;
}} tapp_embedded_asset_t;

typedef struct {{
    const char                  *id;
    const char                  *name;
    const char                  *version;
    int32_t                      memory_pages;
    int32_t                      stack_size_kb;
    int32_t                      tick_ms;
    const uint8_t               *wasm_data;
    uint32_t                     wasm_size;
    const tapp_embedded_asset_t *assets;
    uint32_t                     asset_count;
    const char                  *sd_dir; /* non-NULL for SD card installed apps */
}} tapp_builtin_app_t;

#define TAPP_BUILTIN_APP_COUNT {len(apps)}
extern const tapp_builtin_app_t g_builtin_apps[TAPP_BUILTIN_APP_COUNT];

#endif /* TAPP_EMBEDDED_APPS_H */
"""
    HDR_PATH.write_text(hdr, encoding="utf-8")

    out_parts = [
        '#include "tapp_embedded_apps.h"',
        "#include <stddef.h>",
        "",
    ]

    for idx, app in enumerate(apps):
        out_parts.append(fmt_byte_array(f"g_wasm_app_{idx}", app["wasm"]))
        out_parts.append("")
        if app["assets"]:
            for aidx, (rel, raw) in enumerate(app["assets"]):
                out_parts.append(fmt_byte_array(f"g_asset_{idx}_{aidx}", raw))
                out_parts.append("")
            tbl = [f"static const tapp_embedded_asset_t g_assets_tbl_{idx}[{len(app['assets'])}] = {{"]
            for aidx, (rel, raw) in enumerate(app["assets"]):
                tbl.append(f'    {{ "{c_escape(rel)}", g_asset_{idx}_{aidx}, {len(raw)}u }},')
            tbl.append("};")
            out_parts.append("\n".join(tbl))
            out_parts.append("")

    tbl_lines = ["const tapp_builtin_app_t g_builtin_apps[TAPP_BUILTIN_APP_COUNT] = {"]
    for idx, app in enumerate(apps):
        assets_sym = f"g_assets_tbl_{idx}" if app["assets"] else "NULL"
        tbl_lines.append(
            f'    {{ "{c_escape(app["id"])}", "{c_escape(app["name"])}", "{c_escape(app["version"])}", '
            f'{app["memory_pages"]}, {app["stack_size_kb"]}, {app["tick_ms"]}, '
            f'g_wasm_app_{idx}, {len(app["wasm"])}u, {assets_sym}, {len(app["assets"])}u, NULL }},'
        )
    tbl_lines.append("};")
    out_parts.append("\n".join(tbl_lines) + "\n")

    SRC_PATH.write_text("\n".join(out_parts), encoding="utf-8")
    total_wasm = sum(len(a["wasm"]) for a in apps)
    total_assets = sum(sum(len(r) for _, r in a["assets"]) for a in apps)
    print(f"[GEN] Wrote {len(apps)} built-in apps -> {SRC_PATH.name} "
          f"(wasm={total_wasm}B, assets={total_assets}B)")


if __name__ == "__main__":
    main()
