以下是一套面向 **涂鸦 T5-E1（BK7258 / ARM Cortex-M33F 480 MHz，16 MB PSRAM，640 KB SRAM，8 MB Flash，466×466 圆形 AMOLED）** 的 **WAMR 小程序容器完整落地方案**。  
相比 QuickJS，这套方案放弃了 JS 动态脚本的灵活性，换取了**零 GC 停顿、更强沙箱隔离、连续内存整块回收，以及更适合高密度粒子和实时动画的执行效率**。

## **1\. 整体架构（4 层解耦）**

```
+------------------------------------------------------------+
|  小程序层 (.wasm)   [C / C++ / Rust / AssemblyScript 编译]  |
|   - 1024 / 桌面微生态瓶 / 高密度粒子特效 / 蓝牙雷达          |
+------------------------------------------------------------+
|  容器层 (WAMR)      [单前台沙箱 + 线性内存隔离]              |
|   - 生命周期分发 (on_launch / on_load / on_show / on_tick)  |
|   - 导出表校验 & Trap 异常兜底 (越界/除零自动退回桌面)        |
+------------------------------------------------------------+
|  桥接层 (Native API) [静态签名 NativeSymbol 注册]           |
|   - sys_ui (ID 句柄表)      - sys_gfx (lv_canvas 批量绘制)  |
|   - sys_router (页面栈)     - sys_timer / sys_storage       |
+------------------------------------------------------------+
|  宿主与底座层 (C / FreeRTOS / TuyaOpen)                     |
|   - Launcher 圆形桌面  - .tapp 包管理  - BLE 传包/双机互传   |
|   - LVGL 渲染 / CO5300 屏驱 / CST9217 触控 / LittleFS       |
+------------------------------------------------------------+
```

**关键工程原则**：

* **单线程执行**：WAMR 与 LVGL 运行在同一个 FreeRTOS 任务上下文中。BLE、定时器或触控事件统一在主循环或通过 lv\_async\_call() 投递执行，省去跨线程锁。  
* **单前台沙箱**：同时只实例化一个 .wasm 小程序。退出时直接销毁 WAMR 实例与线性内存，彻底释放空间。  
* **高频渲染不跨界**：粒子物理在 Wasm 连续数组里算完，每帧只跨一次边界调用宿主 render\_particles(buf, byte\_len) 批量写入 RGB565 画布。

## **2\. 硬件资源规划与 WAMR 编译配置**

### **内存与存储划分**

| 区域 | 容量 | 分配建议 |
| :---- | :---- | :---- |
| **Flash** | 8 MB | 固件（含 WAMR 解释器 \+ LVGL \+ BLE/Wi-Fi）+ **LittleFS 分区（约 2–4 MB）** 存放 /apps/ |
| **片上 SRAM** | 640 KB | FreeRTOS 任务栈、LVGL 局部刷新缓冲、WAMR 调宿主 C 函数的临时执行栈（约 16–32 KB） |
| **外部 PSRAM** | 16 MB | **整屏 RGB565 画布缓冲（约 434 KB）** \+ PNG 图标解码缓存 \+ **Wasm 线性内存（单 App 64–256 KB）** |

### **WAMR 推荐裁剪配置（CMake）**

使用官方 build-scripts/runtime\_lib.cmake 接入工程，在 include(...) 之前设置以下关键选项：

```
set(WAMR_BUILD_INTERP 1)            # 开启解释器
set(WAMR_BUILD_FAST_INTERP 0)       # 0=经典解释器(Flash极省); 追求速度可改 1
set(WAMR_BUILD_AOT 0)               # MVP 先关，后续追求极限帧率再开
set(WAMR_BUILD_LIBC_BUILTIN 1)      # 开启内置精简 libc
set(WAMR_BUILD_LIBC_WASI 0)         # 关闭 WASI（避免暴露文件系统与额外开销）
set(WAMR_BUILD_MULTI_MODULE 0)      # 单文件 .wasm，关闭多模块
set(WAMR_BUILD_BULK_MEMORY_OPT 1)   # 开启批量内存拷贝优化

# 目标架构与平台（根据你接入的 TuyaOpen/FreeRTOS 适配目录填写）
set(WAMR_BUILD_TARGET "THUMBV7_VFP") # 匹配 Cortex-M33F 硬浮点调用约定
set(WAMR_BUILD_PLATFORM "freertos")  # 需提供 platform 层 malloc/free（指向 PSRAM）
```

