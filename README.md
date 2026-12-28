# TappBox

<p align="center">
  <b>English</b> | <a href="./README_zh.md">简体中文</a>
</p>

> A circular AMOLED smart desktop companion and embedded mini-program container powered by **WAMR (WebAssembly Micro Runtime) + LVGL v9 + TuyaOpen AI**.

**TappBox** targets the **Waveshare `T5-E1-Touch-AMOLED-1.75`** development board (Tuya T5-E1 / BK7258, 466×466 round touch AMOLED) and ships with a 1:1 macOS desktop simulator. On a single MCU, it combines a **sandboxed WebAssembly mini-program runtime**, a **full-duplex AI voice assistant & emoji pet companion**, a **circular AMOLED UI launcher**, and **battery-aware tiered power management** — fully integrated with the **TuyaOpenIDE** plugin workflow.

---

## Key Highlights

- **WAMR WebAssembly Sandboxed Mini-Program Container**
  - Embedded **WAMR 2.2.0** interpreter (PSRAM-backed heap) with a custom `.tapp` v2 package format (CRC32 integrity check, JSON manifest, bundled PNG/WAV assets).
  - Rich C SDK (`sdk/c/tapp_sdk.h`): UI widgets, RGB565 2D canvas & particle renderer, multi-page slide router, timers, KV storage, HTTP/TCP/HTTPD/MQTT networking, LAN room discovery, audio playback/recording, 6-axis IMU, and **dynamic MCP tool registration** so any mini-program can expose custom voice-callable actions to the AI assistant on the fly.
  - **Dynamic Installation & Fault Isolation**: Install `.tapp` packages dynamically from an **SD card (`/sdcard`)** or a **LAN HTTP App Store**; WebAssembly traps are caught cleanly and return to the launcher without crashing the firmware.
- **Full-Duplex AI Voice Companion & Emoji Pet**
  - Powered by **TuyaOpen AI** with **Opus uplink + streaming MP3 TTS + local KWS wake-word ("你好涂鸦") + hardware AEC/VAD**.
  - **600ms Full-Duplex Barge-in Pre-Roll Buffer**: Continuously buffers AEC-cleaned microphone audio during TTS playback so interrupting the AI mid-sentence preserves your opening words instead of clipping them.
  - **AMOLED Pure-Black Emoji Pet**: Smooth eye blinking, gaze tracking, tap/petting combos, QMI8658 desk-knock/shake reactions, AI emotion sync, and scheduled daily care reminders.
- **Purpose-Built 466×466 Circular AMOLED UI**
  - Custom circular AMOLED **boot ring animation** and **long-press shutdown countdown overlay**.
  - **Honeycomb Cloud** & **Curved Circular List** dual desktop modes, **Clock Watchface** & **Emoji Pet** dual standby screens (swipe horizontally to switch, swipe up to unlock), **0°/90°/180°/270° rotation**, and built-in system apps (Settings, App Store, File Manager, Gallery).
- **Battery Power & Tiered Power-Saving Management**
  - Onboard `bat_adc` voltage sensing (trimmed-mean + EMA filter + 1S Li-Po discharge curve) and `bat_chg` charge-state detection, displayed live on the lock screen, desktop status pill, and Settings.
  - **Tiered Power Policy**: Enables CPU + Wi-Fi DTIM low-power mode and caps screen brightness on battery; true CO5300 AMOLED sleep (`0x28` Display OFF + `0x10` Sleep IN) on auto/manual screen-off; pauses high-frequency timers, puts QMI8658 IMU to sleep, deepens Wi-Fi DTIM, offers a Settings toggle for **screen-off voice wakeup**, and triggers safe auto-shutdown at critical battery voltage (≤ 3.35V).
- **1:1 macOS Desktop Simulator**
  - Built with SDL2 + LVGL v9 + WAMR + libcurl so you can prototype and test `.tapp` mini-programs at 466×466 without flashing hardware.

---

## System Architecture

