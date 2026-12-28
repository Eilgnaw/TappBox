# TappBox

<p align="center">
  <a href="./README.md">English</a> | <b>简体中文</b>
</p>

> 基于 **WAMR (WebAssembly Micro Runtime) + LVGL v9 + TuyaOpen AI** 打造的圆形 AMOLED 智能桌面伴侣与嵌入式小程序容器。

**TappBox** 面向 **微雪 Waveshare `T5-E1-Touch-AMOLED-1.75`**（Tuya T5-E1 / BK7258，466×466 圆形触控 AMOLED 屏）开发，同时提供 1:1 的 macOS 桌面模拟器。它在一颗 MCU 上集成了 **WebAssembly 沙箱小程序运行环境**、**全双工 AI 语音助手与桌面表情宠物**、**圆形 AMOLED 极简交互桌面** 以及 **电池供电分级省电管理**，并深度适配 **TuyaOpenIDE 插件** 的一体化开发与烧录工作流。

---

## 核心亮点

- **WAMR WebAssembly 沙箱小程序容器**
  - 内置 **WAMR 2.2.0** 解释器（PSRAM 托管堆）与自定义 `.tapp` v2 打包格式（含 CRC32 校验、JSON 清单与内嵌 PNG/WAV 资源）。
  - 提供完整的 C SDK（`sdk/c/tapp_sdk.h`）：UI 控件、RGB565 2D 画布与粒子渲染、多页路由动画、定时器、KV 存储、HTTP/TCP/HTTPD/MQTT 网络、局域网发现、音频播放/录音、六轴 IMU，以及**动态 MCP Tool 注册能力**，让任意小程序都能在运行时把自定义功能暴露给 AI 语音助手直接语音操控。
  - **动态安装与安全隔离**：支持从 **SD 卡（`/sdcard`）** 或 **局域网 HTTP 应用商店** 动态下载安装 `.tapp` 小程序；小程序运行异常（Trap）时自动安全回收并返回桌面，不影响系统稳定。
- **全双工 AI 语音伴侣 + 灵动表情桌宠**
  - 基于 **TuyaOpen AI** 实现 **Opus 实时上行 + 流式 MP3 TTS 播报 + 本地「你好涂鸦」KWS 唤醒 + 硬件 AEC/VAD**。
  - **600ms 全双工打断预录缓冲**：TTS 播报期间持续滚动缓存 AEC 降噪后的麦克风音频，语音打断瞬间连同开头几个字完整上送云端 ASR，告别「能打断但吞开头字」的痛点。
  - **纯黑 AMOLED 表情宠物**：支持眨眼、眼神追踪、摸头/连点彩蛋、QMI8658 敲桌/晃动反馈、AI 情绪联动与早安/午饭/下午茶/晚安/久坐主动关怀提醒。
- **466×466 圆形 AMOLED 深度定制体验**
  - 专属圆形 AMOLED **开机光环动画**与**长按关机倒计时界面**。
  - 支持 **蜂窝灵动云** / **环形曲率列表** 双桌面视图、**数字表盘** / **表情宠物** 双待机页（左右滑动切换、上滑解锁）、**0°/90°/180°/270° 四方向旋转**，以及内置系统应用（设置、应用商店、文件管理、相册）。
- **电池供电与分级省电管理**
  - 支持板载 `bat_adc` 电量采集（去极值平均 + 指数滤波 + 1S 锂电放电曲线）与 `bat_chg` 充电状态识别，在锁屏、桌面顶栏和设置页实时显示电量百分比与充电状态。
  - **分级省电策略**：电池亮屏自动启用 CPU + Wi-Fi DTIM 低功耗并智能限制亮度上限；自动/手动息屏时向 CO5300 发送 `0x28`+`0x10` 实现真正断发光休眠，同步休眠 QMI8658 六轴、暂停高频定时器并加深 Wi-Fi DTIM；支持设置中开关**息屏语音唤醒**；超低电量（≤ 3.35V）自动拉低电源锁存保护电池防过放。