**提示**：把 WAMR 内存分配器重定向到 BK7258 的 **PSRAM malloc/free**，而 C 调用栈留在 SRAM，兼顾容量与调用速度。

## **3\. 小程序包格式（**.tapp**）与编译工具链**

复用之前的自定义单文件二进制包格式（无 ZIP 解压负担，适合 BLE 分包与双机互传）：

### **设备端 LittleFS 目录**

```
/apps/
└── com.demo.particles/
    ├── manifest.json       # 元信息、入口、所需内存页数与 API 版本
    ├── icon.png            # 桌面图标（64×64 或 96×96）
    ├── app.wasm            # 编译优化后的单文件 WebAssembly 模块
    └── data.json           # sys_storage 独立键值存储
```

### manifest.json**（WAMR 版精简）**

```json
{
  "id": "com.demo.particles",
  "name": "星云生态瓶",
  "version": "1.0.0",
  "icon": "icon.png",
  "entry": "app.wasm",
  "runtime": "wasm",
  "memoryPages": 2,         // 每页 64 KB，2 页 = 128 KB 线性内存上限
  "stackSizeKB": 16,
  "tickMs": 33,             // 可选：主循环帧回调间隔 (~30 FPS)，0 表示纯事件驱动
  "minApiVersion": 1
}
```

### **电脑端开发与打包链路**

1. **写代码**：用 **C**（wasi-sdk / clang \--target=wasm32 \-O3 \-nostdlib \-Wl,--no-entry \-Wl,--export-dynamic）或 **Rust**（wasm32-unknown-unknown）编写小程序。  
2. **瘦身**：使用 wasm-opt \-Oz（Binaryen）压缩体积、剔除调试段，通常单个粒子/小游戏 .wasm 可控制在几 KB 到几十 KB。  
3. **封包**：用 Python 脚本校验 manifest.json，生成 16B Header \+ Index Table \+ Payload（Flags 位标记 runtime=wasm）的 .tapp 单文件包，计算 CRC32。  
4. **无线安装**：BLE GATT 分包（\~240 B/包）发往设备 /tmp/incoming.tapp，校验通过后落盘 /apps/\<app\_id\>/ 并刷新桌面。

## **4\. 宿主 API 设计（**NativeSymbol **规范）**

WAMR 中不要在导入函数里传裸指针，而是利用签名串声明类型（i\=int32，\$\=**自动边界校验的字符串**，\*\+\~\=**自动边界校验的缓冲区指针+字节长度**）。  
MVP 阶段划分为 **5 个导入模块**：

| 模块名 | 核心接口 | 签名 | 用途 |
| :---- | :---- | :---- | :---- |
| sys\_ui | create\_rect / create\_label / create\_button / create\_arc | 如 (iiiii\$)i | 创建 LVGL 基础控件，返回整型句柄 ID |
|  | set\_text / set\_pos / set\_size / set\_color / set\_value | 如 (iii) | 修改属性（支持传入可选 anim\_ms 走 lv\_anim） |
|  | on\_click(id, cb\_id) | (ii) | 绑定事件，回调时通过整型 cb\_id 分发回 Wasm |
| sys\_gfx | canvas\_init(w, h) | (ii)i | 初始化居中 RGB565 lv\_canvas（466×466 放 PSRAM） |
|  | canvas\_fade(alpha) | (i) | 全画布快速衰减变暗（制造拖尾/余晖） |
|  | render\_particles(buf, byte\_len) | (\*\~) | **批量传入粒子数组**，C 端直写 RGB565 并标记脏区刷新 |
| sys\_router | push(page\_id, param) / pop() / replace(page\_id, param) | (ii) / () | 配合容器页面栈做多页面切换（栈空自动退出 App） |
| sys\_timer | set\_timeout(cb\_id, ms) / set\_interval(cb\_id, ms) / clear(tid) | (ii)i | 底层映射 lv\_timer，切页/退出时按页面自动清理 |
| sys\_sys | exit() / get\_time\_ms() / get\_touch(out\_xy) / storage\_get/set | 视接口而定 | 系统退出、时间戳、实时触控坐标（用于吸引/排斥粒子）、独立 KV 存储 |