```mermaid
flowchart TB
    subgraph Apps["Wasm Mini-Program Ecosystem (.tapp v2)"]
        A1["14 Built-in Example Mini-Programs"]
        A2["SD Card & HTTP App Store Dynamic Install"]
    end

    subgraph Runtime["TappBox Core Runtime (LVGL v9 + WAMR 2.2.0)"]
        UI["Circular Launcher, Watchface, Pet Companion & System Apps"]
        WAMR["WAMR Sandbox Interpreter & Native Host Bridge"]
        AI["TuyaOpen AI Engine (KWS, AEC/VAD, 600ms Barge-in Pre-Roll, TTS)"]
        PWR["Power Manager (ADC Battery, Charge Detect, CO5300 Sleep, Wi-Fi/CPU LP)"]
    end

    subgraph HW["Waveshare T5-E1-Touch-AMOLED-1.75 (Tuya T5AI / BK7258)"]
        DISP["1.75-inch 466x466 AMOLED (CO5300 QSPI) + CST9217 Touch"]
        SENSOR["QMI8658 6-Axis IMU + Dual-Mic AEC Audio + TF/SD Card"]
        BAT["MX1.25 Li-Po (GPIO13 ADC, GPIO30 Charge, GPIO18-19 Power)"]
    end

    Apps --> WAMR
    UI <--> WAMR
    UI <--> AI
    UI <--> PWR
    Runtime --> HW
```

---

## Supported Hardware & Development Board

The primary target board is **Waveshare `T5-E1-Touch-AMOLED-1.75`** (TuyaOpen board target: `WAVESHARE_T5AI_TOUCH_AMOLED_1_75`):

| Component | Specification |
| :--- | :--- |
| **Development Board** | Waveshare **T5-E1-Touch-AMOLED-1.75** (`WAVESHARE_T5AI_TOUCH_AMOLED_1_75`) |
| **SoC / Module** | **Tuya T5-E1 (BK7258)** · ARM Cortex-M33 @ 480 MHz · Wi-Fi 6 + BLE 5.4 |
| **Memory** | 8 MB Flash + 16 MB PSRAM |
| **Display** | 1.75-inch round AMOLED, 466×466 RGB565, **CO5300** controller (QSPI 80 MHz) |
| **Touch** | Capacitive **CST9217** (I2C0: SCL=GPIO20, SDA=GPIO21) |
| **IMU** | 6-axis **QMI8658** (shared I2C0, address `0x6B`) |
| **Audio** | Dual-mic AEC input (MIC1 + MIC2 reference) + Speaker PA (`pa_ctrl`=GPIO28) |
| **Buttons & Power** | Home key (GPIO12), Power key `sys_out` (GPIO18: short press screen on/off, hold 3s power off), Power latch `sys_en` (GPIO19), Battery ADC `bat_adc` (GPIO13 / ADC0 CH15), Charge status `bat_chg` (GPIO30) |
| **Storage** | Onboard TF/SD card slot (SDIO: GPIO2/3/4/5/10/11, CD=GPIO8) |

---

## Building & Flashing with the TuyaOpenIDE Plugin (Recommended)

This project follows the standard **TuyaOpen** workspace layout and is designed to work seamlessly with the **TuyaOpenIDE** extension in **VS Code / Cursor**:

1. **Install TuyaOpenIDE**: Search for **TuyaOpenIDE** in the VS Code / Cursor Extensions Marketplace, install it, and open the repository root. The plugin automatically detects `tuyaopen.project.ini` and the `WAVESHARE_T5AI_TOUCH_AMOLED_1_75` board, and provisions the T5AI SDK and ARM toolchain.
2. **Configure TuyaOpen AI Credentials (Keep Out of Git)**:
   - Copy the local template:
     ```bash
     cp source/embedded/include/tapp_ai_config.local.h.example \
        source/embedded/include/tapp_ai_config.local.h
     ```
   - Fill in your `TAPP_TUYA_PRODUCT_ID`, `TAPP_TUYA_UUID`, and 32-character `TAPP_TUYA_AUTHKEY` inside `tapp_ai_config.local.h` (already listed in `.gitignore`), **or** authorize the device directly via the **TuyaOpenIDE Developer Platform** panel.
3. **Build, Flash & Monitor**:
   - **Via TuyaOpenIDE UI**: Click **Build** → connect the board via USB-C → click **Flash** → open **Serial Monitor**.
   - **Via CLI** (inside the TuyaOpenIDE terminal):
     ```bash
     cd source/embedded
     tos.py check   # Verify SDK & toolchain
     tos.py build   # Output: TappBox_QIO_1.0.0.bin
     tos.py flash   # Flash to device
     ```

---

## Mini-Program Development Guide (Including AI Vibe-Coding)

Every TappBox mini-program is a lightweight **C → WebAssembly (`.wasm`)** module packaged into a `.tapp` archive with its `manifest.json` and optional `assets/` (PNG/WAV).

### 1. Minimal Mini-Program Structure