- **macOS 1:1 圆形桌面模拟器**
  - 基于 SDL2 + LVGL v9 + WAMR + libcurl，无需实体硬件即可在电脑上完整预览 466×466 圆形界面、调试自研 Wasm 小程序与本地应用商店。

---

## 系统架构

```mermaid
flowchart TB
    subgraph Apps["Wasm 小程序生态 (.tapp v2)"]
        A1["14 款内置示例小程序"]
        A2["SD 卡与 HTTP 应用商店动态安装"]
    end

    subgraph Runtime["TappBox 核心运行时 (LVGL v9 + WAMR 2.2.0)"]
        UI["圆形桌面 Launcher / 锁屏表盘 / 表情桌宠 / 系统应用"]
        WAMR["WAMR 沙箱解释器与 Native Host Bridge"]
        AI["TuyaOpen AI 引擎 (KWS / AEC+VAD / 600ms 打断预录 / TTS)"]
        PWR["电源管理 (ADC 电量 / 充电检测 / CO5300 息屏 / Wi-Fi 与 CPU 低功耗)"]
    end

    subgraph HW["Waveshare T5-E1-Touch-AMOLED-1.75 (Tuya T5AI / BK7258)"]
        DISP["1.75 寸 466x466 AMOLED (CO5300 QSPI) + CST9217 触控"]
        SENSOR["QMI8658 六轴 IMU + 双麦 AEC 音频 + TF/SD 卡槽"]
        BAT["MX1.25 锂电接口 (GPIO13 ADC / GPIO30 充电 / GPIO18-19 开关机)"]
    end

    Apps --> WAMR
    UI <--> WAMR
    UI <--> AI
    UI <--> PWR
    Runtime --> HW
```

---

## 支持硬件与开发板

本项目主目标开发板为 **微雪 Waveshare `T5-E1-Touch-AMOLED-1.75`**（TuyaOpen 板级配置：`WAVESHARE_T5AI_TOUCH_AMOLED_1_75`）：

| 项目 | 规格说明 |
| :--- | :--- |
| **开发板型号** | Waveshare **T5-E1-Touch-AMOLED-1.75**（`WAVESHARE_T5AI_TOUCH_AMOLED_1_75`） |
| **主控模组 / 芯片** | **Tuya T5-E1 (BK7258)** · ARM Cortex-M33 @ 480 MHz · Wi-Fi 6 + BLE 5.4 |
| **存储资源** | 8 MB Flash + 16 MB PSRAM |
| **显示屏** | 1.75 英寸圆形 AMOLED，466×466 RGB565，驱动 IC **CO5300**（QSPI 80 MHz） |
| **触摸屏** | 电容触控 **CST9217**（I2C0：SCL=GPIO20，SDA=GPIO21） |
| **运动传感器** | 6 轴 IMU **QMI8658**（与触控共用 I2C0，地址 `0x6B`） |
| **音频** | 板载双路麦克风（MIC1 拾音 + MIC2 AEC 回采）+ 功放（`pa_ctrl`=GPIO28） |
| **按键与电源管理** | Home 键（GPIO12）、电源键 `sys_out`（GPIO18：短按息屏/亮屏，长按 3s 关机）、电源锁存 `sys_en`（GPIO19）、电池电压 `bat_adc`（GPIO13 / ADC0 CH15）、充电状态 `bat_chg`（GPIO30） |
| **扩展存储** | 板载 TF/SD 卡槽（SDIO：GPIO2/3/4/5/10/11，CD=GPIO8） |

---

## 使用 TuyaOpenIDE 插件开发与烧录（推荐）

本项目基于 **TuyaOpen** 标准工程结构创建，强烈推荐使用 **VS Code / Cursor 安装 `TuyaOpenIDE` 插件** 进行一站式开发、授权、编译与烧录：