## **5\. 生命周期与双向调用协议**

由于 Wasm 模块不能直接把函数指针闭包传给 C，容器约定每个 .wasm 小程序导出（Export）以下标准入口函数：

```c
// App 级生命周期（必填）
void app_on_launch(void);
void app_on_destroy(void);

// Page 级生命周期（多页面应用实现）
void page_on_load(int32_t page_id, int32_t param);
void page_on_show(int32_t page_id);
void page_on_hide(int32_t page_id);
void page_on_unload(int32_t page_id);

// 事件与帧回调分发（按需导出）
void on_ui_event(int32_t cb_id, int32_t event_type);
void on_tick(uint32_t dt_ms);      // 若 manifest.tickMs > 0，按帧率触发（如更新粒子）
void on_touch(int32_t x, int32_t y, int32_t pressed);
```

### **宿主执行与回收流程**

1. **启动**：读取 manifest.json → 加载 app.wasm → wasm\_runtime\_instantiate（分配指定页数的线性内存）→ 查找上述导出函数缓存句柄 → 调用 app\_on\_launch() → 压入首页并触发 page\_on\_load / page\_on\_show。  
2. **切页**：sys\_router.push(page\_id, param) → 当前页 page\_on\_hide → 切换/创建对应 LVGL root 容器 → 新页 page\_on\_load / page\_on\_show。  
3. **退出回收（零泄漏）**：  
   * 停止 tick 定时器与全部 lv\_timer；  
   * 触发 app\_on\_destroy()（若未 Trap）；  
   * 删除该 App 创建的 LVGL 控件树和 lv\_canvas；  
   * 调用 wasm\_runtime\_deinstantiate \+ wasm\_runtime\_unload（整块线性内存一次性归还 PSRAM），切回 Launcher。

## **6\. MVP 分阶段实施路线**

| 阶段 | 目标 | 核心交付 | 验收标准 |
| :---- | :---- | :---- | :---- |
| **M1** | **跑通 WAMR \+ 粒子画布** | 裁剪 WAMR 编进 T5-E1 固件；实现 sys\_gfx（canvas\_fade \+ render\_particles）和 on\_tick / on\_touch | 从数组/Flash 加载一个 .wasm，在 466×466 圆屏跑起 **300–500 个带拖尾粒子**，触控互动流畅 |
| **M2** | **补齐 UI、页面栈与桌面** | 实现 sys\_ui（句柄表）、sys\_router（push/pop）、Launcher 应用列表和 LittleFS /apps/ 扫描 | 能同时装入「粒子星云」和「1024 / 微生态瓶」两个 .wasm 小程序，来回切换退出 20 次不崩不漏内存 |
| **M3** | **打通打包与无线安装** | 电脑端 wasi-sdk \+ pack\_app.py 打包脚本、BLE GATT 分包收发协议与 CRC32 校验 | 不重新烧录固件，通过 BLE 把编译好的 .tapp 包发到设备上安装并运行 |
| **M4** | **双机互传与体验打磨** | 支持两台 T5-E1 通过 BLE 边读 LittleFS 边流式组包互传；按需评估开启 WAMR\_BUILD\_FAST\_INTERP=1 | 完成两台设备之间无线互传并直接启动对方的粒子/生态瓶小程序 |