```text
examples/my_app/
├── manifest.json     # App ID, name, version, memoryPages, tickMs, permissions
├── main.c            # C source using #include "tapp_sdk.h"
└── assets/           # Optional PNG icons/sprites & WAV sound effects
```

A mini-program implements up to 5 exported lifecycle hooks:

| Exported Hook | Purpose |
| :--- | :--- |
| `TAPP_EXPORT void app_on_launch(void)` | Called once on startup (load KV state, init variables) |
| `TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param)` | Build LVGL UI widgets for the current page via `sys_ui_*` |
| `TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type)` | Handle button clicks (`TAPP_EVENT_CLICK`) and timers (`TAPP_EVENT_TIMER`) |
| `TAPP_EXPORT void app_on_tick(void)` | Periodic game/animation loop (interval set by `tickMs` in `manifest.json`) |
| `TAPP_EXPORT void on_ai_tool(int32_t cb_id, int32_t args_len)` | Optional callback invoked when the AI voice assistant calls a dynamically registered MCP tool |
| `TAPP_EXPORT void app_on_destroy(void)` | Cleanup hook when the user exits |

#### Dynamic MCP Tool Registration (Voice-Control Any Mini-Program)

Mini-programs can dynamically register up to **8 custom MCP tools** at runtime via `sys_ai_register_tool()`. While the app is active, the TuyaOpen AI voice assistant automatically discovers these tools and can invoke them by voice — and they are automatically unregistered when the mini-program exits:

```c
#define TOOL_RESET_SCORE 1

TAPP_EXPORT void app_on_launch(void) {
    /* Dynamically expose an MCP tool to the AI voice assistant */
    sys_ai_register_tool("reset_score", "Reset the current game score to zero", TOOL_RESET_SCORE);
}

TAPP_EXPORT void on_ai_tool(int32_t cb_id, int32_t args_len) {
    char args[256] = {0};
    if (args_len > 0) sys_ai_read_tool_args(args, sizeof(args));
    if (cb_id == TOOL_RESET_SCORE) {
        /* Handle voice command inside your mini-program */
    }
}
```

### 2. Build, Pack & Test Loop

```bash
# Scaffold a new mini-program
python3 tools/tapp.py new examples/my_app --id com.tappbox.myapp --name "My App"

# Compile C -> WebAssembly (requires clang with wasm32 target / wasi-sdk)
python3 tools/tapp.py build examples/my_app

# Pack into a .tapp v2 archive (with CRC32 + assets)
python3 tools/tapp.py pack examples/my_app -o store/my_app.tapp

# Preview immediately in the macOS 466x466 simulator
./simulator/build/tappbox-sim --install store/my_app.tapp
```

**Deploying to the real T5AI hardware**:
- **Method A (SD Card)**: Copy `store/my_app.tapp` onto the TF card and install it directly from the device's built-in **File Manager** app.
- **Method B (LAN App Store)**: Run `python3 tools/store_server.py --dir store --port 9000` on your computer and download it from the device's **App Store** app.
- **Method C (Bundle into Firmware)**: Run `python3 tools/gen_embedded_apps.py` to regenerate `source/embedded/src/tapp_embedded_apps_data.c`, then rebuild with `tos.py build`.

### 3. Fast AI-Assisted Mini-Program Creation (Vibe-Coding Prompt)

Because the entire SDK lives in a single header (`sdk/c/tapp_sdk.h`) and each example is a compact single-file C app, **AI coding assistants (Antigravity, Cursor, Claude Code, etc.) can build a complete `.tapp` mini-program in one turn**.

Paste the following prompt into your AI assistant while inside the `TappBox` workspace:

```text
Please create a new TappBox Wasm mini-program in `examples/<your_app_name>/`.

Reference files to read first:
1. `sdk/c/tapp_sdk.h` (all available sys_ui, sys_gfx, sys_audio, sys_imu, sys_sys, sys_net, sys_ai APIs)
2. `examples/wooden_fish/main.c` and `examples/wooden_fish/manifest.json` (clean single-file reference)

Requirements:
- App idea: <describe your app/game here, e.g. "A Pomodoro focus timer with circular progress arc, chime sound, and tap-to-pause">
- Target display: 466x466 circular AMOLED (pure black #000000 background; keep interactive buttons inside the circular safe zone, ~60px away from corners)
- Freestanding Wasm C: do NOT depend on libc printf/malloc; use small static buffers and the helper functions in `tapp_sdk.h`
- Export `app_on_launch`, `page_on_load`, `on_ui_event`, `app_on_tick` (if needed), `on_ai_tool` (if registering dynamic MCP tools via `sys_ai_register_tool`), and `app_on_destroy` with `TAPP_EXPORT`
- After writing `manifest.json` and `main.c`, build and pack it with:
  `python3 tools/tapp.py build examples/<your_app_name>`
  `python3 tools/tapp.py pack examples/<your_app_name> -o store/<your_app_name>.tapp`
```