1. **安装插件**：在 VS Code / Cursor 扩展商店搜索并安装 **TuyaOpenIDE** 插件，使用它打开本仓库根目录（插件会自动识别 `tuyaopen.project.ini` 与 `WAVESHARE_T5AI_TOUCH_AMOLED_1_75` 板级配置，并自动部署 T5AI 工具链与 `TuyaOpenSDK`）。
2. **配置涂鸦云 AI 授权码（切勿提交到仓库）**：
   - 复制模板文件：
     ```bash
     cp source/embedded/include/tapp_ai_config.local.h.example \
        source/embedded/include/tapp_ai_config.local.h
     ```
   - 在 `source/embedded/include/tapp_ai_config.local.h`（已被 `.gitignore` 忽略）中填入你在涂鸦开发者平台创建的 `TAPP_TUYA_PRODUCT_ID`、`TAPP_TUYA_UUID` 和 32 位 `TAPP_TUYA_AUTHKEY`；
   - 或直接通过 **TuyaOpenIDE 插件 → 设备授权 / 开发者平台面板** 完成授权与云端产品同步。
3. **编译与烧录**：
   - **插件方式**：在 TuyaOpenIDE 侧边栏点击 **Build（编译）** → 连接开发板 Type-C 数据线 → 点击 **Flash（烧录）** → 打开 **Serial Monitor（串口监视器）** 查看实时日志。
   - **命令行方式**（在 TuyaOpenIDE 集成终端或激活 TuyaOpen 环境后）：
     ```bash
     cd source/embedded
     tos.py check   # 检查 SDK 与工具链环境
     tos.py build   # 编译生成 TappBox_QIO_1.0.0.bin
     tos.py flash   # 烧录固件到开发板
     ```

---

## 小程序制作教程（含 AI 快速开发指南）

TappBox 的每个小程序都是一个轻量的 **C → WebAssembly (`.wasm`)** 模块，连同 `manifest.json` 和可选的 `assets/`（PNG/WAV 资源）打包成单个 `.tapp` 文件即可跨模拟器与真机运行。

### 1. 小程序目录结构与生命周期

```text
examples/my_app/
├── manifest.json     # 应用 ID、名称、版本、内存页数、tickMs 帧间隔、权限
├── main.c            # 引入 #include "tapp_sdk.h" 的 C 源码
└── assets/           # 可选：PNG 图标/精灵图与 WAV 音效
```

小程序通过 `TAPP_EXPORT` 导出最多 5 个生命周期函数：

| 导出函数 | 作用说明 |
| :--- | :--- |
| `TAPP_EXPORT void app_on_launch(void)` | 启动时调用一次（读取 KV 存档、初始化状态） |
| `TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param)` | 使用 `sys_ui_*` 构建当前页面的 LVGL 控件 |
| `TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type)` | 处理按钮点击（`TAPP_EVENT_CLICK`）和定时器（`TAPP_EVENT_TIMER`） |
| `TAPP_EXPORT void app_on_tick(void)` | 周期性动画/游戏主循环（间隔由 `manifest.json` 的 `tickMs` 指定） |
| `TAPP_EXPORT void on_ai_tool(int32_t cb_id, int32_t args_len)` | 可选：当 AI 语音助手调用本小程序动态注册的 MCP Tool 时触发的回调 |
| `TAPP_EXPORT void app_on_destroy(void)` | 退出小程序时的清理回调 |

#### 动态注册 MCP Tool（让 AI 语音直接操控小程序）

每个小程序都可以在运行时通过 `sys_ai_register_tool()` 动态注册最多 **8 个自定义 MCP Tool**。小程序运行期间，系统 AI 语音助手会自动发现这些工具并支持自然语言语音调用；退出小程序时工具会自动注销清理：

```c
#define TOOL_RESET_SCORE 1

TAPP_EXPORT void app_on_launch(void) {
    /* 动态向 AI 语音助手注册一个 MCP Tool */
    sys_ai_register_tool("reset_score", "将当前游戏分数清零重新开始", TOOL_RESET_SCORE);
}

TAPP_EXPORT void on_ai_tool(int32_t cb_id, int32_t args_len) {
    char args[256] = {0};
    if (args_len > 0) sys_ai_read_tool_args(args, sizeof(args));
    if (cb_id == TOOL_RESET_SCORE) {
        /* 响应 AI 语音调用，执行小程序内部逻辑 */
    }
}
```

