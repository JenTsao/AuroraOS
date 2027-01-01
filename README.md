<div align="center">

<br>

<pre>
        ___                  ___  ____   ____
       /   |  ________  ____/  _/ / __ \ / __ \__
      / /| | / ___/ _ \/ __// /  / /_/ // / / /
     / ___ |/ /  /  __/ /__/ /  / _, _// /_/ /
    /_/  |_/_/   \___/\___/___//_/ |_| \____/____/
</pre>

# AuroraOS

**万物互联智能 AIOS —— 面向全场景智能终端的 AI 驱动微内核操作系统**

> ARM Cortex-M0+/M3/M4F/M7 · RISC-V RV32IMAC · ARMv8-A AArch64 (实验性) · lwIP 2.1.3 · Lua 5.4.6 / QuickJS ES2023 · MPU/PMP/MMU 隔离 · 分布式软总线 · February AI (本地意图 + 外接 LLM / 高权限 Agent)

<p>
  <img src="https://img.shields.io/badge/Platform-Cortex--M0%2B%20%7C%20M3%20%7C%20M4F%20%7C%20M7%20%7C%20RV32%20%7C%20AArch64-brightgreen.svg" alt="Platform">
  <img src="https://img.shields.io/badge/Kernel-July%20v0.2.0-blue.svg" alt="Kernel">
  <img src="https://img.shields.io/badge/Network-lwIP%202.1.3%20%7C%20NimBLE-orange.svg" alt="Network">
  <img src="https://img.shields.io/badge/Storage-LittleFS%20%2B%20PhotonCache-purple.svg" alt="Storage">
  <img src="https://img.shields.io/badge/Script-Lua%205.4.6%20%7C%20QuickJS%20ES2023-yellow.svg" alt="Script">
  <img src="https://img.shields.io/badge/AI-February%20%7C%20LLM%20%2B%20Agent-blueviolet.svg" alt="AI">
  <img src="https://img.shields.io/badge/Tests-1046%20CTest-brightgreen.svg" alt="Tests">
  <img src="https://img.shields.io/badge/CI-33%20Jobs%20%2F%205%20Workflows-green.svg" alt="CI">
  <img src="https://img.shields.io/badge/License-CAOSL%20v2.0-blue.svg" alt="License">
  <img src="https://img.shields.io/badge/Stage-Alpha%20Prototype-lightgrey.svg" alt="Stage">
</p>

</div>

---

> [!IMPORTANT]
> **项目阶段与状态说明（研究 / 工程原型 · Alpha 后期，非生产可用）**
>
> AuroraOS 于 2026-11-21 因战略调整暂停常规演进并沉淀了 [项目完成度评估](DOCS/项目完成度评估.md)，此后仅按需进行专项特性补充与维护（如 2026-12-19 新增 February 外接大模型 API / 高权限系统 Agent 与 NimBLE NPL 原子操作适配）。
>
> **验证边界提醒**：当前所有自动化运行验证均基于 **Host 主机测试** 与 **QEMU 仿真**；真实硬件目标（小米手环 8 / Nucleo-L031K6）仅完成编译与体积预算门禁，尚未进行真机在环（HIL）验证，且默认开发构建包含 `CONFIG_OTA_DEV_MODE=1` 等开发开关。**请勿将当前版本直接用于生产环境。**

---

<details open>
<summary><b>📑 目录</b></summary>