---

## 14 Built-in Example Mini-Programs (`examples/`)

| Mini-Program | Directory | Highlights |
| :--- | :--- | :--- |
| **Cricket Battle** | `cricket_battle` | LAN discovery + 4-digit PIN TCP multiplayer + sprites + real chirp WAV |
| **AI Voice Chat** | `voice_chat` | Full-duplex TuyaOpen AI voice conversation & live captions |
| **Aquarium** | `aquarium` | Mic blow bubbles + voice feeding + transparent PNG assets |
| **2048** | `game_2048` | Swipe puzzle + musical merge tones + KV high-score persistence |
| **Nebula Particles** | `particles` | 400 RGB565 trailing particles @ 30 FPS |
| **IMU Dice** | `imu_dice` | QMI8658 shake-to-roll physical dice |
| **Spirit Level** | `imu_level` | QMI8658 real-time tilt bubble level |
| **Wooden Fish** | `wooden_fish` | Tap/shake counter + animated ring + KV persistence + tone |
| **Sound Radar** | `sound_radar` | Real-time microphone level & circular radar visualizer |
| **Reaction Test** | `reaction` | Millisecond touch reaction speed benchmark |
| **Breathing Guide** | `breathing` | Circular rhythmic breathing animation |
| **Stopwatch** | `stopwatch` | High-precision stopwatch with lap tracking |
| **Net Toolbox** | `net_toolbox` | HTTP GET / TCP / embedded HTTP server (`:8088`) / MQTT 3.1.1 |
| **UI Router Demo** | `ui_demo` | Multi-page slide transitions, timers, KV storage & Wasm trap recovery |

---

## Quick Start (macOS Desktop Simulator)

```bash
# 1. Build the 466x466 circular simulator
cmake -S simulator -B simulator/build -G Ninja
cmake --build simulator/build

# 2. Build, pack, and install sample mini-programs
for app in particles ui_demo game_2048 net_toolbox aquarium cricket_battle; do
  python3 tools/tapp.py build examples/$app
  python3 tools/tapp.py pack examples/$app -o store/$app.tapp
  ./simulator/build/tappbox-sim --install store/$app.tapp --check-only
done

# 3. Launch TappBox Simulator (swipe up to unlock, swipe left/right to switch watchface & pet)
./simulator/build/tappbox-sim

# Optional: start local HTTP App Store server in another terminal
python3 tools/store_server.py --dir store --port 9000
```

---

## Project Layout

```text
TappBox/
├── source/
│   ├── embedded/                    # TuyaOpen T5AI firmware (`tos.py build`)
│   │   ├── include/
│   │   │   ├── tapp_embedded.h      # Unified firmware subsystem headers
│   │   │   ├── tapp_ai_config.h     # Credential entry (auto-includes gitignored local file)
│   │   │   └── tapp_ai_config.local.h.example
│   │   └── src/                     # Launcher, Pet, AI, Power, IMU, Audio, Net, WAMR Runtime, System Apps
│   └── miniapp/                     # Tuya Panel miniapp template (Ray)
├── simulator/                       # macOS 466x466 circular AMOLED simulator (SDL2 + LVGL v9 + WAMR)
├── sdk/
│   ├── c/tapp_sdk.h                 # Wasm Mini-Program C SDK
│   └── fonts/                       # Embedded CJK font (PuHui 16px)
├── tools/
│   ├── tapp.py                      # Mini-program CLI: new / build / pack (.tapp v2) / install
│   ├── gen_embedded_apps.py         # Bundle .tapp apps into firmware C array
│   └── store_server.py              # Local HTTP App Store server (:9000)
├── examples/                        # 14 Wasm mini-program sources
├── docs/architecture.md             # Architecture design document
└── tuyaopen.project.ini             # TuyaOpenIDE project descriptor
```

---

## Security Notice

- Never commit your personal Tuya `PID`, `UUID`, `AUTHKEY`, or Wi-Fi passwords into tracked source files.
- Always store local credentials in `source/embedded/include/tapp_ai_config.local.h` (ignored by `.gitignore`).