### 2. 创建、编译、打包与部署流程

```bash
# 1. 创建新小程序脚手架
python3 tools/tapp.py new examples/my_app --id com.tappbox.myapp --name "我的应用"

# 2. 编译 C -> WebAssembly（需安装支持 wasm32 的 clang / wasi-sdk）
python3 tools/tapp.py build examples/my_app

# 3. 打包成 .tapp v2 包（含 CRC32 校验与资源）
python3 tools/tapp.py pack examples/my_app -o store/my_app.tapp

# 4. 在 macOS 466×466 模拟器中立即运行预览
./simulator/build/tappbox-sim --install store/my_app.tapp
```

**安装到 T5AI 真机的 3 种方式**：
- **方式 A（SD 卡安装）**：将 `store/my_app.tapp` 拷入 TF 卡，在设备内置的 **文件管理** 中直接点击安装。
- **方式 B（局域网应用商店）**：在电脑运行 `python3 tools/store_server.py --dir store --port 9000`，在设备 **应用商店** 一键下载安装。
- **方式 C（内置打包进固件）**：运行 `python3 tools/gen_embedded_apps.py` 更新 `source/embedded/src/tapp_embedded_apps_data.c`，再 `tos.py build` 重新烧录。

### 3. 如何让 AI 快速帮你开发小程序（推荐 Prompt 模板）

因为整个小程序 SDK 高度收敛在单个头文件 `sdk/c/tapp_sdk.h` 中，且每个示例都是简洁的单文件 C 程序，你可以直接用 **Antigravity / Cursor / Claude Code** 等 AI 编程助手**一轮对话生成并打包一个完整小程序**。

在打开 `TappBox` 仓库后，直接复制下面的提示词发给 AI：

```text
请帮我在 `examples/<你的应用目录名>/` 下创建一个新的 TappBox Wasm 小程序。

请先阅读以下参考文件：
1. `sdk/c/tapp_sdk.h`（包含全部 sys_ui、sys_gfx、sys_audio、sys_imu、sys_sys、sys_net、sys_ai 接口）
2. `examples/wooden_fish/main.c` 和 `examples/wooden_fish/manifest.json`（标准单文件示例）

开发要求：
- 功能需求：<在这里描述你想做的小程序，例如：“一个番茄钟专注计时器，外圈用圆弧显示倒计时进度，点击切换开始/暂停，结束时播放提示音并记录今日完成次数”>
- 屏幕适配：466×466 圆形 AMOLED（纯黑 #000000 背景，可点击按钮放在圆内安全区，避开四角约 60px）
- 独立 Wasm C 环境：不依赖 libc 的 printf/malloc，使用静态数组和 `tapp_sdk.h` 提供的宿主接口
- 使用 `TAPP_EXPORT` 导出 `app_on_launch`、`page_on_load`、`on_ui_event`、`app_on_tick`（如需要）、`on_ai_tool`（如需用 `sys_ai_register_tool` 动态注册 MCP Tool）和 `app_on_destroy`
- 写完 `manifest.json` 和 `main.c` 后，执行以下命令验证编译与打包：
  `python3 tools/tapp.py build examples/<你的应用目录名>`
  `python3 tools/tapp.py pack examples/<你的应用目录名> -o store/<你的应用目录名>.tapp`
```

---

## 内置 14 款示例小程序（`examples/`）