- [项目简介](#项目简介)
- [功能特性](#功能特性)
- [目录结构](#目录结构)
- [功能状态](#功能状态)
- [快速开始](#快速开始)
- [核心架构](#核心架构)
- [AI 运行时 (February)](#-ai-运行时-february)
- [显示驱动 (Display)](#-显示驱动-display)
- [局域网隐身伪装 (Stealth Identity)](#-局域网隐身伪装-stealth-identity)
- [BLE 广播隐身伪装 (BleStealth)](#-ble-广播隐身伪装-blestealth)
- [射频频谱感知 (Spectrum Sensing)](#-射频频谱感知-spectrum-sensing)
- [GUIX 图形框架 (GUIX Engine)](#-guix-图形框架-guix-engine)
- [开发路线图](#-开发路线图)
- [发展时间线](#-发展时间线)
- [许可证](#-许可证)

</details>

---

## 项目简介

AuroraOS 是一个面向资源受限嵌入式终端的研究/开发型 AIOS 平台，其底层微内核定名为 **July**（July Kernel `v0.2.0`）。项目在精简的代码体积内实现了 O(1) 优先级抢占调度、seL4 风格 Capability 与同步 IPC、MPU/PMP/MMU 内存保护、完整 lwIP TCP/IP 协议栈与 BLE/NimBLE 桥接、Lua 5.4.6 / QuickJS ES2023 双脚本小程序引擎、帧感知渲染与可穿戴 UI 框架、分布式软总线，以及 **February 混合 AI 运行时（确定性端侧规则优先 + 可选外接 OpenAI 兼容大模型 API 与能力门控高权限系统 Agent）**。

在架构组织上，内核核心仅保留需特权或直接访问硬件的能力，文件系统、网络、防火墙、通知、BLE 与 AI 运行时均外置于内核之上并以服务化接口解耦（当前服务已在接口与源码层解耦，部分服务按板级接入固件构建，独立地址空间进程化隔离与内置应用全面降权仍在演进中，详见 [项目完成度评估](DOCS/项目完成度评估.md)）。

| 指标 | 说明 |
|------|------|
| 内核版本 | July Kernel `0.2.0`（见 [config/config.h](config/config.h)） |
| 目标架构 | ARM Cortex-M0+ / M3 / M4 / M4F / M7 (Thumb-2 / ARMv7E-M)、RISC-V 32 (RV32IMAC)、ARMv8-A AArch64（实验性） |
| 支持板级（8 个） | TI `lm3s6965-qb` (Cortex-M3, QEMU 主仿真平台)、`qemu_rv32_virt` (RV32IMAC, QEMU + virtio)、`qemu_mps2_an500` (Cortex-M7 + FPv5-SP, QEMU + 大内存 AI/Agent 平台)、`qemu_mps2_an385` (Cortex-M3, CMSDK UART + 4MB SRAM, 默认 Lua VM)、`qemu_mps2_an386` (Cortex-M4 软浮点整数/DSP, CMSDK UART；QEMU cortex-m4 无 VFP)、ST `nucleo_l031k6` (Cortex-M0+, 编译/体积门禁，待真机 HIL)、小米手环 8 `miband8` (Apollo3 M4F, 编译/体积门禁，待真机 HIL)、`qemu_aarch64_virt` (ARMv8-A, 实验性) |
| 构建系统 | CMake (`>= 3.20`, 严格 ISO C++17) + Kconfig（configure 阶段自动生成至构建目录，支持 `AURORA_KCONFIG_OVERLAY`） |
| 主机测试 | 1045 个 GoogleTest 单元/集成/压力/安全负向测试 + `SdkContractSync` = **1046 项 CTest** |
| CI/CD | GitHub Actions — **5 个工作流共 35 个 Job**（`build.yml` 27 + `driver_htl.yml` 5 + `codeql.yml` 1 + `fuzz-nightly.yml` 1 + `perf.yml` 1；QEMU 串口断言内置于 6 个 QEMU 构建 Job，其中 AArch64 为 bootstrap 非阻塞观察项，HIL 均为 QEMU 仿真验证） |
| 开发语言 | C++17（内核 / 子系统 / UI / AI）+ C（驱动 / lwIP / Lua / QuickJS / NimBLE / LittleFS）+ ARM / RISC-V / AArch64 Assembly |
| 第三方依赖 | lwIP 2.1.3 · Lua 5.4.6 · LittleFS 2.11.3 (git submodule) · QuickJS 2024-01-13 · Apache NimBLE (git submodule + `3rdparty/nimble_port`) · ed25519 · GoogleTest v1.17.0（仅 host 测试，FetchContent 引入） |

### 文档导航

| 文档 | 内容说明 |
|------|----------|
| [ARCHITECTURE.md](ARCHITECTURE.md) | 系统分层架构与核心机制概览 |
| [AGENTS.md](AGENTS.md) | 工程契约、依赖方向约束、内核开发与评审规范 |
| [DOCS/getting-started/README.md](DOCS/getting-started/README.md) | 入门环境与上手指南 |
| [DOCS/architecture/README.md](DOCS/architecture/README.md) | 架构设计细节说明 |
| [DOCS/porting/README.md](DOCS/porting/README.md) / [hardware.md](DOCS/porting/hardware.md) | 架构移植说明与已适配外设硬件指南 |
| [DOCS/security/README.md](DOCS/security/README.md) | 安全架构与能力隔离说明 |
| [DOCS/tutorials/README.md](DOCS/tutorials/README.md) | 开发教程 |
| [DOCS/项目完成度评估.md](DOCS/项目完成度评估.md) | 2026-11-21 三维交叉核查完成度评估、验证边界与主要缺口 |
| [CONTRIBUTING.md](CONTRIBUTING.md) / [SECURITY.md](SECURITY.md) / [KNOWN_ISSUES.md](DOCS/KNOWN_ISSUES.md) | 贡献流程（含缺陷 ID 引用规范）、安全漏洞上报策略与已知问题台账（`KI-xxx`） |

### 设计参考

参考了以下操作系统的公开文档与源码，具体实现均为独立编写：

| 项目 | 参考内容 |
|------|----------|
| **NuttX** | POSIX 兼容层、ProcFS 设计 |
| **FreeRTOS** | TaskNotify、tickless 思路 |
| **Zephyr** | Kconfig、传感器框架接口 |
| **seL4** | Capability 模型、IPC 端点 |
| **Linux** | VFS 设计 |
| **HarmonyOS** | 分布式软总线 |
| **vivo BlueOS** | 帧感知调度、光子缓存、超级渲染树 |
| **watchOS** | 表盘 Complication、应用生命周期 |

---

## 功能特性

AuroraOS 以「小而全、可裁剪、能力隔离、端云协同智能」的嵌入式微内核原型为目标，核心特性包括：

- 🧠 **确定性微内核 (July Kernel)**：$O(1)$ 32 级优先级抢占调度（单指令硬件 CLZ 检索，含 ISR-DPC / Audio / Sensor / Net-RX 可穿戴细分层级） + Cortex-M4F/M7 硬件 FPU 惰性保存（Lazy Stacking） + BASEPRI 选择性中断掩蔽 + 动态自适应 VSync 帧感知调度 (`FrameSchedulerV2`)。
- 🔐 **能力安全模型**：seL4 风格 CSpace 能力空间（16 槽位 `uint16_t` 硬件位图与 CTZ $O(1)$ 空闲分配）、优先级有序 IPC Endpoint 与同步调用 PIP 优先级继承、系统调用特权与指针隔离 (`SyscallValidator`)、审计引擎 (`AuditEngine`) 与 Ed25519 安全启动。
- 🛡️ **多架构内存隔离**：Cortex-M0+/M3/M4F/M7 下 Flash 只读与 8×512B MPU 子区域禁用（SRD）硬件栈哨兵；RISC-V RV32 PMP 区域配置；ARMv8-A AArch64 4 级 4KB 页表 MMU 与任务虚拟地址空间（实验性）。
- ⚡ **实时内存管理**：内核全量采用 TLSF（Two-Level Segregated Fit）$O(1)$ 分配器（384 分箱） + FastRAM 8 字节对齐加速（TCB/VNode 适配 DTCM/CCMRAM）；脚本引擎拥有各自私有隔离堆（`LuaHeap` / `JsHeap`），防止 GC 碎片污染内核堆。
- 📱 **现代化可穿戴 UI 体系**：8 向转场动画页面栈 (`ScreenNavigator`) + 定点缓动平滑减速 + 边缘滑动返回与生命周期；汇顶 GT316 电容触控驱动 + 手势识别器 + ViewGroup 级事件拦截；完备控件库（`SwitchView`/`ScrollView`/`ImageView`/`DialogView`/`TextView`/圆角控件）、RGB565 定点高斯模糊与跨带毛玻璃背板，以及 UTF-8 / 4bpp 抗锯齿中文点阵字体管线（支持 Flash `FontDef` 与 LittleFS `.afont` 按需二分查表）。
- 🌐 **分层网络栈与分布式软总线**：基于可插拔 `LinkLayer` 与 L4 `ProtocolRegistry` 构建，整合 lwIP 2.1.3、防火墙、包捕获 (`/dev/pcap0`)、网络扫描器、NIDS/HIDS/自动响应与分布式软总线（HMAC-SHA256 挑战应答 + 防重放 + 能力白名单 + 限速）。
- 📡 **BLE 协议栈与安全防御矩阵**：板级 UART 中断喂数驱动 H4 状态机，`NimbleBridge` 与 `3rdparty/nimble_port`（含 NimBLE >= 1.11 NPL 原子接口）打通 Apache NimBLE Host 桥接；深度解析 ACL (ATT/SMP) 与 Event，联动 `BleStealth`、`BleIDS`、`BleMitmDetector` 与 `GattAuditor`。
- 🥷 **双层隐身伪装**：局域网 (`StealthIdentity`：MAC OUI + DHCP Hostname + Option 55 指纹) 与 BLE (`BleStealth`：非可发现 GAP Flags + Apple iBeacon) 双层身份伪装，编译期 Kconfig 预设可选。
- 📜 **双脚本小程序引擎**：Lua 5.4.6（32KB `LuaHeap`）与 QuickJS ES2023（独立 `JsHeap` + 指令预算中断 + 连续故障熔断器）双引擎隔离运行（默认在 `miband8` 启用，其他板可通过 Kconfig 覆盖开启），向第三方小程序与动态表盘开放传感器及 `aurora.ui.*` 声明式控件树 API。
- 🤖 **混合嵌入式 AI 运行时 (February)**：零堆分配、固定容量的端侧意图引擎（EventBus / 规则表 / 固定深度 Planner / Persona / 三层记忆 / `0xFB02` HMAC 鉴权 SoftBus），并支持按需经 Kconfig 开启**外接 OpenAI 兼容大模型 API**（lwIP HTTP/1.1 + UART/BLE CRC32 帧代理 + `scripts/llm_proxy.py` 本地 TLS 代理）与**能力门控高权限系统 Agent**（16 个系统工具、`AgentCap` + `CSpace` 双重校验、高危二段确认与 `AuditEngine` 审计闭环）。
- 💾 **掉电安全存储**：VFS（VNode 多态 + 跨信任域能力校验）+ RamFS + ProcFS + LittleFS + PhotonCache LRU 页缓存（脏页延迟写与重试），8KB RAM 的 M0+ 目标自动裁剪。
- 📡 **射频频谱感知**：`drivers/rf/` 提供频谱传感器抽象（Q8 定点功率）、异常信号检测（噪声底 EMA + 四类异常）、五类物理层干扰识别与 `/proc/rf_spectrum` 守护任务，全定点零堆分配，联动 `SecurityMonitor`。

---

## 目录结构

```
AuroraOS/
├── apps/                 # 应用层 (aurorash Shell[含 ai/agent], Lua/QuickJS 小程序引擎, ELF 加载器, 网络应用, MiBand 8 表盘, 闹钟领域逻辑 apps/clock/)
├── kernel/               # July 微内核核心 (调度器, TLSF 内存/MMU, 同步原语, ProcessTimer, IPC, CSpace, MPU, 信号, 审计, 看门狗)
├── boot/                 # 启动与早期硬件初始化 (Reset_Handler, PendSV, SVC, SysTick, 早期 UART)
├── bootloader/           # 安全启动 (Ed25519 验签 + OTA A/B 双分区，lm3s6965 目标构建 bootloader.elf)
├── hal/                  # 平台无关硬件抽象接口 (I2C/I2C 总线串行化, SPI, GPIO, Camera, SecureStorage)
├── arch/                 # 架构抽象层 (ARM Cortex-M0+/M3/M4/M4F/M7[含 cm_common], ARMv8-A AArch64[MMU/GIC], RISC-V RV32IMAC)
├── boards/               # 板级支持包 (ti/lm3s6965-qb, st/nucleo-l031k6, xiaomi/miband8, qemu/rv32_virt, qemu/mps2-an500, qemu/mps2-an385, qemu/mps2-an386, qemu/aarch64_virt)
├── drivers/              # 驱动层 (display[帧缓冲/bitmap_font/Renderer2D/SSD1306/ST7789/OLED-Mock], input[GT316/Button/Gesture], sensor[BHI260AP/PPG], rtc[DS3231], rf[频谱感知], gpu[SoftGPU/高斯模糊], virtio[mmio/blk/gpu], camera, usb, storage, watchdog, power)
├── vfs/                  # 虚拟文件系统 (VNode, RamFS, ProcFS, LittleFS, PhotonCache, UART SoftBus)
├── net/                  # 网络子系统 (LinkLayer, ProtocolRegistry, 防火墙, 包捕获, 扫描器, BLE HCI/NimBLE/安全, 分布式软总线, Stealth, WirelessIDS, virtio-net)
├── security/             # 安全子系统 (NIDS security/ids/, HIDS security/hids/, 自动响应 security/response/)
├── ui/                   # 可穿戴 UI 框架 (ScreenNavigator, View, Complication, Widgets[UTF-8/4bpp TextView], VfsFontReader, OverlayRootView, 条带模糊与毛玻璃背板)
├── adapter/net/          # lwIP OSAL 适配层 (Mutex/Sem/Mbox/Thread 映射, ethernetif, DHCP Option 55)
├── syscall/              # SVC / ECALL 系统调用 ABI 定义
├── services/             # 服务层 (vfs/firewall/net/notification/ble 接入对应板级固件；sensor/power/display/service_manager 参与 host 测试)
├── runtime/              # 应用运行时 (app_base, aurora_runtime, app_sandbox)
├── sdk/                  # 应用开发 SDK (syscall ABI, 运行时 API, 微服务客户端, CMake 集成, App 模板, package_sdk.py)
├── metrics/              # 性能度量 (DWT 周期计数器, 延迟记录器, 功耗分析)
├── utils/                # 通用工具 (HMAC-SHA256, JSON 解析器)
├── ai/                   # AI 运行时 (February：EventBus/Intent/Planner/Persona/三层记忆/SoftBus + 可选外接 LLM API 与高权限系统 Agent；含遗留 intent_engine.hpp)
├── experimental/         # 实验性研究代码 (GUIX, NFC, 虚拟相机/SoftGPU 设备, WiFi 驱动；稳定代码对 experimental/ 零引用)
├── config/               # 构建配置 (kconfig.cmake, 工具链, 链接脚本, 分区表, size_budget.json, presets/, warning_baseline/)
├── scripts/              # 自动化脚本 (genconfig.py, qemu_log_check.py, check_arch_layers.py, size_budget.py, warning_gate.py, gen_font.py, llm_proxy.py, hil/htl runner)
├── tests/                # 验证套件 (1033 个 GoogleTest + SdkContractSync = 1034 项 CTest, 微基准 tests/bench/, LibFuzzer 靶子)
├── 3rdparty/             # 第三方依赖 (lwIP, Lua, LittleFS, QuickJS, NimBLE, ed25519；nimble_port 为本地适配层)
├── DOCS/                 # 架构/移植/硬件/安全/教程文档与项目完成度评估
├── .github/workflows/    # GitHub Actions CI 配置 (5 个工作流，35 个 Job)
├── ARCHITECTURE.md       # 架构说明
├── AGENTS.md             # AI 编程与架构工程契约
├── Kconfig               # 根 Kconfig 配置定义（source "ai/february/Kconfig"）
├── CMakeLists.txt        # 根 CMake 构建脚本
├── Dockerfile            # Docker 构建环境
└── LICENSE               # CAOSL v2.0 许可证
```

### 目录详解

| 目录 | 层级 | 核心职责 | 关键内容 / 稳定度 |
|------|------|----------|-------------------|
| `apps/` | 应用层 | 应用入口与宿主运行时 | `aurorash` Shell（含 `ai`/`agent`/`disktest`/`gputest`/`display`）、Lua/QuickJS 小程序引擎与声明式 UI 绑定、ELF 加载器、网络应用 (`net_app`)、MiBand 8 表盘与宿主、闹钟领域逻辑 (`apps/clock/`)、`kernel_main` 启动链 |
| `kernel/` | 内核核心 | July 微内核本体（仅含特权功能） | 调度器、等待队列、帧感知调度、TLSF 内存/MMU、同步原语、ProcessTimer、IPC Endpoint、CSpace 能力、MPU、审计、安全监控、看门狗；高敏感，改动需额外评审 |
| `boot/` | 架构启动 | 上电引导与异常向量入口 | `Reset_Handler`、PendSV/SVC/SysTick 处理、早期 UART；与 `arch/` 紧密配合 |
| `bootloader/` | 安全启动 | 固件验签与 OTA | Ed25519 验签 + A/B 双分区断电安全；当前仅 `lm3s6965-qb` 构建 `bootloader.elf`（开发配置默认 `CONFIG_OTA_DEV_MODE=1`） |
| `hal/` | 硬件抽象 | 平台无关外设接口 | `i2c_hal.hpp` / `i2c_bus.hpp`（串行化总线锁）、`spi_hal.hpp`、`gpio_hal.hpp`、`camera_hal.hpp`、`secure_storage_hal.hpp` + fail-closed 弱符号桩 |
| `arch/` | 架构抽象 | 多架构汇编与寄存器适配 | Cortex-M0+/M3/M4/M4F/M7（M3/M4/M7 共用 `arch/arm/cortex-m/common/arch_cm_common.hpp`）、ARMv8-A AArch64（4 级 MMU + GIC，实验性）、RISC-V RV32IMAC（含 PMP） |
| `boards/` | 板级支持 | 具体硬件与 QEMU 目标绑定 | `ti/lm3s6965-qb`、`st/nucleo-l031k6`、`xiaomi/miband8`、`qemu/rv32_virt`、`qemu/mps2-an500`、`qemu/mps2-an385`、`qemu/mps2-an386`、`qemu/aarch64_virt`；含 `board.cmake`、`board.h/.cpp` 与 `get_*_hal()` 工厂 |
| `drivers/` | 驱动层 | 硬件外设驱动 | 显示（帧缓冲/`bitmap_font.hpp` 1bpp/4bpp 与 `.afont`/Renderer2D/SSD1306/ST7789/OLED-Mock）、输入（GT316/Button/Gesture）、传感器（心率/BHI260AP/健康算法）、时钟（DS3231 RTC）、射频（频谱感知 `drivers/rf/`）、GPU（软 GPU `drivers/gpu/soft_gpu.cpp` + RGB565 高斯模糊）、virtio（`drivers/virtio/` modern v2 + split virtqueue，仅 QEMU virt 板）、camera（host 测试）、存储、USB、看门狗、电源 |
| `vfs/` | 子系统 | 虚拟文件系统 | VNode 多态抽象、RamFS、ProcFS、LittleFS + PhotonCache LRU 页缓存、UART SoftBus；路径遍历防护，8KB M0+ 自动裁剪 |
| `net/` | 子系统 | 网络协议栈、互联与安全 | `LinkLayer` + L4 `ProtocolRegistry`、lwIP 2.1.3、防火墙、包捕获、扫描器、分布式软总线（HMAC-SHA256 + 防重放）、BLE HCI/NimBLE/安全矩阵、Stealth/BleStealth、WirelessIDS（部分 🚧）、`virtio_net` |
| `security/` | 安全子系统 | 入侵检测与自动响应 | NIDS（`security/ids/`，lm3s 固件 + host）、HIDS（`security/hids/`，非 M0+/MiBand 固件 + host）、自动响应（`security/response/`，有网络+VFS 且非 M0+/MiBand 固件 + host） |
| `ui/` | 框架 | 可穿戴 UI 框架 | `ScreenNavigator` 页面栈、View、Complication 表盘引擎、现代控件（`TextView` 支持 UTF-8/4bpp 中英混排）、`VfsFontReader`、`OverlayRootView`、`blur_ops.hpp` 条带模糊与 `BlurredBackdropView` 跨带毛玻璃背板 |
| `adapter/net/` | 适配层 | lwIP OSAL 映射 | 将 lwIP 的 Mutex/Sem/Mbox/Thread 映射到内核原语，提供 `ethernetif` 与 DHCP Option 55 伪装注入 |
| `syscall/` | 边界 | 系统调用 ABI 定义 | SVC (ARM) / ECALL (RISC-V) 调用号与参数约定；用户态进入内核的唯一契约 |
| `services/` | 服务层 | 模块化系统服务 | `vfs`/`firewall`/`net`(virt)/`notification`(miband)/`ble`(miband) 接入对应板级固件；`sensor`/`power`/`display`/`service_manager` 参与 host 测试 |
| `runtime/` | 运行时 | 应用运行支撑 | `app_base`、`aurora_runtime`、`app_sandbox` 沙盒；提供应用生命周期与安全边界 |
| `sdk/` | 交付 | 应用开发 SDK | syscall ABI、运行时 API、微服务客户端与 `service_registry`、`cmake/aurora_sdk.cmake` + `template/` App 模板；由 `sdk/scripts/package_sdk.py` 生成并经 `SdkContractSync` 校验 |
| `metrics/` | 度量 | 运行时指标 | DWT 周期计数器、延迟记录器、功耗分析；供 `benchmark_runner.py` 采集 |
| `utils/` | 工具 | 通用算法 | HMAC-SHA256、JSON 解析器；内核与 host 均可复用 |
| `ai/` | AI 运行时 | February 嵌入式 AI 与 Agent | `ai/february/`（EventBus/Intent/Planner/Persona/三层记忆/SoftBus/`firmware_bridge.hpp` + 可选外接 LLM API `llm_*.hpp` 与高权限系统 Agent `agent_*.hpp`）与遗留 `ai/intent_engine.hpp`；header-only、零堆分配、Kconfig 同源裁剪 |
| `experimental/` | 实验性 | 探索性研究代码 | GUIX、NFC、虚拟相机/SoftGPU 设备、WiFi 驱动；`NotificationCenter` 与 `BleManager` 已毕业迁入 `services/`，**稳定代码对 `experimental/` 零引用**（`check_arch_layers.py` 门禁保障） |
| `config/` | 构建配置 | Kconfig/工具链/预算/基线 | `kconfig.cmake`、各架构工具链与链接脚本、分区表、`size_budget.json`、4 份 `presets/*.config`、编译器告警基线 `warning_baseline/`；生成产物输出至构建目录，不入 git |
| `scripts/` | 工具脚本 | 构建、门禁与代理脚本 | `genconfig.py`、`qemu_log_check.py`、`check_arch_layers.py`、`size_budget.py`、`warning_gate.py`、`verify_boot_image.py`、`gen_font.py`、`llm_proxy.py`、`hil_runner.py`、`driver_htl_runner.py`、`benchmark_runner.py` |
| `tests/` | 测试 | 宿主机验证与基准 | 1033 个 GoogleTest 单元/集成/压力/安全测试 + `SdkContractSync`（ctest 共 **1034** 项）、微基准 `tests/bench/`、LibFuzzer 靶子 `tests/fuzzing/` |
| `3rdparty/` | 第三方依赖 | 外部库与本地端口 | lwIP 2.1.3、Lua 5.4.6、LittleFS 2.11.3 (submodule)、QuickJS 2024-01-13、Apache NimBLE (submodule)、ed25519；`nimble_port/` 为本地 NimBLE 适配层（含 NPL 原子接口）；vendor 源码不手工修改 |

---

## 功能状态

图例：<code>✅ 已完成</code>（代码完整且通过自动化测试/QEMU 门禁） &nbsp;·&nbsp; <code>🚧 进行中</code>（部分接线、仅 Host/实验路径或待真机/硬件验证） &nbsp;·&nbsp; <code>❌ 未实现</code>

> 验证级别说明：下表标注中，`Host` 表示主机单元测试验证，`QEMU` 表示 QEMU 串口断言/板上自检验证，`待真机 HIL` 表示已通过交叉编译但尚未在物理开发板/手表上实测。

| 子系统 | 功能 | 状态 | 说明 |
|--------|------|:----:|------|
| 内核调度 | O(1) 32 级优先级抢占调度器 (含 ISR-DPC/Audio/Sensor/Net-RX) | ✅ | 就绪位图 + 单指令硬件 CLZ 检索，侵入式循环链表 O(1) 调度，严格 Ready 状态校验、临界区原子 `sleep_ms`/调度与防伪唤醒（Host + QEMU） |
| 内核调度 | 帧感知调度 FrameSchedulerV2 (自适应 VSync) | ✅ | 真实 VSync 周期实时测量 + EMA 平滑，动态预测 expected_idle_ticks，INVALID_TASK_ID 哨兵防冲突（Host + 固件） |
| 内核调度 | Cortex-M4F/M7 FPU 惰性保存 (Lazy Stacking) | ✅ | SCB_FPCCR ASPEN/LSPEN 硬件惰性压栈，PendSV 检查 EXC_RETURN bit 4，减少上下文切换开销（M7 已过 QEMU 断言；M4F 编译通过） |
| 同步原语 | BASEPRI 中断选择性掩蔽 (Cortex-M3/M4F/M7) | ✅ | 仅掩蔽优先级数值大于等于 `0x50U` 的受控中断，高优先级实时中断零抖动直达 |
| 同步原语 | Mutex (PIP + IPCP + 死锁检测) | ✅ | 传递性优先级继承、立即优先级天花板协议 (IPCP)、跨任务等待图闭环死锁检测 (`EDEADLK`)、递归加锁、超时与 RAII `UniqueLock`（Host + TSAN + QEMU） |
| 同步原语 | Semaphore (零堆分配池 + 定时唤醒) | ✅ | 基于 `IrqGuard` 的计数信号量，支持超时等待与调度器休眠唤醒；POSIX `sem_*` 采用静态内存池 (`s_posix_sem_pool[16]`) 杜绝动态分配 |
| 同步原语 | MessageQueue SPSC / WaitQueue / TaskNotify / Signal | ✅ | 无锁 SPSC 环形队列、统一 FIFO/优先级 `WaitQueue`、32 位零开销通知、POSIX `signal/kill/raise` 与开中断安全信号分发 |
| 定时器 | 进程级/任务级内核定时器 ProcessTimer | ✅ | 零堆分配静态管理，支持相对/绝对、单次/周期 (零漂移) 定时，支持 POSIX 信号/IPC/事件唤醒，与 SysTick 和 Tickless 协同，任务退出自动回收 |
| 内存管理 | TLSF 实时内核堆分配器 KernelHeap | ✅ | $O(1)$ 分配与释放，384 个独立分箱，物理双向边界标记即时合并，精确内存记账，全堆物理链表完整性校验 |
| 内存管理 | FastRAM 8 字节对齐与高速 RAM 优化 | ✅ | `memory_attributes.hpp` 强制 TCB/VNode 8 字节对齐，适配 Cortex-M LDRD/STRD 与 DTCM/CCMRAM |
| 内存管理 | MemoryPool (O(1) 固定块分配器) | ✅ | 空闲链表，边界检查，双重释放检测 |
| 内存保护 | MPU Sub-Region Disable (SRD) 硬件栈哨兵 | ✅ | 4KB 区域切分 8×512B 子区域，禁用 subregion 0 实现零内存浪费的硬件栈溢出防御；RISC-V 侧具 PMP 区域配置 |
| 内存保护 | 进程级隔离 (`ProcessManager` / `ProcessDomain`) | ✅ | 独立进程控制块、`spawn_user_process` 统一启动原语、4 区域 MPU/PMP 硬件保护域（slots 4..7，W^X 与 CRC32 防篡改，切任务自动禁用旧槽位）、MMU 同进程共享/跨进程隔离 `VirtualAddressSpace`、`SyscallValidator` 跨进程指针与代码指针校验、`SYS_GETPID`/`SYS_PROC_EXIT`/用户态信号跳板 `SYS_SIGRETURN`、硬件 Fault 进程级级联终止与板上 `process_isolation_domain` 自检（Host + QEMU） |
| 内存保护 | AArch64 MMU + VAS | 🚧 | 4 级 4KB 页表管理 (`arch/arm/cortex-a/mmu/mmu_manager.cpp`)、PTE 位域与 MAIR 配置、虚实转换、权限修改与递归回收；Host 测试通过，QEMU AArch64 目标处于实验性 bootstrap 观察期 |
| 存储 | VFS (VNode 多态) + RamFS + ProcFS | ✅ | open/read/write/close/lseek/ioctl 完整接口，路径遍历防护，caller 能力校验（跨信任域 IPC fail-closed、内核旁路、Device 能力 rights 匹配、撤销即时生效），8KB M0+ 自适应缩容 |
| 存储 | LittleFS + PhotonCache (LRU 页缓存) | ✅ | 掉电安全日志式文件系统（inline `lfs_file_config` 缓存 + mount generation 守卫），8 槽 LRU 缓存，脏页延迟写，3 次重试（Host + 非 M0+ 固件；掉电未真机 HIL） |
| 存储 | SoftBus (UART RPC 总线) | ✅ | 有 `.cpp` 实现，非 M0+ 目标编入固件，带凭证验证与帧解析边界加固 |
| 网络 | 可插拔链路层 LinkLayer 与 L4 ProtocolRegistry | ✅ | `net/link_layer.hpp` 抽象 L2 网卡 (`NetDevice`)、旁路嗅探 (`ILinkTap`)、准入过滤 (`ILinkFilter`) 与 L2 协议分发；`net/protocol_registry.hpp` 提供零堆 L4 协议解复用注册表 |
| 网络 | lwIP 2.1.3 全栈 (IPv4/TCP/UDP/ICMP/ARP/DHCP) | ✅ | Socket + Netconn 双 API，`LWIP_TCPIP_CORE_LOCKING` 核心锁（QEMU lm3s / rv32 实测） |
| 网络 | 以太网驱动 (StellarisEth, LM3S6965) | ✅ | 独立 RX/TX 互斥锁，4 字节对齐 memcpy，异常包 FIFO 排空（QEMU lm3s 实测） |
| 网络 | 防火墙 FirewallEngine | ✅ | 规则匹配 (IP+Port) + 流量整形 (抗 DDoS) + Shell 命令 + Lua 绑定（Host + 固件） |
| 网络 | 数据包捕获 PacketCapture | ✅ | `/dev/pcap0` 字符设备，BPF 风格过滤器，Wireshark `.pcap` 格式（仅 lm3s 固件 + Host） |
| 网络 | 网络扫描 NetworkScanner | ✅ | 端口/主机/服务/漏洞 4 模块，TaskNotify Worker 池，Lua `aurora.scan.*` 绑定（仅 lm3s 固件 + Host） |
| 网络 | 分布式软总线 DistributedSoftBus | ✅ | HMAC-SHA256 挑战应答 + 防重放 + 能力白名单 + LRU 路由表 + DDoS 限速；含 `0xFB02` AI 意图帧 HMAC 鉴权与防重放（Host + 单机固件，待多设备联调） |
| 安全 | Secure Storage HAL (密钥供应) | ✅ | `hal/secure_storage_hal.hpp` 抽象 + `secure_storage_stub.cpp` 弱符号 fail-closed；miband8 从 customer OTP 读取每设备唯一 SoftBus 密钥（QEMU/Nucleo 开发构建含 `DEBUG_BYPASS_SOFTBUS_KEY`） |
| 网络 | BLE 协议栈、NimBLE 桥接与安全矩阵 | ✅ | 板级 UART 中断喂数 + `NimbleBridge` + `3rdparty/nimble_port`（含 NimBLE >= 1.11 NPL 原子操作）打通 H4 状态机与 ACL/Event 解析；联动 `BleStealth` / `BleIDS` / `BleMitmDetector` / `GattAuditor`（miband8 固件 + Host，待真机 HIL） |
| 网络 | BLE 真实硬件驱动路径 | ✅ | `hal_ble_impl.cpp` + `hci_packet.hpp` + `hci_event_dispatch.hpp` + `hci_uart_transport.cpp` 打通 miband8 UART1 中断与全套 Host 单元测试（待真机 HIL） |
| 网络 | 局域网隐身伪装 StealthIdentity | ✅ | MAC OUI 厂商欺骗 + DHCP 主机名伪装 + DHCP Option 55 指纹伪装，Kconfig 可选 7 种身份预设 |
| 网络 | BLE 隐身伪装 BleStealth | ✅ | GAP Flags 隐藏 (不可发现) + iBeacon 制造商数据伪造 (Apple `0x004C`)，Kconfig 可选 5 种预设 |
| 网络 | WiFi 安全审计 WirelessIDS | 🚧 | 5 模块 header-only + USB 驱动与监控任务已编入 lm3s 固件并含 Host 测试与 Lua 绑定；缺物理 USB WiFi 硬件实测 |
| 安全 | 嵌入式 NIDS (网络入侵检测) | ✅ | `security/ids/` 5 模块 header-only：Aho-Corasick 特征匹配 + 流量基线 + 协议异常 + 告警管理，`/proc/ids` 节点，联动 SecurityMonitor（lm3s 固件 + Host） |
| 安全 | 主机入侵检测 HIDS | ✅ | `security/hids/` 6 模块 header-only：文件完整性 (FNV-1a) + 任务行为监控 + 权限审计 + Rootkit 扫描，`/proc/hids` 节点与低优先级任务（非 M0+/MiBand 固件 + Host） |
| 安全 | 自动响应系统 | ✅ | `security/response/` 5 模块 header-only：动态防火墙封禁 + 任务/设备隔离 + 取证快照 + 策略引擎，`/proc/response` 节点（有网络+VFS 且非 M0+/MiBand 固件 + Host） |
| 系统调用/安全 | 系统调用特权校验与地址空间强隔离 SyscallValidator | ✅ | 严格区分内核与用户特权级，内核 Data/BSS/Heap/Flash 仅限内核特权访问；用户任务限制在自身栈/堆与映射 MMU 页，16MB 长度上限防 DoS（注：内置应用多以内核态运行，ELF 路径运行于用户态） |
| IPC/安全 | IPC (seL4 风格 Endpoint) + 阻塞语义 + PIP | ✅ | 明确 `Blocked` 挂起语义，优先级有序等待队列，同步 IPC 优先级继承 (PIP) 与自动恢复；阻塞方唤醒后投递真实终态与 `sender_id`（Host + QEMU `selftest`） |
| IPC/安全 | 能力空间 CSpace (16 槽位位图加速) | ✅ | `uint16_t` 位图管理，CTZ $O(1)$ 快速分配，设备铸造与删除严格同步 `occupied_mask`，任务销毁自动级联清理 |
| IPC/安全 | 安全监控 SecurityMonitor & 看门狗 WatchdogManager | ✅ | 心跳监考 + 80% idle 阈值喂狗（弱符号接入调度循环）+ 堆压力检测 + 栈溢出计数 |
| IPC/安全 | 系统调用审计 AuditEngine | ✅ | 128 槽环形缓冲 + 规则引擎 + `/proc/audit_log`（现已承接 February 高权限 Agent 审计上报） |
| IPC/安全 | 安全启动 (Ed25519 + OTA) | ✅ | Ed25519 验签 + A/B 双分区断电安全，4 字节对齐越界防护，生产构建 `#error` 强制真实密钥；当前仅 lm3s 构建 `bootloader.elf`，开发板默认含 `CONFIG_OTA_DEV_MODE=1` |
| 显示 | 帧缓冲 + 脏区域渲染 & OLED-Mock | ✅ | `set_pixel`/`fill_rect` 自动标记脏矩形，`flush` 局部刷新；OLED-Mock 用于无真实屏的 QEMU/Host 验证 |
| 显示 | SSD1306 驱动 (I2C OLED) | ✅ | 0.96" 单色 128×64 SSD1306 I2C 驱动，复用 `II2cHal`，页式显存 + 脏页刷新，零堆分配（Host 测试通过，待真机标定） |
| 显示 | ST7789 驱动 (MiBand) | ✅ | 完整初始化序列 (RGB565/MADCTL/时序/Gamma/反相) + DMA WFI 路径 + 硬件复位/偏移/亮度/休眠，已接入 Apollo3 IOM SPI/GPIO HAL（编译 + Host，待真机标定） |
| 显示 | Renderer2D + 中文/4bpp 抗锯齿字体管线 | ✅ | 基本图元、Scissor 裁剪、`blend_pixel` Q8 混色；`bitmap_font.hpp`（RFC 3629 UTF-8、1bpp/4bpp、稀疏二分查表、`StreamFontSource` `.afont` 静态 LRU 缓存）、`ui/vfs_font_reader.hpp` 与 `scripts/gen_font.py` |
| 显示 | RGB565 高斯模糊 + UI 毛玻璃/条带内模糊 | ✅ | `drivers/gpu/gaussian_blur.hpp`（Q16 真高斯/二项式核、可分离卷积、ROI 原地模糊、接入 `SoftGpuDevice`）+ `ui/blur_ops.hpp` 条带安全模糊 + `BlurredBackdropView` 跨带无接缝背板，全零堆分配 |
| virtio | virtio-blk 块设备 `/dev/vda` | 🚧 | `drivers/virtio/`（virtio-mmio modern v2 传输 + 按设备类型扫描槽位 + split virtqueue 轮询）实现 `BlockDevice` 契约，`disktest` 板上写读校验 + QEMU 断言；仅 QEMU virt 板，LittleFS 挂载未做 |
| virtio | virtio-net 网卡 | 🚧 | `net/virtio_net.*` 实现 `NetDevice` 接 lwIP（RX 轮询 + DHCP 获取 IP），未接 PacketCapture/Firewall 过滤链；轮询无 IRQ；仅 QEMU 验证 |
| virtio | virtio-gpu 显示后端 | 🚧 | 与 OLED-Mock 同契约接入 `g_fb.flush`，1-bit 单色→B8G8R8X8 放大 scanout，`gputest` 自检 + `display oled\|gpu` 运行时切换；2D only |
| 输入 | 触摸手势引擎 GestureRecognizer & 物理按键 ButtonDriver | ✅ | 连续拖拽/三击/边缘滑动/动态阈值自适应 + 物理侧键消抖/短按返回/长按息屏（Host + miband8 固件接线） |
| 输入 | 汇顶 GT316 电容触控驱动 | ✅ | 真实硬件驱动 (`drivers/input/gt316_driver.hpp`)，基于 Apollo3 IOM I2C1 (400kHz) 与边沿中断，设备探测/坐标翻转/校验和防抖（Host + miband8 编译，待真机标定） |
| 电源 | 5 级功耗管理 & 充电状态机 | ✅ | `PowerManager` (ACTIVE→DIM→IDLE→SLEEP→CRITICAL) 联动 30/15/1/0fps 帧率、抬腕唤醒与 BLE 绑定；充电状态机 (DISCHARGING/PRE_CHARGE/FAST_CHARGE/CHARGE_DONE/FAULT) |
| 时钟 | RTC 设备 API (`rtc_driver.hpp`) & DS3231 驱动 | ✅ | `IRtcDriver` + `BrokenDownTime`/`RtcError` + 共用日历工具；DS3231 单次突发读、BCD 脏值校验、12/24h 解码、OSF 停振上报 `kTimeNotValid`、10 位温度 (0.25°C)（Host 通过；未做硬件闹钟寄存器、待真机 HIL） |
| 时钟 | 闹钟领域逻辑 (`apps/clock/`) | ✅ | 零堆、无内核依赖三模块：`alarm.hpp`（触发推算/闰日/贪睡）、`alarm_store.hpp`（32B 定长二进制 + FNV-1a）、`rtc_clock.hpp`（三态时间源，绝不静默降级）；调度器/BLE 对时/VFS 落盘适配待接入 |
| 传感器 | 传感器框架 + 健康算法 (PPG / 计步 / 活动识别) | ✅ | Zephyr 风格 `SensorDriver` 抽象、心率模拟 (75 BPM)、滑动窗口 + 中值预滤波 + 动态 IIR、自适应基线计步与活动识别（Host + 固件） |
| 传感器 | BHI260AP 加速度计真实 I2C 读取 (`bhy2_driver.hpp`) | 🚧 | BHY2 主机接口协议层与 FIFO 解析；`AccelerometerSensor` 优先 mock → 真实 I2C → 返回 false；BHI260AP 固件上传与真机标定待完成 |
| 射频 | 频谱感知框架与守护引擎 (`drivers/rf/`) | ✅ | `ISpectrumSensor` (Q8 定点功率) + `RfAnalyzer` (4 类异常) + `JammingDetector` (5 类物理层干扰) + `SpectrumMonitor` (`/proc/rf_spectrum` + SecurityMonitor 联动)，已接入非 M0+/MiBand 固件 |
| UI | 页面栈 `ScreenNavigator`、命中捕获、控件库与 Complication | ✅ | 8 向转场与定点缓动、边缘滑动返回、递归命中测试/焦点捕获/容器手势拦截、`SwitchView`/`ScrollView`/`ImageView`/`DialogView`/`TextView`(UTF-8/4bpp)/圆角控件与 Complication 数据驱动重绘（Host + miband8 固件） |
| UI | QuickJS / Lua 声明式 UI 绑定与动态表盘 | ✅ | `apps/js_ui_binding.hpp` 与 `apps/lua_ui_binding.cpp` 暴露 `aurora.ui.*` 控件树与页面栈导航，配 `DynamicWatchFaceScreen` / `DynamicJsWatchFaceScreen` 动态表盘宿主（Host + miband8 编译） |
| 运行时 | Lua 5.4.6 (`LuaHeap`) & QuickJS ES2023 (`JsHeap`) | ✅ | Lua 32KB 独立 TLSF 池；QuickJS 独立隔离池 + 指令预算中断 + 连续故障熔断器（均通过 Host 测试；默认在 `miband8` 启用，其余板可由 Kconfig 覆盖开启） |
| 运行时 | ELF 动态加载器 & 应用生命周期 ACB | ✅ | ARM Thumb ELF 加载（User 特权、地址回绕校验、W^X、自动绑定 `ProcessManager` 进程保护域、`ServiceCapBroker` 按 `.aurora_manifest` 最小权限授予 CSpace 能力并收敛 `symbol_export` 内核符号绑定）；ACB (FOREGROUND/BACKGROUND/SUSPENDED) 动态优先级管理 |
| 运行时 | 意图引擎 IntentEngine (legacy) | 🚧 | 遗留步数规则应用优先级引擎 (`ai/intent_engine.hpp`)，保留兼容，主线已演进至 `ai/february/` |
| AI 运行时 | February 端侧核心 (EventBus / Intent / Planner / Persona / 三层记忆) | ✅ | header-only、零堆分配、固定容量，传感器/文本规则表 + 唤醒词门控 + 多轮指代 + ≤4 步规划器 + Session/Working/Episodic 三层记忆，受 `ai/february/Kconfig` 裁剪 |
| AI 运行时 | February SoftBus (`0xFB02`) + 固件闭环集成 | ✅ | 经 `ai/february/firmware_bridge.hpp`（运行时传输回调，无 ODR 违例）编入 `lm3s6965-qb` 与 `miband8` 主循环，打通传感器、`NotificationCenter`、`PowerManager`、`AppControlBlock` 与 `DistributedSoftBus`（入/出站 `0xFB02` 强制 HMAC-SHA256 验签与按 `peer_id` 防重放） |
| AI 运行时 | February 外接大模型 API (`llm_*.hpp` + `scripts/llm_proxy.py`) | ✅ | 零堆 OpenAI 兼容 Chat Completions 客户端（嵌套感知 JSON 编解码、防 CRLF 注入 HTTP/1.1 + chunked 解码、lwIP Socket TCP 与 UART/BLE CRC32 帧代理传输）；配套零依赖本地 TLS 转发脚本 `scripts/llm_proxy.py`（支持 OpenAI/DeepSeek/Ollama/`--mock`）；默认对窄 SRAM 板关闭，通过 `mps2-an500-llm-agent.config` 一键开启 |
| AI 运行时 | February 系统级高权限 Agent (`agent_*.hpp`) | ✅ | 策略模式工具注册表 + 有界 ReAct 多步循环 + 本地规则优先回退 (`ask_assistant`)；16 个内置系统工具（7 只读遥测 + 5 服务控制 + 4 高危操作 `task_kill`/`vfs_write`/`fw_control`/`sys_reboot`）；强制 `AgentCap` 分级能力 + 可选内核 `CSpace` 门控 + 高危一次性确认令牌 + `AuditEngine` 审计闭环，接入 `aurorash` `ai`/`agent` 命令 |
| 服务 | 隔离服务进程化 (`ServiceCapBroker` / `SensorService` / `DisplayService`) | ✅ | `ServiceManager::init_isolated_services()` 将 `SensorService` 与 `DisplayService` 拆分为独立 `User` 进程、独立 MPU 保护域与真实内核 `Endpoint` 能力对象，支持按客户端最小权限铸造 Badge 能力、即时撤销与故障隔离自愈重启（Host） |
| 服务 | 通知中心 NotificationCenter (`services/notification/`) | ✅ | 优先级堆队列 + 满队列 `critical`/`call` 抢占淘汰保底 + BLE TLV 解析 + `INotificationOverlay` 依赖倒置；已从 `experimental/` 毕业并接入 miband8 固件与 February `FirmwareBridge` |
| 移植 | Cortex-M3 (`lm3s6965-qb`, QEMU) | ✅ | 主仿真/HIL 平台，完整运行（实测约 67.7KB text / 43.5KB BSS，预算 69.6KB / 46.1KB） |
| 移植 | RISC-V RV32 (`qemu_rv32_virt`, QEMU) | ✅ | 独立异常向量 + PMP + virtio-net/blk/gpu，通过 QEMU 串口断言与板上 `selftest` |
| 移植 | Cortex-M7 (`qemu_mps2_an500`, QEMU) | ✅ | ARMv7E-M + FPv5-SP 硬浮点 + 32B I/D-Cache + CMSDK UART + 4MB SSRAM，通过 QEMU 串口断言（需 QEMU ≥ 8.0；大内存 AI/Agent 推荐目标） |
| 移植 | Cortex-M3 (`qemu_mps2_an385`, QEMU) | ✅ | 第二套 M3 参考板（ARM CMSDK 外设族而非 Stellaris），4MB SSRAM + 4MB SRAM，默认开启 `CONFIG_LUA_VM`；通过 QEMU 串口断言（28 项）+ `--strict-send` + 板上 `selftest` |
| 移植 | Cortex-M4 软浮点 (`qemu_mps2_an386`, QEMU) | ✅ | 首个使用 `cm4` 架构变体的运行目标，验证 Cortex-M4 整数/DSP/MPU/调度与 CMSDK 外设路径；通过 QEMU 串口断言（27 项）+ `--strict-send` + 板上 `selftest`。注：QEMU `cortex-m4` CPU 模型无可用 VFP，FPU 惰性压栈覆盖由 AN500 (M7) 承担 |
| 移植 | Cortex-M0+ (`nucleo_l031k6`) | ✅ | 64KB Flash / 8KB SRAM 极简裁剪（实测 text 16220 B / BSS 5216 B ≈ 5.1KB，预算 6144 B）；编译与体积门禁通过，待真机 HIL |
| 移植 | Cortex-M4F (`miband8`, Apollo3 Blue) | 🚧 | `miband_kernel_main()` 完整启动链路（时钟树/UI/传感器/BLE/Idle/SysTick）；CI 按 576KB Flash / 384KB SRAM 硬限与段棘轮门禁（MinSizeRel 实测 text ≈ 94KB / data ≈ 44KB / BSS ≈ 79KB [81016 B]，预算 81920 B）；已通过编译链接，待真机 HIL |
| 移植 | ARMv8-A AArch64 (`qemu_aarch64_virt`, 实验性) | 🚧 | 4 级 MMU + GIC + virtio 设备挂载；CI 构建阻塞，QEMU 启动断言处于 bootstrap 观察期 |
| 驱动 | 摄像头子系统 (OV2640 / OV7670 / Mock) | 🚧 | `ICameraHal`、OV2640 SCCB/DSP 寄存器表、`/dev/video0` IOCTL、乒乓双缓冲 DMA 与 Mock 驱动已通过 Host 测试，尚未编入板级固件源列表 |
| 实验性 | GUIX 图形框架 (`experimental/guix/`) | 🚧 | 窗口合成器 + 多态窗口 + 脏矩形差量合并 + 2D 光栅化原语 + Widget 控件树；仅参与 Host 测试编译，未入固件 |
| 实验性 | NFC 卡模拟 / WiFi 驱动 (`experimental/`) | 🚧 | NFC 控制器抽象与 WiFi 驱动 (RTL8187L/RTL8812AU) 均已实现并通过 Host 编译/测试，缺物理硬件实测 |
| 实验性 | SoftGPU (`experimental/drivers/gpu/soft_gpu_device.cpp`) | ❌ | `experimental/` 扩展设备仅参与 Host 测试、无固件构建目标；稳定版软 GPU `drivers/gpu/soft_gpu.cpp` 已编入固件 |
| 工程 | 主机单元测试 (`tests/`) | ✅ | **1045 个 GoogleTest + `SdkContractSync` = 1046 项 CTest**（覆盖内核调度/同步/IPC/CSpace/进程级隔离与用户态信号跳板/内存、VFS/LittleFS/PhotonCache、网络分层/防火墙/扫描器/BLE/SoftBus、NIDS/HIDS/响应、UI/字体/高斯模糊/浮层、Lua/QuickJS、February 端侧/SoftBus/LLM/Agent、RTC/闹钟/RF/安全负向与实验模块，`ctest -R February` 可单独运行） |
| 工程 | CI/CD (GitHub Actions) | ✅ | **35 Jobs / 5 Workflows**：`build.yml` (27) + `driver_htl.yml` (5) + `codeql.yml` (1) + `fuzz-nightly.yml` (1) + `perf.yml` (1)；含 8 目标固件构建、QEMU 串口断言与仿真 HIL、ASAN/UBSAN/TSAN、clang-tidy/cppcheck/CodeQL、告警棘轮、大小预算、Kconfig 矩阵、架构依赖扫描与 gitleaks |
| 工程 | 性能度量 Metrics (DWT) | ✅ | DWT 采样 + QEMU 基准测试套件 (`scripts/benchmark_runner.py`) + 宿主机微基准 (`tests/bench/`) |

---

## 快速开始

### 🛠️ 环境准备

| 工具 | 说明 |
|------|------|
| `arm-none-eabi-gcc` / `arm-none-eabi-g++` | ARM Cortex-M GNU Toolchain |
| `gcc-riscv64-unknown-elf` | RISC-V GNU Toolchain（构建 RV32 时需要） |
| `gcc-aarch64-linux-gnu` / `g++-aarch64-linux-gnu` | AArch64 工具链（构建实验性 AArch64 时需要） |
| `CMake` >= 3.20 | 构建系统 |
| `Make` / `Ninja` | 构建后端 |
| `QEMU` | `qemu-system-arm`（Cortex-M7 MPS2+ AN500 需 >= 8.0）、`qemu-system-misc` (RV32)、`qemu-system-aarch64` |
| `Python 3` + `kconfiglib` | Kconfig 配置生成（CMake configure 阶段自动调用） |

```bash
pip install kconfiglib
```

### 🚀 构建并运行 (LM3S6965, QEMU)

CMake 会在 configure 阶段通过 [config/kconfig.cmake](config/kconfig.cmake) 自动调用 `scripts/genconfig.py --board <BOARD> --out <build_dir>` 生成隔离的 `autoconf.h` / `autoconf.cmake`，无需手动运行 `genconfig.py`：

```bash
git clone --recursive https://github.com/JenTsao/AuroraOS.git
cd AuroraOS

# 配置并构建（默认 BOARD=lm3s6965-qb）
cmake -S . -B build_lm3s \
  -DBOARD=lm3s6965-qb \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain.cmake \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build_lm3s -j8

# 在 QEMU 中运行
qemu-system-arm -M lm3s6965evb -nographic -kernel build_lm3s/auroraOS.elf
```

启动后进入 `aurora>` 终端，支持 `help`、`ps`、`free`、`cat`、`ifconfig`、`ping`、`udpsend`、`selftest` 等命令；启用 LLM/Agent Overlay 后额外提供 `ai` 与 `agent` 命令。

### ✅ QEMU 串口断言（关键路径门禁）

CI 按目标逐条核对启动日志。期望清单位于 `scripts/qemu_expectations/<target>.txt`，支持三种指令：

```text
CHECK-SUCC: <必须出现的日志>     # 启动横幅、MPU、VFS、网络、显示、capability、selftest ...
CHECK-FAIL: <必须不出现的日志>   # FATAL / panic / HardFault / selftest FAIL
SEND: <shell 命令>               # 先驱动 shell 再匹配后续输出
```

`scripts/qemu_log_check.py` 会自行启动 QEMU（TCP serial），逐条打印 PASS/FAIL，未命中时回显期望文本与实际日志尾部，任一条不符即非零退出：

```bash
# 启动 QEMU、驱动 shell 并断言（示例：LM3S6965）
python3 scripts/qemu_log_check.py --target lm3s6965-qb \
  --elf build_lm3s/auroraOS.elf --qemu qemu-system-arm \
  --machine lm3s6965evb --cpu cortex-m3 --port 1230 --out boot.log

# 复检一份已捕获的日志（CI 的 AArch64 bootstrap 步骤用这种方式）
python3 scripts/qemu_log_check.py --target qemu_aarch64_virt --log boot_aarch64.log
```

### 🧭 架构依赖方向检查

`scripts/check_arch_layers.py` 把 [AGENTS.md](AGENTS.md) §5/§42 的“禁止反向依赖”变成可执行门禁：解析仓库自有源码的 `#include`，映射到应用/服务/子系统 API/kernel/HAL/驱动层，校验 `kernel → ui/apps/net/drivers/experimental`、`drivers → apps`、`stable → experimental`、`vfs → apps`、`net → ui`、通用上行依赖以及 include 环。违规输出含文件、行号、include 目标与违反的规则；例外必须在 [scripts/arch_layers_allowlist.txt](scripts/arch_layers_allowlist.txt) 中逐条写明 `reason:`。

```bash
python3 scripts/check_arch_layers.py --repo-root . --report arch_layers_report.txt
```

### 🎛️ Kconfig 覆盖配置（可选）

板级默认只覆盖配置空间的一个点。`-DAURORA_KCONFIG_OVERLAY` 可在板级默认之上叠加一份 `.config`，用于裁剪或验证非默认特性；直接传 `-DCONFIG_*` 缓存变量会被 CMake 拒绝（Kconfig 是唯一配置源）：

```bash
cmake -S . -B build_netoff \
  -DBOARD=lm3s6965-qb \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain.cmake \
  -DAURORA_KCONFIG_OVERLAY=config/presets/lm3s6965-net-off.config
cmake --build build_netoff -j8
```

仓库 `config/presets/` 自带 **4 份覆盖预设**：

- **CI `kconfig-matrix` 覆盖的 3 份**：`lm3s6965-net-off.config`（关闭网络栈）、`mps2-an500-lua-on.config`（开启通用 Lua 路径）、`miband8-no-quickjs.config`（关闭 QuickJS）。
- **AI / Agent 专项预设**：`mps2-an500-llm-agent.config`（在 Cortex-M7 4MB SSRAM 目标上启用 February 外接大模型 API + 高权限系统 Agent + `aurorash` `ai`/`agent` 命令）。

### 🔧 构建其他目标

```bash
# 1. RISC-V RV32 (QEMU Virt)
cmake -S . -B build_rv32 -DBOARD=qemu_rv32_virt \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain_rv32.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build_rv32 -j8
# 注意：drivers/virtio 仅实现 modern v2（VIRTIO_F_VERSION_1），必须传 force-legacy=false；
# 驱动会按设备类型自动扫描 virtio-mmio 槽位，缺设备时 fail-safe 跳过。
dd if=/dev/zero of=build_rv32/vd0.img bs=1M count=8
qemu-system-riscv32 -M virt -bios none -nographic -kernel build_rv32/auroraOS.elf \
  -global virtio-mmio.force-legacy=false \
  -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
  -drive id=vd0,file=build_rv32/vd0.img,if=none,format=raw -device virtio-blk-device,drive=vd0 \
  -device virtio-gpu-device
# shell 自检：disktest（块设备写读校验）/ gputest（GPU 扫描出）/ display oled|gpu（显示后端切换）

# 2. Cortex-M7 (QEMU MPS2+ AN500, 需 QEMU >= 8.0)
cmake -S . -B build_m7 -DBOARD=qemu_mps2_an500 \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build_m7 -j8
qemu-system-arm -M mps2-an500 -cpu cortex-m7 -nographic -kernel build_m7/auroraOS.elf
# 如需启用外接 LLM + 高权限 Agent，追加：-DAURORA_KCONFIG_OVERLAY=config/presets/mps2-an500-llm-agent.config

# 2b. Cortex-M3 (QEMU MPS2 AN385, CMSDK UART + 4MB SRAM，默认启用 Lua VM)
cmake -S . -B build_an385 -DBOARD=qemu_mps2_an385 \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build_an385 -j8
qemu-system-arm -M mps2-an385 -cpu cortex-m3 -nographic -kernel build_an385/auroraOS.elf

# 2c. Cortex-M4 软浮点整数/DSP (QEMU MPS2 AN386, cm4 架构变体)
cmake -S . -B build_an386 -DBOARD=qemu_mps2_an386 \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build_an386 -j8
qemu-system-arm -M mps2-an386 -cpu cortex-m4 -nographic -kernel build_an386/auroraOS.elf

# 3. Cortex-M0+ (ST Nucleo-L031K6, 64KB Flash / 8KB SRAM)
cmake -S . -B build_m0plus -DBOARD=nucleo_l031k6 \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build_m0plus -j8

# 4. MiBand 8 (Apollo3 Blue M4F, CI 使用 MinSizeRel 满足段大小预算)
cmake -S . -B build_miband8 -DBOARD=miband8 \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain_miband.cmake -DCMAKE_BUILD_TYPE=MinSizeRel
cmake --build build_miband8 -j8

# 5. AArch64 (QEMU Virt, 实验性)
cmake -S . -B build_aarch64 -DBOARD=qemu_aarch64_virt \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain_aarch64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build_aarch64 -j8
dd if=/dev/zero of=build_aarch64/vd0.img bs=1M count=8
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel build_aarch64/auroraOS.elf \
  -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
  -drive id=vd0,file=build_aarch64/vd0.img,if=none,format=raw -device virtio-blk-device,drive=vd0 \
  -device virtio-gpu-device
```

### 🧪 构建并运行主机单元测试

跨平台命令（PowerShell / cmd / bash 均可；先构建再跑测试，避免旧二进制假绿）：

```bash
cmake -S tests -B build_tests -DCMAKE_BUILD_TYPE=Debug
cmake --build build_tests --parallel
ctest --test-dir build_tests --output-on-failure
python scripts/check_syscall_abi.py

# 按模块筛选（示例：仅运行 February AI / LLM / Agent 相关测试）
ctest --test-dir build_tests -R February --output-on-failure

# 可选：测试生产 OTA 验签配置（默认 host 构建为 mock OTA 开发模式 ON）
cmake -S tests -B build_tests_ota -DCMAKE_BUILD_TYPE=Debug -DAURORA_HOST_OTA_DEV_MODE=OFF
cmake --build build_tests_ota --parallel
ctest --test-dir build_tests_ota --output-on-failure
```

> Windows 提示：未安装 Visual Studio 且使用 MinGW 时，请在 configure 命令追加 `-G Ninja`（并确保 `ninja` 与 MinGW `gcc`/`g++` 在 `PATH`），否则 CMake 默认选 `NMake Makefiles` 会因找不到 `nmake` 失败。

本地门禁脚本自检与合规检查（不依赖固件构建）：

```bash
python scripts/size_budget.py --self-test
python scripts/verify_boot_image.py --self-test
python scripts/warning_gate.py --self-test
python scripts/check_compliance.py --self-test
python scripts/check_compliance.py
python scripts/qemu_log_check.py --self-test
python scripts/driver_htl_runner.py --self-test
python scripts/check_release_gates.py --self-test
python scripts/check_syscall_abi.py --self-test
```

### 🚀 构建并运行主机性能基准

独立于 `aurora_tests` 的微基准目标，不注册到 CTest，不影响单元测试判定：

```bash
cmake -S tests/bench -B build_perf -DCMAKE_BUILD_TYPE=Release
cmake --build build_perf -j
./build_perf/aurora_perf_bench --csv perf-results.csv
```

覆盖调度器就绪队列/选路、IPC 收发与 call/reply、capability 查找、TLSF 堆分配；输出每操作中位耗时（ns/op）与 ops/sec。CI 的 `perf-bench` job 会将 CSV 写入 job summary 并上传 artifact，首版不设硬性阈值。

### 🐳 使用 Docker 构建环境

`Dockerfile` 基于 `ubuntu:24.04`（与 CI runner 版本一致），通过独立 Python venv 安装锁定版本的 `requirements.txt`（`kconfiglib==14.1.0`、`pexpect==4.9.0`、`gcovr==8.9`），并内置 ARM/RV32(picolibc)/AArch64 交叉工具链与 QEMU：

```bash
docker build -t auroraos-dev .
docker run --rm -it -v "${PWD}:/workspace" -w /workspace auroraos-dev bash
# 容器内可执行 cmake -S tests ... 或固件 cmake -S . -B build ... 配置与构建
```

### ⚙️ 持续集成流水线 (CI/CD 35 Jobs / 5 Workflows)

GitHub Actions 共有 **5 个工作流文件、35 个独立 Job**（主工作流 `build.yml` 27 + 驱动专项 `driver_htl.yml` 5 + `codeql.yml` 1 + `fuzz-nightly.yml` 1 + `perf.yml` 1）：

| 分类 | Job 名称 | 触发与验证目标 | 门禁性质 |
| :--- | :--- | :--- | :--- |
| **固件构建** (`build.yml`) | `build-lm3s6965` | TI LM3S6965 (Cortex-M3) 固件 + 启动镜像契约校验（分区表/头部/签名/载荷） + QEMU 串口断言 + 仿真 HIL 脚本（非真机在环） | 阻塞门禁 |
| | `build-rv32` | RISC-V RV32IMAC (QEMU Virt) 固件 + QEMU 串口断言（modern virtio-net/blk/gpu + `disktest`/`gputest`/DHCP）+ `hil_runner.py` 板上自检 | 阻塞门禁 |
| | `build-miband8` | 小米手环 8 (Apollo3 Blue / M4F, `MinSizeRel`) 编译 + 576KB Flash / 384KB SRAM 检查 | 阻塞门禁 |
| | `build-m0plus` | ST Nucleo-L031K6 (Cortex-M0+) 编译 + 64KB Flash / 8KB SRAM 资源检查 | 阻塞门禁 |
| | `build-aarch64` | QEMU AArch64 Virt (ARMv8-A, 实验性) 固件编译 + QEMU 串口断言（启动步骤 bootstrap 观察期非阻塞） | 阻塞门禁（构建） |
| | `build-cortex-m7` | QEMU MPS2+ AN500 (Cortex-M7, ARMv7E-M + FPv5-SP) 编译 + QEMU 串口断言 | 阻塞门禁 |
| | `build-mps2-an385` | QEMU MPS2 AN385 (Cortex-M3, CMSDK + Lua VM) 编译 + QEMU 串口断言（`--strict-send`）+ `hil_runner.py` + 尺寸预算 | 阻塞门禁 |
| | `build-mps2-an386` | QEMU MPS2 AN386 (Cortex-M4 软浮点) 编译 + QEMU 串口断言（`--strict-send`）+ `hil_runner.py` + 尺寸预算 | 阻塞门禁 |
| | `kconfig-matrix` | Kconfig 覆盖矩阵：LM3S6965 `net-off`、MPS2 AN500 `lua-on`、MiBand 8 `no-quickjs` 逐项校验并编译 | 阻塞门禁 |
| | `sdk-template` | 使用 `arm-none-eabi` 编译并链接 `sdk/template`，验证 SDK 契约头自包含 | 阻塞门禁 |
| **质量与安全** (`build.yml` / `codeql.yml`) | `unit-tests` | 1007 个 GoogleTest 单元/集成/压力/安全测试 + `SdkContractSync`（`ctest` 共 1008 项）+ `check_syscall_abi.py` 桩/真 ABI 一致性校验；归档 JUnit XML 与 CTest 日志 | 阻塞门禁 |
| | `unit-tests-32bit` | `-m32` ILP32 主机测试构建与运行，捕获 32 位指针/`size_t` 截断与移位缺陷（`continue-on-error: true`） | 观察期 |
| | `sanitize` | ASAN (AddressSanitizer) + UBSAN 运行时内存安全检查 | 阻塞门禁 |
| | `tsan` | ThreadSanitizer 并发数据竞争检测（调度器 / IPC / 互斥 PIP，`setarch -R` 规避 ASLR 冲突） | 阻塞门禁 |
| | `static-analysis` | `clang-tidy` 全固件源码静态检查并归档诊断制品 | 报告归档 |
| | `cppcheck` | `cppcheck` 增量扫描本次变更的驱动与 OSAL 适配层源文件 | 阻塞门禁 |
| | `codeql` (`codeql.yml`) | CodeQL 跨过程/跨文件污点数据流分析（`security-extended` 查询集，覆盖 lm3s6965 固件 + 主机测试两棵源码树，每周定时 + PR/Push），排除 `3rdparty/`/`tests/` | 报告归档（Security 告警） |
| | `clang-format` | 仅对本次变更的 C/C++ 代码行做增量格式门禁（排除 `3rdparty/` 与 `tests/`） | 阻塞门禁 |
| | `compiler-warnings` | 8 板级 `-Wall -Wextra` 全量编译，`scripts/warning_gate.py` 对照 `config/warning_baseline/<board>.txt` 告警棘轮（4/8 板已设基线，rv32/aarch64/an385/an386 暂为报告模式） | 阻塞门禁（已设基线）/ 报告归档 |
| | `compiler-warnings-host` | 主机测试 `-Wall -Wextra` 编译（不排除 `tests/`），按平台匹配 `host-tests-Linux.txt` / `host-tests-Windows.txt` 基线 | 阻塞门禁 |
| | `gitleaks` | 全历史密钥/凭据泄漏扫描（默认规则 + `.gitleaks.toml`） | 阻塞门禁 |
| **度量与规范** (`build.yml` / `fuzz-nightly.yml` / `perf.yml`) | `coverage` | `gcovr` 覆盖率报告（归档 XML + JUnit/测试日志）+ 行覆盖率棘轮 `COVERAGE_MIN_LINE=69.0`（本地实测基线约 70.1%，回退即失败） | 阻塞门禁（棘轮已激活） |
| | `fuzzing` | LibFuzzer PR 冒烟：单进程 4 路分发 vfs/net/ipc/elf 靶子，30s 崩溃/OOM/超时即失败 | 阻塞门禁 |
| | `fuzz` (`fuzz-nightly.yml`) | 夜间长跑（每日 03:17 UTC + 手动触发）：4 harness 并行各 600s，corpus 跨运行缓存（裁剪至 20000 单元） | 阻塞门禁（夜间） |
| | `benchmark` | QEMU 中运行基准负载，自动化提取 ProcFS 延迟生成报告 | 报告归档 |
| | `perf-bench` (`perf.yml`) | 主机微基准（调度/IPC/CSpace/TLSF `ns/op`），CSV 写入 summary 并上传 artifact | 报告归档 |
| | `firmware-size` | 按 [config/size_budget.json](config/size_budget.json) 检查 4 个板级 Flash/RAM 硬限与 text/data/bss 棘轮（rv32/aarch64 暂无预算条目） | 阻塞门禁 |
| | `compliance-check` | 运行 `scripts/check_compliance.py`（基线 `DOCS/compliance_baseline.md` 已恢复：缺基线默认失败，`test_count_min` 按 CTest/源码真实计数核对下限 950） | 阻塞门禁 |
| | `arch-layers` | `scripts/check_arch_layers.py` 校验 `AGENTS.md` 禁止的反向依赖与 include 环（例外记录于白名单并注明理由） | 阻塞门禁 |
| **驱动专项** (`driver_htl.yml`) | `driver-host-sanitizers` | 驱动/HAL/板级变更触发：主机驱动单元与集成测试 + ASAN/UBSAN | 路径触发门禁 |
| | `driver-concurrency-tsan` | 触摸/传感器/竞态专项并发测试 + TSAN | 路径触发门禁 |
| | `driver-htl-qemu-arm` | ARM Cortex-M3 (LM3S6965) QEMU 下运行 `scripts/driver_htl_runner.py` 仿真 HTL 回归 | 路径触发门禁 |
| | `driver-htl-qemu-rv32` | RISC-V RV32 (QEMU Virt) 下运行 `scripts/driver_htl_runner.py` 仿真 HTL 回归 | 路径触发门禁 |
| | `driver-abi-compliance` | 驱动 ABI 与接口规范检查 | 路径触发门禁 |
| **发布** (`build.yml`) | `release` | 仅 Git Tag (`v*`) 触发打包全目标固件与 Release（`needs` 含 `compiler-warnings` 系列共 22 项前置门禁，并用 `scripts/check_release_gates.py` 校验同 commit 的 `driver_htl` 运行成功；随附 `SHA256SUMS` 与 `build-manifest.json`，测试数动态读取） | 自动化发布 |

---

## 核心架构

AuroraOS 采用**纵向分层 + 横向能力隔离**架构：自顶向下分为应用、服务、子系统、内核、驱动、架构抽象/HAL、板级七层，层间通过明确定义的边界（系统调用、服务/HAL 接口、Kconfig 裁剪）通信，并由 `scripts/check_arch_layers.py` 在 CI 中强制阻止反向依赖与循环引用。

```
                                   ┌────────────────────────────────────────────────┐
                                   │                应用层  apps/                   │
                                   │  aurorash Shell (含 ai/agent) · ELF Loader     │
                                   │  Lua 5.4.6 / QuickJS ES2023 小程序与动态表盘    │
                                   │  February AI (意图引擎 / 外接 LLM / 高权限 Agent)│
                                   │  MiBand WatchApp · Clock 闹钟 · NetApp         │
                                   └───────────────────────┬────────────────────────┘
                                                           │  ║ SVC / ECALL 系统调用边界 (syscall/) ║
                                   ┌───────────────────────▼────────────────────────┐
                                   │              July 微内核  kernel/              │
                                   │  调度: Scheduler(32级O(1)) · FrameSchedulerV2   │
                                   │  同步: Mutex(PIP/IPCP/死锁检测) · Sem · WaitQ   │
                                   │  定时: ProcessTimer · TaskNotify · Signal       │
                                   │  内存: TLSF KernelHeap · MemoryPool · MPU/MMU  │
                                   │  安全: IPC Endpoint · CSpace · SyscallValidator│
                                   │        AuditEngine · SecurityMonitor · Watchdog│
                                   └───────────────────────┬────────────────────────┘
                      ┌──────────────────────┬─────────────┴────────────┬──────────────────────┐
                      ▼                      ▼                          ▼                      ▼
            ┌──────────────────┐  ┌─────────────────────┐  ┌─────────────────────┐  ┌────────────────────┐
            │   文件系统 vfs/  │  │     网络 net/       │  │  安全 security/     │  │ UI / 服务 ui/,svc/ │
            │ VNode·RamFS      │  │ LinkLayer·ProtoReg  │  │ NIDS (ids/)         │  │ ScreenNavigator    │
            │ ProcFS·LittleFS  │  │ lwIP·Firewall·Pcap  │  │ HIDS (hids/)        │  │ Widgets·4bpp Font  │
            │ PhotonCache      │  │ SoftBus(HMAC)·BLE   │  │ AutoResponse        │  │ Blur·Notification  │
            │ UART SoftBus     │  │ Stealth·WirelessIDS │  │ (response/)         │  │ BLE/VFS/FW/Net Svc │
            └────────┬─────────┘  └──────────┬──────────┘  └──────────┬──────────┘  └─────────┬──────────┘
                     └───────────────────────┴────────────┬───────────┴───────────────────────┘
                                                          ▼
                                   ┌────────────────────────────────────────────────┐
                                   │               驱动层  drivers/                 │
                                   │  display(FB/Font/Renderer2D/SSD1306/ST7789)    │
                                   │  input(GT316/Button/Gesture) · sensor(BHI260AP)│
                                   │  rtc(DS3231) · rf(Spectrum) · gpu(SoftGPU/Blur)│
                                   │  virtio(mmio/blk/gpu) · camera · usb · power   │
                                   └───────────────────────┬────────────────────────┘
                                                           │  HAL 抽象边界 (hal/: I2C/SPI/GPIO/Camera/SecureStorage)
                                   ┌───────────────────────▼────────────────────────┐
                                   │           架构抽象层  arch/ + hal/             │
                                   │  Cortex-M0+/M3/M4F/M7 (cm_common)              │
                                   │  RISC-V RV32IMAC (PMP) · ARMv8-A AArch64 (MMU) │
                                   └───────────────────────┬────────────────────────┘
                                                           │
                                   ┌───────────────────────▼────────────────────────┐
                                   │          板级支持  boards/ + boot/             │
                                   │  ti/lm3s6965-qb · st/nucleo-l031k6             │
                                   │  xiaomi/miband8 · qemu/rv32_virt               │
                                   │  qemu/mps2-an500 · qemu/aarch64_virt           │
                                   │  qemu/mps2-an385 · qemu/mps2-an386             │
                                   └────────────────────────────────────────────────┘
```

设计要点与当前边界：

- **单向依赖**：应用 → 服务 → 子系统 → 内核/系统调用 → HAL/架构 → 硬件；内核核心不持有应用、UI、驱动或 `experimental/` 引用（由 `scripts/check_arch_layers.py` 自动扫描）。
- **能力隔离现状**：用户态应用经 `syscall/` 能力化入口访问内核，`CSpace` 签发/回收能力并在 IPC/VFS 入口校验；目前 ELF 加载器路径以 `TaskPrivilege::User` + MPU 沙盒运行，内置任务多仍以 `TaskPrivilege::Kernel` 运行，后续将逐步向默认用户态与独立地址空间服务演进。
- **HAL 解耦**：驱动不直接触碰板级寄存器，统一经 `hal/` 接口与板级 `get_*_hal()` 工厂解耦，使 SSD1306、DS3231、BHI260AP 等驱动可跨 MCU 复用。
- **同源可裁剪**：所有子系统与 AI/Agent 模块受 Kconfig 特性开关控制，未启用的目标不产生额外代码与 RAM 开销。

---

## 🤖 AI 运行时 (February)

AuroraOS 内置一套轻量级、可裁剪的**嵌入式 AI 运行时** (`ai/`)，代号 **February**，采用**「本地确定性规则优先 + 可选外接大模型 API 与系统级高权限 Agent」**混合架构。仓库同时保留遗留实现 `ai/intent_engine.hpp` 与模块化主线 `ai/february/`。全部模块均为 header-only、零堆分配、固定容量并受根 `Kconfig`（`source "ai/february/Kconfig"`）裁剪：窄 SRAM 目标（如 Cortex-M0+ / 8KB RAM）可完全关闭外部 LLM 与 Agent，无体积开销。

### 模块构成

February 运行时由核心端侧引擎与可选外部大模型 / 系统 Agent 扩展组成，通过 `EventBus` 与能力钩子解耦：

- **EventBus**：定长环形事件总线，订阅者以优先级注册 `callback(Event)`，事件按值入队、支持 `FebruaryCrit` 临界区保护。
- **IntentEngine**：端侧规则意图引擎。订阅传感器/聚合事件（步数、心率、电量、时间上下文、抬腕姿态）并用静态文本规则表（`set_rules()`）与多轮指代解析识别意图，经 `CooldownGate` + `LevelLatch` 防抖后发布至 EventBus。
- **Planner & Persona**：固定深度规划器（静态 `PlanRule` 表，单意图 ≤4 步，支持 `set_rules()` 替换）与零 libc 手写模板人格层。
- **三层记忆 & SoftBus**：`SessionMemory` / `WorkingMemory`（Q8 时间衰减）/ `EpisodicMemory`（习惯规则 + KV 钩子）/ `DeviceGraph` + `PeerTable`；跨设备二进制意图帧 (`0xFB02`) 在 `DistributedSoftBus` 传输层强制执行 HMAC-SHA256 验签与按 `peer_id` 防重放，远程意图可让渡给本地处理。
- **外接大模型 API (`llm_*.hpp`)**：零堆 OpenAI 兼容 `/v1/chat/completions` 客户端与嵌套感知 JSON 编解码器 (`json_codec.hpp`)；提供防 CRLF 注入的 HTTP/1.1（含 chunked 解码）lwIP TCP 传输 (`llm_transport_socket.hpp`) 以及面向无 lwIP 设备的 UART/BLE CRC32 帧代理传输 (`llm_transport.hpp`)。配套零依赖本地 TLS 伴生代理 `scripts/llm_proxy.py`（支持 OpenAI / DeepSeek / Ollama / `--mock` 离线模式，并将响应精简至 MCU 缓冲区上限内）。
- **系统级高权限 Agent (`agent_*.hpp`)**：策略模式工具注册表 + 有界 ReAct 多步循环 + 本地规则优先回退 (`ask_assistant`)。内置 16 个系统工具（只读遥测 `sys_info`/`mem_info`/`task_list`/`vfs_read`/`net_peers`/`cap_list`/`audit_tail`、服务控制 `notify_user`/`set_dnd`/`set_power_mode`/`app_transition`/`softbus_publish`、高危管理 `task_kill`/`vfs_write`/`fw_control`/`sys_reboot`）。严格遵守能力边界：所有工具调用必须通过分级 `AgentCap` 位图与可选内核 `CSpace` 能力校验，高危操作默认生成一次性确认令牌（`agent approve <token>` / `agent deny <token>`），全链路写入环形审计日志并桥接至 `/proc/audit_log`（`AuditEngine`）。

### 快速启用外接大模型与高权限 Agent

```bash
# 1. 启动宿主机本地 TLS 转发代理（或 --mock 离线联调，勿硬编码密钥）
export OPENAI_API_KEY="your-api-key"
python scripts/llm_proxy.py --upstream https://api.openai.com/v1 --listen 127.0.0.1:8080

# 2. 使用 Kconfig Overlay 为大内存目标（如 Cortex-M7 MPS2-AN500）开启 LLM + Agent + Shell 命令
cmake -S . -B build_m7_agent -DBOARD=qemu_mps2_an500 \
  -DCMAKE_TOOLCHAIN_FILE=config/toolchain.cmake \
  -DAURORA_KCONFIG_OVERLAY=config/presets/mps2-an500-llm-agent.config
cmake --build build_m7_agent -j8

# 3. aurorash 交互示例（QEMU SLIRP 默认宿主机网关 10.0.2.2）
# aurora> ai config 10.0.2.2 8080 gpt-4o-mini
# aurora> ai key <token>          # 仅存内存，脱敏回显，不写日志
# aurora> ai status               # 命中本地规则则零延迟响应，未知语句自动转外接 LLM/Agent
# aurora> agent caps admin        # 授予系统管理能力（仍受高危二段确认门控）
# aurora> agent run 检查当前任务并终止异常任务 3
# aurora> agent approve <token>   # 二次确认放行高危操作
# aurora> agent audit             # 查看 Agent 审计日志
```

### 关键文件

| 文件 | 职责 |
|------|------|
| `ai/intent_engine.hpp` | 遗留意图引擎：传感器步数规则驱动的应用优先级升降 |
| `ai/february/types.hpp` / `config.hpp` / `Kconfig` | 通用类型与 Kconfig 同源裁剪开关 |
| `ai/february/event_bus.hpp` / `intent_engine.hpp` | 事件总线、规则表 + 唤醒词门控 + 多轮指代意图识别 |
| `ai/february/planner.hpp` / `persona.hpp` | 静态规则表的固定深度规划器与零 libc 模板回复 |
| `ai/february/softbus_*.hpp` / `peer_table.hpp` | `0xFB02` 意图帧编解码、传输适配、OpenHarmony 适配与节点表 |
| `ai/february/firmware_bridge.hpp` / `board_bind.hpp` | 固件级闭环桥接（显式传输回调，无 ODR 违例）与板级接入 |
| `ai/february/json_codec.hpp` / `llm_*.hpp` | 零堆 JSON 编解码、OpenAI 兼容 LLM 客户端、lwIP HTTP/1.1 与 UART/BLE 帧代理传输 |
| `ai/february/agent_policy.hpp` / `agent_runtime.hpp` | `AgentCap` 分级权限、CSpace 门控、高危二次确认、审计环与有界 ReAct 运行时 |
| `ai/february/agent_system_tools.hpp` / `agent_shell.hpp` | 16 个内置系统工具集与 `aurorash` `ai`/`agent` 命令分发 |
| `scripts/llm_proxy.py` | 零依赖 Python 3 本地 TLS 伴生转发代理与离线 Mock 服务 |

---

## 🖥️ 显示驱动 (Display)

AuroraOS 的显示驱动集中在 `drivers/display/`，按协议与屏型分为三层：**帧缓冲 + 脏区域渲染**内核、`Renderer2D` 2D 引擎，以及具体的屏驱动（SSD1306 I2C OLED、ST7789 SPI LCD、OLED Mock）。所有已适配硬件的完整规格、初始化序列、接线与最小接入示例，请参阅 **[硬件适配指南](DOCS/porting/hardware.md)**。

### 高斯模糊（RGB565 定点算子）

背景虚化 / 毛玻璃背板由 `drivers/gpu/gaussian_blur.hpp` 提供，位于图形层，不进内核：

| 项 | 说明 |
|---|---|
| 像素格式 | RGB565（与 `Surface` / `FrameBuffer` 一致），R5/G6/B5 分通道卷积 |
| 核生成 | `make_gaussian_kernel(sigma_q8, radius, ...)` 用整数 exp 近似生成真高斯核；`make_binomial_kernel(radius, ...)` 是无需 exp 的二项式近似（σ≈√(r/2)），适合无 FPU 的 M0+ |
| 半径上限 | 1..8（最多 17 taps）；`radius_from_sigma()` 按 3σ 截断推导并钳制 |
| 工作缓冲 | `scratch_words_for(radius, width)` = `(2r+1) × width × 3` 个 `uint16_t`，由调用方静态/栈上借用；模块零堆分配、无静态大数组 |
| 边界语义 | ROI 内 clamp-to-edge，矩形外像素一个都不读写，因此支持 `dst == src` 的原地模糊 |
| 错误 | `BlurResult` 显式返回（非法表面 / 核 / 空 ROI / scratch 不足），失败时不写任何像素 |

直接调用（原地模糊一块 Surface）：

```cpp
BlurKernel kernel{};
const uint8_t r = radius_from_sigma(512);          // σ = 2.0 → r = 6
make_gaussian_kernel(512, r, kernel);              // 非 0 返回即失败
static uint16_t scratch[13 * 64 * 3];              // (2r+1) × width × 3，调用方持有
BlurResult result = blur_rgb565(surface, x, y, 64, h, kernel, scratch,
                                sizeof(scratch) / sizeof(scratch[0]));
```

也可经 `SoftGpuDevice` 的 `GpuOpcode::GaussianBlur` 命令批处理提交（GUIX / 合成器路径）：`sigma_q8 != 0` 走真高斯，`sigma_q8 == 0` 时用显式 `radius` 走二项式核，`scratch` / `scratch_words` 为借用缓冲，结果经可选出参 `out_result` 回读；单条失败沿用「批内跳过」语义且不改像素。

> 代价提示：模糊是 O(2·taps·w·h) 的 CPU 密集操作，scratch 随 ROI 宽度线性增长。无 FPU 目标优先用二项式核与小半径，避免一次对整屏高分辨率缓冲开大半径。

### 接入 UI 渲染管线

条带帧缓冲只有 `AURORA_UI_BAND_H` 行（默认 35），`UiManager` 每带的裁剪区是 `damage ∩ band`。把跨带 ROI 拆到各带各自 clamp 模糊，会在每 35 行处产生亮度接缝，因此分两条路径接入：

| 路径 | 入口 | 适用场景 | 接缝处理 |
|---|---|---|---|
| 条带内局部模糊 | `ui/blur_ops.hpp` 的 `UI::blur_rect(renderer, fb, x, y, w, h, kernel, scratch, words)` | 不跨带的小区域（按钮、图标辉光） | ROI 必须**完整落在当前裁剪区内**，否则返回 `crosses_band_edge` 且不写像素 |
| 跨带毛玻璃背板 | `ui/widgets/blurred_backdrop_view.hpp` 的 `BlurredBackdropView` | 大尺寸背板 / 跨带面板 | 调用方提供整块离屏 RGB565 缓冲，`blur()` 一次模糊整块，`draw()` 用 `get_visible_row_range()` 只 blit 当前条带可见行 |

两条路径共同满足：scratch 与背板缓冲由调用方静态/栈上借用（零堆分配、无静态大数组，`Renderer2D` 保持零改动）；模糊直写 raw buffer 后由 `blur_rect` 补 `mark_dirty()`；输出只落在 ROI 内，damage 即 ROI 本身，**无需按半径外扩**。跨带一致性由 host 测试用「两条带拼接 == 整块离屏模糊」逐像素比对保证。

> 注意：`BlurredBackdropView` 模糊的是传入的离屏背板内容（静态壁纸、上一帧快照或程序化背景），不是「背后已绘制的 UI 像素」——即时模式渲染下没有可回读的整屏背景，源内容需由调用方提供。

### 中文与 4bpp 抗锯齿字体管线

`drivers/display/bitmap_font.hpp` 与 `Renderer2D` / `UI::TextView` 共同提供零堆分配的多语言点阵渲染链路，既兼容内置 5×7 ASCII 字模，也可按需渲染中文与平滑抗锯齿字形：

| 组件 | 职责 | 关键设计 |
|---|---|---|
| 像素与解码核心 (`bitmap_font.hpp`) | 1bpp MSB (`MONO_1BPP_MSB`) 与 4bpp 半字节灰度 (`GRAY_4BPP`)、`FontDef`、稀疏 `UnicodeGlyphEntry` 升序表与 `decode_utf8()` | 严格 RFC 3629 解码（截断/过长/代理项/越界统一输出 `U+FFFD` 并单调前进）；1bpp `((w*h)+7)>>3`，4bpp `((w*h)+1)>>1` 紧凑打包 |
| 字库数据源 (`IFontSource`) | `MemoryFontSource`（Flash XIP `FontDef`）、`StreamFontSource<MaxGlyphBytes, CacheSlots>`（`.afont` `"AFNT"` v1 流式按需读取）、`FallbackFontSource` | `.afont` 由 24B 文件头 + 16B 排序索引 + 紧凑像素组成；查表在索引区 $O(\log N)$ 二分 seek 后写入静态定长 LRU 缓存，越界/损坏头 fail-closed 拒绝 |
| VFS 适配器 (`ui/vfs_font_reader.hpp`) | `VNodeFontReader` 与 `VfsFontReader`（实现 `IFontReader`） | 通过 `VfsManager::instance()` 的 `open`/`lseek`/`read` 按需分页读取（自动以 ≤512B 分块适配 IPC 1024B 单次负载上限），支持 LittleFS `/lfs/...` 字库 |
| 2D 与控件接入 (`Renderer2D` / `TextView`) | `Renderer2D::draw_glyph` / `draw_string_utf8` / `measure_string_utf8`；`UI::TextView::set_font` / `set_font_source` | 4bpp 覆盖度 `0..15` 按 `cov4 * 17` 转 Q8 Alpha 透明混合；主字库缺字时自动等比居中回退 `font5x7_data`；分带渲染前先做包围盒预裁切，带外整行零 I/O 跳过 |

使用 `scripts/gen_font.py` 从 TTF/TTC 字体打包 4bpp 中文字库示例：

```bash
# 生成供 LittleFS / Flash 按需二分查表的 16px 4bpp 二进制 .afont 字库（常用手表中文 + ASCII）
python scripts/gen_font.py --ttf C:/Windows/Fonts/msyh.ttc --size 16 --bpp 4 \
  --preset-zh-watch --include-ascii --out-afont assets/zh16.afont

# 或导出为可编入固件 .rodata 的 C++ FontDef / UnicodeGlyphEntry 源文件对
python scripts/gen_font.py --ttf C:/Windows/Fonts/msyh.ttc --size 16 --bpp 4 \
  --chars "心率步数电量0123456789:%" --name zh_demo \
  --out-cpp apps/watch/font_zh_demo.cpp --out-hpp apps/watch/font_zh_demo.hpp
```

UI 层挂载示例（与条带渲染完全兼容）：

```cpp
static UI::VfsFontReader s_font_reader;
static StreamFontSource<256, 8> s_zh_font; // 8 槽零堆 LRU 缓存
if (s_font_reader.open("/lfs/zh16.afont") && s_zh_font.open(&s_font_reader)) {
    title_label.set_font_source(&s_zh_font);
    title_label.set_text("心率: 72 BPM");
}
```

---

## 🥷 局域网隐身伪装 (Stealth Identity)

AuroraOS 内置一套局域网隐身伪装引擎 (`net/stealth_identity.hpp`)，设备在接入有线/无线局域网时，会在 `netif_add` 与 `dhcp_start` 之前自动伪装成局域网中常见的普通办公设备，使路由器 DHCP 客户端列表与网络行为分析仪无法识别其真实内核身份 (STM32/lwIP)。伪装由 Kconfig 的 "Stealth Identity Preset" choice 编译期选定，包含三层：

- **MAC 地址厂商欺骗 (OUI Spoofing)**：在网卡初始化前，将 MAC 前三个字节改写为设备厂商 OUI。可选前缀包括 `10:DD:B1` (Apple Inc.)、`00:26:55` (HP 惠普打印机)、`8C:F5:A3` (Samsung 三星)。后三个字节由 DWT 硬件高精度周期计数器混合位旋转生成高熵随机值，并确保单播与全局唯一标志位合法，避免局域网 MAC 冲突。MAC 通过 `NetDevice::set_mac_address()` 写入 `StellarisEth` 的 MAC 地址过滤寄存器。
- **DHCP 主机名伪装 (Hostname Masking)**：开启 `LWIP_NETIF_HOSTNAME` 后，将默认主机名改写为所选身份（如 `HP-LaserJet-M402dn`、`iPad-of-Staff`、`iPhone-15`、`MacBook-Pro`、`Galaxy-S24`），作为 DHCP Option 12 隐藏真实身份。
- **DHCP Option 55 指纹伪装**：通过 `AURORA_DHCP_OPTION55_CUSTOM` 宏让 `adapter/net/aurora_dhcp_opts.c` 接管参数请求列表，提供 iOS 15.x、Windows 10/11、HP 打印机固件等参数顺序指纹。

可用预设 (Kconfig choice `Stealth Identity Preset`，默认 `STEALTH_HP_LASERJET`)：

| 预设 | MAC OUI | DHCP 主机名 | Option 55 指纹 |
|------|---------|-------------|----------------|
| `STEALTH_APPLE_IPAD` | 10:DD:B1 | iPad-of-Staff | iOS 15.x |
| `STEALTH_APPLE_IPHONE` | 10:DD:B1 | iPhone-15 | iOS 15.x |
| `STEALTH_APPLE_MACBOOK` | 10:DD:B1 | MacBook-Pro | iOS 15.x |
| `STEALTH_HP_LASERJET` (默认) | 00:26:55 | HP-LaserJet-M402dn | HP Printer |
| `STEALTH_HP_OFFICEJET` | 00:26:55 | HP-OfficeJet-Pro9010 | HP Printer |
| `STEALTH_SAMSUNG_GALAXY` | 8C:F5:A3 | Galaxy-S24 | lwIP 默认 |
| `STEALTH_NONE` | 关闭伪装 | 关闭伪装 | lwIP 默认 |

集成位置：`apps/net_app.cpp` 的 `tcpip_init_done_cb` 在 `netif_add` 前调用 `StealthIdentity::apply()` + `eth.init()` (Layer 1)，在 `netif_set_up` 后、`dhcp_start` 前设置 `g_netif.hostname` (Layer 2)，Layer 3 由编译期 C 文件自动注入。RISC-V 目标通过 `#ifndef ARCH_RISCV32` 守卫跳过 `StellarisEth` 相关代码，仅保留主机名与 Option 55 伪装。

---

## 📡 BLE 广播隐身伪装 (BleStealth)

AuroraOS 内置一套 BLE 蓝牙广播隐身引擎 (`net/ble/ble_stealth.hpp`)，当设备开启蓝牙供手机连接控制时，可伪装成周边常见的 Apple 小外设，避免被 BLE 扫描列表直接识别。伪装由 Kconfig 的 "BLE Stealth Identity Preset" choice 编译期选定，包含两层：

- **GAP Flags 隐藏 (非可发现模式)**：广播 AD 数据中不设置 Limited Discoverable (`0x01`) 与 General Discoverable (`0x02`)，仅保留 `BR/EDR Not Supported` (`0x04`)；常规系统蓝牙列表无法发现该设备，而已知物理 MAC 的授权控制端仍可定向连入并使用 GATT 服务。
- **iBeacon 指纹欺骗 (Apple iBeacon Spoofing)**：插入 Manufacturer Specific Data (AD Type `0xFF`)，公司 ID 设为 `0x004C` (Apple Inc.，小端序 `0x4C, 0x00`)，payload 遵循 Apple iBeacon 规范 (`0x02, 0x15` + UUID/Major/Minor/TX Power)。

隐身模式下广播的完整 AD 数据包 (≤30 字节，BLE 规范上限 31 字节)：

```
[0x02, 0x01, 0x04,           ← Flags: 非可发现 (仅 BR/EDR Not Supported)
 0x1A, 0xFF, 0x4C, 0x00,     ← Manufacturer Data: Apple 公司 ID
 0x02, 0x15,                  ← iBeacon Type + Data Length
 UUID(16), Major(2), Minor(2), TX_Power(1)]
```

`BleStealth::build_advertisement()` 在 `BleManager::init()` 前构建 AD buffer，通过 `HalBle::start_advertising_raw()` 直接注入底层 HAL。断开重连 (`EVENT_DISCONNECT`) 同样走隐身路径，保持射频生命周期内身份一致。

可用预设 (Kconfig choice `BLE Stealth Identity Preset`，默认 `STEALTH_BLE_AIRTAG`)：

| 预设 | GAP Flags | iBeacon TX Power | 模拟设备 |
|------|-----------|------------------|----------|
| `STEALTH_BLE_AIRTAG` (默认) | 非可发现 | -59 dBm | Apple AirTag 追踪器 |
| `STEALTH_BLE_AIRPODS_PRO` | 非可发现 | -54 dBm | Apple AirPods Pro |
| `STEALTH_BLE_AIRPODS` | 非可发现 | -55 dBm | Apple AirPods (标准版) |
| `STEALTH_BLE_APPLE_PENCIL` | 非可发现 | -62 dBm | Apple Pencil (第 2 代) |
| `STEALTH_BLE_NONE` | 可发现 (正常) | 无 iBeacon | 正常广播 Aurora_MiBand8 |

集成位置：在 `net/ble/`、`services/ble/` 与 `3rdparty/nimble_port/` 架构下，`HalBle::init()` 初始化 BLE 控制器，`NimbleBridge::instance().init()` 建立 Host 协议栈桥接（`3rdparty/nimble_port/npl_auroraos/` 已完整实现含 `ble_npl_atomic_*` 在内的 NPL 端口接口），板级 UART 中断向内部 H4 状态机投递字节流，驱动 Event 与 ACL 解析；`BleIDS`、`BleMitmDetector` 与 `GattAuditor` 同步对 ACL 流实施零堆深度包检测（DPI）。BLE 协议栈依赖 `CONFIG_BLE_ENABLED` Kconfig 开关。

---

## 📡 射频频谱感知 (Spectrum Sensing)

AuroraOS 在 `drivers/rf/` 下提供一套 header-only、与硬件解耦的射频频谱感知框架，用于检测非法射频压制、干扰与异常信号。框架分三层，全定点运算、零堆分配、`noexcept`，可同 `net/wireless/` 的无线安全审计能力互补，并与 `SecurityMonitor` 联动上报安全告警：

- **频谱传感器抽象 `spectrum_sensor.hpp`**：定义功率 Q8 定点类型（`PowerQ8 = int16_t`，实际 dBm = value/256，覆盖约 -128 ~ +127.99 dBm）及纯虚接口 `ISpectrumSensor`，附 `MockSpectrumSensor` 可编程注入器供 host 测试。
- **异常信号检测 `rf_analyzer.hpp`**：逐分箱维护噪声底估计（EMA 指数滑动平均 + 绝对偏差，无浮点无开方），检测四类异常——`AboveNoiseFloor`、`AbsoluteHigh`、`SuddenBurst`、`WidebandRise`（宽带压制优先输出）。
- **干扰信号识别 `jamming_detector.hpp`**：组合复用 `RfAnalyzer`，跨帧环形历史缓冲识别五类物理层干扰——`ContinuousWave`、`Narrowband`、`BroadbandNoise`、`SweepingChirp`、`Pulsed`（保留 `Spoofing` 供协议层协同），输出含中心频率、带宽估算、严重度与置信度的 `JammingAlert`。

守护引擎 `spectrum_monitor.hpp/.cpp` 组合传感器 + `RfAnalyzer` + `JammingDetector`，维护告警环形缓冲与 `/proc/rf_spectrum` ProcFS 节点，经冷却去抖后联动 `SecurityMonitor` 上报，已在 `CONFIG_VFS` 下接入 `CMakeLists.txt` 固件构建（排除 RAM 紧张的 `nucleo_l031k6` / `miband8`）。

---

## 🖼️ GUIX 图形框架 (GUIX Engine)

> 状态说明：GUIX 位于 `experimental/guix/`，目前仅参与主机单元测试编译验证，尚未接入板级固件（固件侧可穿戴 UI 使用 `ui/` 体系）。

GUIX 自底向上由 **窗口合成器 (Compositor)**、**多态窗口 (Window)**、**面向对象控件树 (Widget Tree)** 与 **标准控件族 (Controls)** 四层构成，与底层 `SoftGpuDevice` 协同：

```
┌──────────────────────────────────────────────────────────┐
│                   GUIX Widget 控件体系                  │
│   [Button]      [Label]      [ProgressBar]     [Slider]  │
│          ▲           ▲              ▲               ▲     │
│          └───────────┴──────┬───────┴───────────────┘     │
│                       [Panel / Container]                 │
└─────────────────────────────┬────────────────────────────┘
                              │ 挂载至窗口根节点 (set_root_widget)
┌─────────────────────────────▼────────────────────────────┐
│                   GUIX Window (多态窗口)                  │
│  - 独立离屏表面 (Backing Store Surface)                   │
│  - 2D 光栅化原语 (点/线/圆/矩形/5x7 ASCII 字模)            │
│  - 局部脏矩形标记 (invalidate) & 局部坐标系变换            │
└─────────────────────────────┬────────────────────────────┘
                              │ 维护 Z-Order 双向链表
┌─────────────────────────────▼────────────────────────────┐
│                 GUIX Compositor (窗口合成器)              │
│  - 脏矩形差量合并与裁剪 (Damage Management)               │
│  - 硬件/软件混合渲染管线 (Opaque Blit / Alpha Blend)      │
│  - 屏幕背景与壁纸表面填充 (Background / Wallpaper)         │
│  - 顶层向下命中测试与输入事件路由 (Hit-testing & Dispatch)│
└─────────────────────────────┬────────────────────────────┘
                              │ 提交至 GPU
┌─────────────────────────────▼────────────────────────────┐
│            SoftGPU / 物理显示驱动 (Framebuffer)          │
└──────────────────────────────────────────────────────────┘
```

### 1. Compositor 窗口合成器 (`compositor.hpp/.cpp`)
- **Z-Order 堆叠链表**：维护窗口双向链表，支持 `raise_to_top`、`send_to_back` 与动态 Z 序重排。
- **脏矩形差量合并**：窗口移动、缩放、内容更新或控件点击时注册脏区域 (`add_damage`)，`composite()` 仅刷新受影响子区域。
- **壁纸与背景恢复**：合成损毁区域时恢复背景单色或壁纸表面 (`set_wallpaper_surface`)。
- **事件分发中心**：自顶向下几何命中测试 (`find_window_at`)，分发指针与键盘焦点事件。

### 2. Window 多态窗口 (`window.hpp/.cpp`)
- **独立离屏显存**：每个 Window 持有独立的 `gpu::Surface` 离屏缓冲区，支持透明度 (`set_alpha`) 与动态 `resize`。
- **2D 光栅化原语**：内置 Bresenham 直线、中点圆/实心圆、矩形填充与描边、5×7 ASCII 字模渲染。
- **控件宿主与坐标转换**：`set_root_widget()` 挂载控件树，自动将屏幕坐标转换为窗口局部坐标并传递重绘与脏标记。

### 3. Widget 控件体系 (`widget.hpp/.cpp`)
- **树形层级管理**：侵入式树节点（`parent` / `first_child` / `next_sibling` / `prev_sibling`）与窗口坐标计算 (`get_window_bounds`)。
- **标准控件族**：`Button`（三态颜色与点击回调）、`Label`（多行/对齐/缩放）、`ProgressBar`（范围钳位与百分比）、`Slider`（拖拽滑块与数值变更回调）、`Panel`（容器与子控件递归布局）。

---

## 🗺️ 开发路线图

### 已完成工程里程碑（代码 + Host / QEMU 自动化验证）

- ✅ **微内核核心与同步/定时加固**：O(1) 32 级调度、TLSF 堆、MPU SRD 栈哨兵、Mutex PIP/IPCP/死锁检测、无堆 POSIX 信号量池、`ProcessTimerManager`、seL4 风格 IPC 阻塞语义与 `SyscallValidator`。
- ✅ **多架构与板级支持**：8 目标 CMake/Kconfig 同源构建（Cortex-M0+/M3/M4/M4F/M7、RV32IMAC、AArch64 实验性）、`arch/arm/cortex-m/common/` 公共层、6 个 QEMU 目标串口断言（含 5 个阻塞门禁目标）。
- ✅ **互联、安全与驱动矩阵**：`LinkLayer` + `ProtocolRegistry`、lwIP、NIDS/HIDS/自动响应、`SecureStorage` HAL、BLE H4 + NimBLE 桥接（含 NPL 原子接口）+ 安全防御矩阵、ST7789/SSD1306/GT316/DS3231/RF 频谱感知、modern `virtio-net/blk/gpu`。
- ✅ **可穿戴 UI 与双脚本引擎**：`ScreenNavigator`、手势拦截、复合控件族、RGB565 定点高斯模糊与跨带毛玻璃背板、UTF-8/4bpp 与 `.afont` 流式字体管线、Lua 5.4.6 + QuickJS ES2023 声明式 UI 动态表盘。
- ✅ **February 混合 AI 运行时**：端侧规则/规划/三层记忆/SoftBus (`0xFB02` HMAC 验签与防重放) + 外接 OpenAI 兼容 LLM API (`scripts/llm_proxy.py`) + 能力门控高权限系统 Agent (`AgentCap`/`CSpace`/二段确认/`AuditEngine`)。
- ✅ **稳定版软 GPU**：`drivers/gpu/soft_gpu.cpp` 已编入固件构建（含 `GaussianBlur` 算子）；仅 `experimental/drivers/gpu/soft_gpu_device.cpp` 留在 host 测试侧。

### 后续演进重点（迈向真机验证与生产基线）

依据 [项目完成度评估](DOCS/项目完成度评估.md) 与当前架构边界，若恢复常规演进，高优先级方向包括：

- 🚧 **真机 Bring-up 与真机 HIL**：完成小米手环 8 与 Nucleo-L031K6 可重复烧录、真机启动串口日志、ST7789/GT316/DS3231/BLE UART 时序与功耗标定；补齐 BHI260AP 固件上传与 DS3231 硬件闹钟（或显式划出范围）。
- 🚧 **生产安全基线收口**：剥离板级默认的 `CONFIG_OTA_DEV_MODE=1` 与 `DEBUG_BYPASS_SOFTBUS_KEY`（改为显式开发开关），为 MiBand 补齐生产安全启动链与每设备密钥流程。
- 🚧 **用户态与服务隔离深化**：将内置应用逐步迁往 `TaskPrivilege::User` + 能力化系统调用，把 `services/` 从同地址空间线程推向独立隔离域。
- 🚧 **板级能力与协议补齐**：在 `virtio-blk` 上挂载 LittleFS；将 `virtio-net` 接入防火墙/包捕获过滤链；为外接 LLM 探索可选嵌入式 TLS 传输（摆脱本地代理依赖）；接入物理 USB 硬件验证 WiFi/WirelessIDS 与摄像头固件接线。
- 🚧 **CI 质量门禁收口**：行覆盖率棘轮已激活（`COVERAGE_MIN_LINE=69.0`），后续随覆盖率提升上调阈值；将 `unit-tests-32bit` 转阻塞门禁；补齐 `qemu_rv32_virt` / `qemu_aarch64_virt` 的大小预算与告警基线（补齐后告警门禁 `require_baseline` 与体积门禁 `--require-budget` 已就绪）。

---

## 📜 发展时间线

AuroraOS 于 2026 年 7 月 11 日从零起步。以下时间线依据仓库 Git 提交历史整理，按阶段划分关键里程碑（日期为对应阶段提交日期）。

**内核命名约定**：项目采用「AuroraOS = 完整操作系统，July = 微内核」的二分模型（详见 [ARCHITECTURE.md](ARCHITECTURE.md) 与 [AGENTS.md](AGENTS.md)）。微内核定名为 **July Kernel**，职责限定为任务调度、同步原语、时钟定时、IPC、Capability、内存隔离与底层硬件抽象；网络、VFS、UI、AI 等高层能力均外置于内核之外。

### 2026-07-11 · 内核与硬件抽象奠基
项目以 capability 微内核为核心目标启动：搭建 `arch/`（ARM Cortex-M 与 RISC-V RV32）、平台无关 `hal/`、`kernel/` 调度/内存/IPC/中断子系统、`syscall/` ABI 与 `boot/`/`bootloader/` 引导链。同期确定 QEMU `lm3s6965-qb` 仿真 HIL 框架，`tests/` 目录以 GoogleTest 主机测试形式落地。

### 2026-07-13 · 系统服务与外设驱动
引入驱动层 `drivers/`（显示帧缓冲、SSD1306/ST7789/OLED、输入、传感器、USB、存储、看门狗、电源）与服务层 `services/`（充电、低功耗电源管理、OTA 升级、系统时间）。内核安全机制成型：capability 能力系统、`DeviceRegistry`、策略引擎、`SecurityMonitor` 与基础同步原语。

### 2026-07-14 · 用户态应用与早期意图引擎接入
`apps/` 应用宿主接入（手表应用、GUI 原型、Lua 脚本宿主）；`ai/intent_engine.hpp` 落地首个基于传感器步数规则的应用生命周期联动意图引擎，配套 `metrics/` 运行时指标与 `experimental/` 研究目录，形成「应用 — 服务 — 内核」初步分层。

### 2026-07-15 · 网络安全审计能力
`net/` 子系统扩展为安全审计中枢：无线入侵检测 `wireless_ids`（deauth 探测、信标伪造、握手重放）、BLE IDS、TCP 扫描器与 Lua 网络绑定，奠定联网与威胁检测底座。

### 2026-07-16 · 安全强化与零信任软总线
加固 `SecurityMonitor` 安全告警分级、OTA 校验与回滚、安全启动信任链与看门狗故障恢复；新增 `net/distributed_bus.hpp` 分布式软总线（安全信道、设备发现与密钥供应）。

### 2026-08-14 至 08-15 · February AI 框架落地与射频/显示重构
AI 子系统以 **February** 为代号完成三阶段演进并合并入主线：落地 `FebruaryCore` / `EventBus` / `IntentEngine`（规则表 + 冷却 + 记忆）/ `Planner` / `Persona` / `SoftBus` / `PeerTable` / `FebruaryCrit` 及可靠性压力测试。同期新增 `drivers/rf/` 全定点零堆射频频谱感知框架，抽取 `SpiLcdDriverBase` 重构显示驱动并修复字体脏标记问题。

### 2026-08-18 · 微内核同步原语强化、死锁检测、进程级定时器与摄像头驱动
- `Mutex` 新增跨任务等待图闭环死锁检测 (`EDEADLK`) 与立即优先级天花板协议 (IPCP)。
- 重构 `Semaphore` 与 POSIX 信号量静态内存池 (`s_posix_sem_pool[16]`)，消除堆分配并补齐超时唤醒。
- 新增零堆 `ProcessTimerManager` 进程级内核定时器，支持相对/绝对/零漂移周期定时与信号/IPC/事件通知。
- 实现 `ICameraHal`、OV2640 传感器驱动、Mock 驱动与 `/dev/video0` IOCTL 契约。

### 2026-08-22 · RISC-V 看门狗虚拟化修复与 GUIX 图形框架落地
修复 QEMU RV32 定时器中断触发空指针异常并升级 64 位原子 `Arch::get_mtime()`；在 `experimental/guix/` 下完成 Compositor 窗口合成器、Window 离屏表面与 2D 光栅化原语、Widget 控件树及 `Button`/`Label`/`ProgressBar`/`Slider`/`Panel` 控件族，主机测试达 **433** 项。

### 2026-08-23 · 内核全维度安全加固与 18 项缺陷治理
系统审计并修复 18 项内核安全与正确性缺陷：`SYS_DEV_REGISTER`/`handle_kill` 特权与能力强校验、`SyscallValidator` 剔除内核段与低地址漏洞、任务释放自动清理 IPC 等待队列与 CSpace 能力引用、`IpcStatus::Blocked` 语义明确化、OTA 4 字节对齐边界防护、64 位时间戳防回绕与 TLSF 精确记账，主机测试扩充至 **440** 项。

### 2026-09-20 · 现代化可穿戴 UI 体系全栈演进
落地静态池页面栈导航与 8 向定点缓动转场引擎 (`ScreenNavigator`)、`UiManager` 递归命中测试/焦点捕获/容器手势拦截、汇顶 GT316 电容触控驱动与拖拽/三击/边缘手势识别，以及 `SwitchView`/`ScrollView`/`ImageView`/`DialogView`/`TextView` 等现代可穿戴复合控件族（后统一归并至 `ui/`）。

### 2026-09-21 · BLE 协议栈与安全防御矩阵全链路通电
打通板级 UART1 中断喂数、H4 状态机与 `NimbleBridge` 桥接，激活 `BleStealth`、`BleIDS`、`BleMitmDetector` 与 `GattAuditor` 全链路零堆 DPI 联动，主机测试扩充至 **508** 项。

### 2026-10-04 至 10-07 · Cortex-M7、RTC/闹钟、物理按键与通知浮层闭环
新增 `qemu_mps2_an500`（Cortex-M7 + FPv5-SP + I/D-Cache）目标与 HardFault CFSR 诊断；落地 `IRtcDriver`、`DS3231` 驱动与 `apps/clock/` 零堆三态闹钟领域逻辑；接入物理侧键 `ButtonDriver` 消费链路与 `OverlayRootView`/`NotificationOverlayView` 通知浮层；修复阻塞式 IPC 唤醒终态回传。

### 2026-10-16 至 10-25 · QuickJS 双脚本引擎、Cortex-M 公共层与 P1 质量门禁
引入 QuickJS ES2023（独立 `JsHeap` + 指令预算/熔断 + `aurora.ui.*` 声明式 UI 动态表盘）；提取 `arch/arm/cortex-m/common/` 消除 M3/M4/M7 重复代码；补齐 SDK 微服务契约、CodeQL 跨文件数据流分析、`-Wall -Wextra` 告警棘轮、夜间长跑 Fuzz、32 位 ILP32 主机测试、Kconfig 覆盖矩阵与固件大小预算门禁。

### 2026-11-07 至 11-14 · 高斯模糊、网络分层、VirtIO、服务毕业与中文字体管线
新增 Q16 定点 RGB565 高斯模糊算子与跨带无接缝毛玻璃背板；网络层重构为可插拔 `LinkLayer` + L4 `ProtocolRegistry`；为 QEMU RV32 / AArch64 挂载 modern `virtio-net/blk/gpu` 并支持按设备类型扫描槽位；`NotificationCenter` 与 `BleManager` 从 `experimental/` 毕业迁入 `services/`；`February` 经 `FirmwareBridge` 接入固件服务主循环；落地 UTF-8 / 4bpp 抗锯齿与 `.afont` VFS 流式字库管线；完成 VFS/RamFS/ProcFS/PhotonCache/LittleFS P0-P2 修复与 QEMU 串口断言/架构依赖方向 CI 门禁。

### 2026-11-21 · 调度/同步核心加固与阶段性完成度评估
加固任务调度、统一等待队列、`sleep_ms` 原子性与中断保存约束，产出 [项目完成度评估](DOCS/项目完成度评估.md)（三维核查综合评估与验证边界基线），项目暂停常规演进。

### 2026-12-19 · February 外接大模型 API、高权限系统 Agent 与 NimBLE NPL 原子适配
新增零堆 OpenAI 兼容外接 LLM API 客户端（嵌套感知 JSON 编解码、lwIP HTTP/1.1 + UART/BLE CRC32 帧代理传输 + 零依赖本地 TLS 代理 `scripts/llm_proxy.py`）与能力门控高权限系统 Agent（16 个内置系统工具、`AgentCap` + `CSpace` 权限控制、高危二段确认、`AuditEngine` 审计闭环、`aurorash` `ai`/`agent` 命令与 `mps2-an500-llm-agent.config` 预设）；加固 `DistributedSoftBus` `0xFB02` 意图帧 HMAC-SHA256 验签与防重放；补齐 `3rdparty/nimble_port/npl_auroraos/` 的 NimBLE >= 1.11 `ble_npl_atomic_*` 原子接口。主机测试规模达 **983 个 GoogleTest + `SdkContractSync` = 984 项 CTest**。

### 2026-12-25 · 测试门禁与缺陷追溯闭环加固
依据测试系统全面审查修复测试体系关键缺口：恢复 `DOCS/KNOWN_ISSUES.md` 与 `DOCS/compliance_baseline.md`（`compliance-check` 转真实阻塞门禁并核对测试数下限）；`release.needs` 补入全量告警门禁并限制仅 `v*` tag 发布；接入桩/真实 `syscall` ABI 契约检查（`check_syscall_abi.py`）与 CI 跨工作流发布门禁校验（`check_release_gates.py`）；激活行覆盖率棘轮（`COVERAGE_MIN_LINE=69.0`）与 `--require-baseline`/`--require-budget` 防基线删除保护；CI 全量归档 JUnit XML/CTest 日志并为固件生成 `SHA256SUMS` 与 `build-manifest.json`，全部 Job 补齐超时与最小权限；Dockerfile 对齐 `ubuntu:24.04` 与 CI 工具链并锁定 Python 依赖。补强 HCI UART、动态表盘、ELF 重定位、页分配器边界与调度空指针测试断言，主机测试达 **1007 个 GoogleTest + `SdkContractSync` = 1008 项 CTest**。

> 时间线记录各阶段核心演进里程碑；中间大量缺陷修复与样式/CI 维护提交未逐条单列。

---

## 📜 许可证

本项目采用 **CAOSL v2.0 (JENCAO Custom Advanced Open Source License v2.0)** 开源许可证。详见 [LICENSE](LICENSE) 文件。

这是一个自定义开源协议，包含强 Copyleft、专利保护、道德使用限制和商业双授权条款。

第三方依赖保留各自许可证：

- lwIP: BSD-3-Clause
- LittleFS: BSD-3-Clause
- Lua 5.4.6: MIT
- QuickJS: MIT
- Apache NimBLE: Apache-2.0
- ed25519: MIT
- GoogleTest（仅 host 测试，FetchContent 引入）: BSD-3-Clause

---

<div align="center">

**AuroraOS** · 万物互联智能 AIOS —— 能力隔离微内核与端云协同智能原型

<p>
  <a href="https://github.com/JenTsao/AuroraOS">Repository</a> ·
  <a href="LICENSE">License</a> ·
  <a href="https://github.com/JenTsao/AuroraOS/issues">Issues</a>
</p>

</div>