| 小程序 | 目录 | 核心能力演示 |
| :--- | :--- | :--- |
| **斗蛐蛐** | `cricket_battle` | 局域网广播发现 + 4 位房间码 TCP 双人联机对战 + 精灵图 + 真实虫鸣 WAV |
| **AI 语音助手** | `voice_chat` | 涂鸦全双工语音对话、实时字幕与唤醒交互 |
| **电子水族箱** | `aquarium` | 麦克风吹泡泡 + 语音喂鱼 + 透明 PNG 资源 |
| **2048** | `game_2048` | 手势滑动 + 合成音效 + KV 最高分持久化 |
| **星云粒子** | `particles` | 400 颗 RGB565 拖尾粒子 @ 30 FPS 渲染 |
| **六轴骰子** | `imu_dice` | QMI8658 摇晃物理掷骰子 |
| **水平仪** | `imu_level` | QMI8658 实时倾角气泡水平仪 |
| **电子木鱼** | `wooden_fish` | 敲击动画、功德计数持久化与音效 |
| **声源雷达** | `sound_radar` | 麦克风实时音量波形与雷达视觉 |
| **反应力测试** | `reaction` | 毫秒级触控反应计时 |
| **呼吸训练** | `breathing` | 圆形律动呼吸引导动画 |
| **秒表** | `stopwatch` | 高精度计时与计次 |
| **网络工具箱** | `net_toolbox` | HTTP GET / TCP / 内嵌 HTTP 服务器（`:8088`）/ MQTT 3.1.1 |
| **UI 路由演示** | `ui_demo` | 多页滑动路由、定时器、KV 存储与 Wasm Trap 容错恢复 |

---

## 快速体验：macOS 桌面模拟器

```bash
# 1. 编译 466×466 圆形桌面模拟器
cmake -S simulator -B simulator/build -G Ninja
cmake --build simulator/build

# 2. 编译、打包并安装示例小程序
for app in particles ui_demo game_2048 net_toolbox aquarium cricket_battle; do
  python3 tools/tapp.py build examples/$app
  python3 tools/tapp.py pack examples/$app -o store/$app.tapp
  ./simulator/build/tappbox-sim --install store/$app.tapp --check-only
done

# 3. 启动模拟器（在锁屏表盘上滑解锁，左右滑切换时钟/表情桌宠）
./simulator/build/tappbox-sim

# 可选：启动本地 HTTP 应用商店
python3 tools/store_server.py --dir store --port 9000
```

---

## 目录结构

```text
TappBox/
├── source/
│   ├── embedded/                    # TuyaOpen T5AI 固件源码 (tos.py build)
│   │   ├── include/
│   │   │   ├── tapp_embedded.h      # 固件各子系统统一接口
│   │   │   ├── tapp_ai_config.h     # 涂鸦凭据入口（自动引入本地忽略文件）
│   │   │   └── tapp_ai_config.local.h.example
│   │   └── src/                     # Launcher、Pet、AI、Power、IMU、Audio、Net、WAMR Runtime、系统应用
│   └── miniapp/                     # 涂鸦智能面板小程序模板 (Ray)
├── simulator/                       # macOS 466×466 圆形 AMOLED 桌面模拟器 (SDL2 + LVGL v9 + WAMR)
├── sdk/
│   ├── c/tapp_sdk.h                 # Wasm 小程序 C SDK 头文件
│   └── fonts/                       # 嵌入式精简中文字库 (普惠体 16px)
├── tools/
│   ├── tapp.py                      # 小程序 CLI：new / build / pack (.tapp v2) / install
│   ├── gen_embedded_apps.py         # 将示例 .tapp 打包嵌入固件 C 数组
│   └── store_server.py              # 本地 HTTP 应用商店服务 (:9000)
├── examples/                        # 14 款 Wasm 示例小程序源码
├── docs/architecture.md             # 架构设计文档
└── tuyaopen.project.ini             # TuyaOpenIDE 工程描述文件
```

---

## 安全与开源提示

- 请勿将个人涂鸦 `PID` / `UUID` / `AUTHKEY` 或 Wi-Fi 密码硬编码进受追踪的源码文件；
- 本地凭据请统一写在 `source/embedded/include/tapp_ai_config.local.h`（已加入 `.gitignore`）。
