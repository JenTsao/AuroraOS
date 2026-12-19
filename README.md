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

> ARM Cortex-M0+/M3/M4 · RISC-V RV32IMAC · lwIP TCP/IP · Lua 5.4.6 · MPU 内存保护 · 分布式软总线 · 端侧 AI 意图引擎

<p>
  <img src="https://img.shields.io/badge/Platform-Cortex--M0%2B%20%7C%20M3%20%7C%20M4%20%7C%20RV32-brightgreen.svg" alt="Platform">
  <img src="https://img.shields.io/badge/Kernel-July%20Microkernel-blue.svg" alt="Kernel">
  <img src="https://img.shields.io/badge/Network-lwIP%20TCP%2FIP-orange.svg" alt="Network">
  <img src="https://img.shields.io/badge/Storage-LittleFS%20%2B%20PhotonCache-purple.svg" alt="Storage">
  <img src="https://img.shields.io/badge/Script-Lua%205.4.6-yellow.svg" alt="Script">
  <img src="https://img.shields.io/badge/CI-28%20Jobs-green.svg" alt="CI">
  <img src="https://img.shields.io/badge/License-CAOSL%20v2.0-blue.svg" alt="License">
  <img src="https://img.shields.io/badge/Status-Paused-lightgrey.svg" alt="Status">
</p>

</div>

---

> [!IMPORTANT]
> **项目状态：因战略调整，暂时停止开发（2026-11-21）**
>
> AuroraOS 已暂时停止主动开发与维护，仓库转为技术存档。现有代码、文档与 CI 配置均按现状保留，不再承诺功能演进、缺陷修复或安全更新，请勿将当前版本用于生产环境。
>
> 暂停时的完成度评估、各子系统验证边界、主要缺口与恢复开发建议，见 [项目完成度评估](DOCS/项目完成度评估.md)。

---

<details open>
<summary><b>📑 目录</b></summary>

- [项目简介](#项目简介)
- [功能特性](#功能特性)
- [目录结构](#目录结构)
- [功能状态](#功能状态)
- [快速开始](#快速开始)
- [核心架构](#核心架构)
- [AI 运行时 (February)](#ai-运行时-february)
- [显示驱动 (Display)](DOCS/porting/hardware.md)
- [局域网隐身伪装 (Stealth Identity)](#局域网隐身伪装-stealth-identity)
- [BLE 广播隐身伪装 (BleStealth)](#ble-广播隐身伪装-blestealth)
- [射频频谱感知 (Spectrum Sensing)](#射频频谱感知-spectrum-sensing)
- [GUIX 图形框架 (GUIX Engine)](#guix-图形框架-guix-engine)
- [开发路线图](#开发路线图)
- [发展时间线](#发展时间线)
- [许可证](#许可证)

</details>

---

## 项目简介

auroraOS 是一个万物互联的智能 AIOS 平台，其底层的微内核被正式命名为 **July**（July Kernel）。它在精简的代码体积内实现了优先级抢占调度、完整 TCP/IP 网络协议栈、MPU 内存隔离、Lua 小程序引擎、帧感知渲染、分布式软总线等特性，并在最新架构中完全转向了**基于 Capability 与 IPC 驱动的现代微服务架构 (Microservice Architecture)**。依托端侧 AI 意图引擎与分布式软总线，auroraOS 能够让智能手表、物联网终端与各类智能设备无缝互联、协同感知并自主决策，成为面向全场景的万物互联智能 AIOS。

| 指标 | 说明 |
|------|------|
| 目标架构 | ARM Cortex-M0+/M3/M4 (Thumb-2)、RISC-V 32 (RV32IMAC) |
| 支持板级 | TI LM3S6965-QB (Cortex-M3, QEMU)、QEMU RV32 Virt、ST Nucleo-L031K6 (Cortex-M0+)、小米手环 8 (Apollo3 M4F, 内核已启动)、QEMU AArch64 Virt (ARMv8-A, 实验性) |
| 构建系统 | CMake + Kconfig (Linux 内核风格可裁剪配置) |
| CI/CD | GitHub Actions (28 jobs: 6 目标固件构建 + 单元测试（64 位 / 32 位） + 安全负向测试 + ASAN/UBSAN + TSAN + clang-tidy + cppcheck + CodeQL 跨文件数据流 + clang-format + 编译告警棘轮 + 覆盖率 ratchet + 模糊测试（PR 30s 冒烟 + 夜间 4×600s 长跑） + 性能基准 + 固件大小预算 + Kconfig 覆盖矩阵 + SDK 模板编译 + 启动镜像契约校验 + 合规基线 + 架构依赖方向扫描 + 密钥扫描 gitleaks + Release；QEMU 串口断言内置于各 QEMU 构建 Job（LM3S6965 / RV32 / Cortex-M7 / AArch64），HIL 脚本内置于 LM3S6965 构建 Job；HIL 为 QEMU 仿真验证而非真机在环) |
| 开发语言 | C++ (内核) + C (驱动/lwIP/Lua) + ARM/RISC-V Assembly (启动/异常向量) |
| 第三方依赖 | lwIP 2.x · Lua 5.4.6 · LittleFS (git submodule) · ed25519 |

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

auroraOS 作为万物互联智能 AIOS，以「小而全、可互联、有智能」的嵌入式内核为目标，核心亮点包括：

- 🧠 **确定性微内核**：$O(1)$ 32 级优先级抢占调度（单指令硬件 CLZ 检索，含 ISR-DPC / Audio / Sensor / Net-RX 可穿戴细分层级） + Cortex-M4F 硬件 FPU 惰性保存（Lazy Stacking，减少 30% 上下文切换耗时） + BASEPRI 选择性中断掩蔽 + 动态自适应 VSync 帧感知调度。
- 🔐 **能力安全模型**：seL4 风格 CSpace 能力空间（16 槽位 `uint16_t` 硬件位图管理与 CTZ $O(1)$ 空闲分配）、优先级有序 IPC Endpoint 与同步调用 PIP 优先级继承、系统调用审计与 Ed25519 安全启动。
- 🛡️ **MPU 内存隔离**：Cortex-M0+/M3/M4F 下 Flash 只读与特权态隔离，创新采用 8×512B 子区域禁用（SRD）硬件栈哨兵，实现零内存浪费的高可靠栈溢出拦截。
- ⚡ **实时内存管理**：内核全量引入 TLSF（Two-Level Segregated Fit）$O(1)$ 分配器（384 分箱） + FastRAM 8 字节对齐加速（TCB/VNode 适配 DTCM/CCMRAM），为 Lua 5.4.6 配备独立 32KB 私有隔离堆（`LuaHeap`），彻底杜绝 GC 内存碎片污染内核。
- 📱 **现代化可穿戴 UI 体系**：8 向转场动画页面栈 (`ScreenNavigator`) + 定点缓动平滑减速 + 滑动返回与生命周期；汇顶 GT316 电容触控真实硬件驱动 + 连续拖拽/边缘手势/动态阈值手势识别器 + ViewGroup 容器级事件拦截；完备控件库（Toggle 开关、Scissor 裁剪滚动容器、RGB565 关键色抠图图像、模态弹窗、圆角控件）与 UTF-8 / 4bpp 抗锯齿中文点阵字体管线（支持 Flash `FontDef` 与 LittleFS `.afont` 按需查表渲染）。
- 🌐 **万物互联 · 分布式软总线**：基于 lwIP 2.x 全协议栈、防火墙、包捕获、扫描器之上构建的分布式软总线，支持设备间 HMAC 鉴权、防重放与意图协同，让手表、IoT 终端与智能设备无缝组网。
- 📡 **BLE 协议栈与安全防御矩阵**：板级 UART 中断喂数 (`feed_rx_byte` / `feed_rx_bytes`) 驱动 H4 状态机，`NimbleBridge` 打通 NimBLE Host 桥接；深包解构 ACL (ATT/SMP) 与 Event，使 `BleStealth`（广播隐身）、`BleIDS`（入侵检测）、`BleMitmDetector`（降级与参数突变防御）、`GattAuditor`（特征值安全审计）全链路通电联动。
- 🥷 **隐身伪装**：局域网 (StealthIdentity) 与 BLE (BleStealth) 双层身份欺骗，混入周边设备背景。
- 📜 **双脚本小程序引擎**：Lua 5.4.6（专用 32KB `LuaHeap`）与 QuickJS ES2023（专用 `JsHeap` 隔离池 + 指令预算中断 + 连续故障熔断器）双引擎隔离运行，完整开放传感器与 `aurora.ui.*` 声明式/组件化 View/Widget 树及页面栈导航 API 给第三方小程序与动态表盘。
- 🤖 **嵌入式 AI 运行时**：February 跨设备意图引擎，零堆分配、可静态配置，适配 8KB RAM 级别设备，为互联终端注入本地智能。
- 💾 **掉电安全存储**：LittleFS + PhotonCache LRU 页缓存，脏页延迟写与重试。
- 📡 **射频频谱感知**：`drivers/rf/` 提供频谱传感器抽象（Q8 定点功率）、异常信号检测（噪声底 EMA + 四类异常）与干扰识别（连续波/窄带/宽带/扫频/脉冲五类物理层干扰），全定点零堆分配，可与 SecurityMonitor 联动告警。

---

## 目录结构

```
auroraOS/
├── apps/                 # 应用层 (Shell, Lua 引擎, ELF 加载器, 网络应用, MiBand 8 表盘, 闹钟终端 apps/clock)
├── kernel/               # 内核核心 (调度器, 内存, 同步原语, IPC, CSpace, MPU, 信号, 定时器)
├── boot/                 # 启动与硬件抽象 (Reset_Handler, PendSV, SVC, SysTick)
├── bootloader/           # 安全启动 (Ed25519 验签 + OTA 双分区)
├── vfs/                  # 虚拟文件系统 (VNode, RamFS, ProcFS, LittleFS, PhotonCache)
├── net/                  # 网络子系统 (防火墙, 包捕获, 扫描器, BLE 安全, 软总线, 无线安全审计)
├── security/             # 安全子系统 (NIDS security/ids/, HIDS security/hids/, 自动响应 security/response/)
├── drivers/              # 驱动层 (显示[帧缓冲/bitmap_font/Renderer2D/SSD1306/ST7789/OLED-Mock], 输入, 传感器, 时钟[DS3231 RTC], 射频[频谱感知], GPU[软 GPU/RGB565 高斯模糊], virtio[virtio-mmio 传输/队列/blk/gpu], USB, 存储, 看门狗, 电源)
├── ui/                   # UI 框架 (ScreenNavigator, View, Complication, 基础控件[TextView UTF-8/4bpp], VfsFontReader, 浮层根容器, 毛玻璃背板与条带模糊算子)
├── arch/                 # 架构抽象层 (ARM Cortex-M0+/M3/M4/M4F, ARMv8-A AArch64 探索, RISC-V RV32)
├── boards/               # 板级支持包 (LM3S6965, Nucleo-L031K6, MiBand 8, QEMU RV32)
├── adapter/net/          # lwIP OSAL 适配层 (Mutex/Sem/Mbox/Thread 映射, 以太网接口)
├── syscall/              # SVC/ECALL 系统调用定义
├── services/             # 独立服务 (vfs/firewall 接入固件构建；net/sensor/power 参与 host 测试；UI 归并至 ui/ 体系)
├── runtime/              # 应用运行时 (app_base, aurora_runtime, app_sandbox)
├── sdk/                  # 应用开发 SDK (syscall ABI, 运行时 API, 微服务客户端, CMake 集成, App 模板)
├── metrics/              # 性能度量 (DWT 周期计数器, 延迟记录器, 功耗分析)
├── utils/                # 工具 (HMAC-SHA256, JSON 解析器)
├── ai/                   # AI 运行时 (February 跨设备意图引擎：EventBus / Planner / Persona / SoftBus)
├── experimental/         # 实验性代码 (BLE 协议栈, 相机, GPU, NFC, GUIX；通知中心调度逻辑在 experimental/apps/，其表现层已入 apps/watch/ 与 ui/)
├── config/               # 构建配置 (Kconfig, 链接脚本, 分区表)
├── scripts/              # 构建脚本 (Kconfig 生成, QEMU 启动, HIL 测试, 固件打包)
├── tests/                # 测试 (GoogleTest 单元测试, 集成测试, 压力测试)
├── 3rdparty/             # 第三方依赖 (lwIP, Lua, LittleFS, ed25519)
├── .github/workflows/    # GitHub Actions CI 配置
├── Kconfig               # Kconfig 配置定义
├── CMakeLists.txt        # CMake 构建脚本
├── Dockerfile            # Docker 构建环境
└── LICENSE               # CAOSL v2.0 许可证
```

### 目录详解

| 目录 | 层级 | 核心职责 | 关键内容 / 稳定度 |
|------|------|----------|-------------------|
| `apps/` | 应用层 | 用户态/准用户态应用与入口 | Shell、Lua 小程序引擎、ELF 加载器、网络应用 (`net_app`)、MiBand 8 表盘、闹钟终端领域逻辑 (`apps/clock/`) 与 `kernel_main` 启动链；依赖内核 ABI，不反向被内核依赖 |
| `kernel/` | 内核核心 | 微内核本体（仅含需特权的功能） | 调度器、内存管理、同步原语、IPC Endpoint、CSpace 能力、MPU、审计、安全监控、看门狗；高敏感，改动需额外评审 |
| `boot/` | 架构启动 | 上电到进入内核的引导与异常向量 | `Reset_Handler`、PendSV/SVC/SysTick 处理、早期硬件初始化；与 `arch/` 紧密配合 |
| `bootloader/` | 安全启动 | 固件验签与 OTA | Ed25519 验签 + A/B 双分区断电安全；生产构建强制真实密钥 |
| `vfs/` | 子系统 | 虚拟文件系统 | VNode 多态抽象、RamFS、ProcFS、LittleFS 落盘 + PhotonCache LRU 页缓存；路径遍历防护 |
| `net/` | 子系统 | 网络协议栈与安全 | lwIP 2.x、防火墙、包捕获、扫描器、分布式软总线、Stealth/Ble 隐身、无线安全审计（部分 🚧） |
| `drivers/` | 驱动层 | 硬件外设驱动 | 显示（帧缓冲/`bitmap_font.hpp` 1bpp/4bpp 与 `.afont` 字体核心/SSD1306/ST7789/OLED-Mock）、输入、传感器、时钟（DS3231 RTC `drivers/rtc/`）、射频（频谱感知 `drivers/rf/`）、GPU（软 GPU `drivers/gpu/soft_gpu.cpp` + RGB565 高斯模糊算子 `drivers/gpu/gaussian_blur.hpp`）、virtio（`drivers/virtio/`：virtio-mmio 传输 + split virtqueue + blk/gpu，仅 QEMU rv32/aarch64 virt 板，轮询模式）、存储、USB、看门狗、电源；全部经 `hal/` 抽象 |
| `ui/` | 框架 | 可穿戴 UI 框架 | ScreenNavigator 页面栈、View、Complication 表盘引擎、基础控件（`TextView` 支持 UTF-8 解析与 4bpp 中文/ASCII 混排）、`ui/vfs_font_reader.hpp` VFS/LittleFS 按需字体适配器、`OverlayRootView` 浮层根容器、`ui/blur_ops.hpp` 条带内模糊与 `BlurredBackdropView` 跨带毛玻璃背板；归并了 services 中的 UI 部分 |
| `arch/` | 架构抽象 | 多架构汇编与寄存器适配 | Cortex-M0+/M3/M4/M4F、ARMv8-A 探索、RISC-V RV32；`Arch::` 命名空间与 `arch_impl.hpp`；M3/M4/M7 公共层在 `arch/arm/cortex-m/common/arch_cm_common.hpp`（中断/BASEPRI/DWT/SysTick/Tickless/MPU），各变体仅留差异 |
| `boards/` | 板级支持 | 具体硬件绑定 | LM3S6965、Nucleo-L031K6、QEMU RV32 Virt、MiBand 8；含 `board.h/.cpp` 与 `get_*_hal()` 工厂 |
| `adapter/net/` | 适配层 | lwIP OSAL 映射 | 将 lwIP 的 Mutex/Sem/Mbox/Thread 映射到内核原语，并接入以太网 MAC |
| `syscall/` | 边界 | 系统调用 ABI 定义 | SVC (ARM) / ECALL (RISC-V) 调用号与参数约定；用户态进入内核的唯一契约 |
| `services/` | 服务 | 独立后台服务 | vfs/firewall/notification/ble 接入固件构建，net/sensor/power/display 参与 host 测试；UI 已归并 `ui/` |
| `runtime/` | 运行时 | 应用运行支撑 | `app_base`、aurora_runtime、app_sandbox 沙盒；提供应用生命周期与安全边界 |
| `sdk/` | 交付 | 应用开发 SDK | syscall ABI、运行时 API、微服务客户端（vfs/power/display/sensor）与 `service_registry`；`cmake/aurora_sdk.cmake` 构建集成 + `template/` App 模板；`include/`+`src/` 由 `sdk/scripts/package_sdk.py` 从源码树生成，不手工修改 |
| `metrics/` | 度量 | 运行时指标 | DWT 周期计数器、延迟记录器、功耗分析；供 benchmark 套件采集 |
| `utils/` | 工具 | 通用算法 | HMAC-SHA256、JSON 解析器；内核与 host 均可复用 |
| `ai/` | 运行时 | 嵌入式 AI | 遗留 `intent_engine.hpp` 与 February 跨设备意图引擎（EventBus/Planner/Persona/SoftBus + `firmware_bridge.hpp`）；header-only，零堆分配 |
| `experimental/` | 实验性 | 探索性代码 | 相机、GPU、NFC、GUIX、WiFi；`NotificationCenter` 与 `BleManager` 已毕业迁入 `services/notification/` 与 `services/ble/`，**稳定代码对 `experimental/` 零引用**（见 `AGENTS.md` §4） |
| `config/` | 构建 | Kconfig/链接/分区 | 源 Kconfig、链接脚本 (`*.ld`)、分区表；生成产物不手工编辑 |
| `scripts/` | 构建 | 自动化脚本 | `genconfig.py`、QEMU 启动、HIL 测试、固件打包 |
| `tests/` | 测试 | 验证 | 957 个 GoogleTest 单元/集成/压力测试（含 SdkContractSync 共 958 项 ctest），覆盖率与模糊测试支撑 |
| `3rdparty/` | 依赖 | 第三方库 | lwIP、Lua 5.4.6、LittleFS (submodule)、ed25519；vendor 代码不手工改 |

---

## 功能状态

图例：<code>✅ 已完成</code> &nbsp;·&nbsp; <code>🚧 进行中</code> &nbsp;·&nbsp; <code>❌ 未实现</code>

| 子系统 | 功能 | 状态 | 说明 |
|--------|------|:----:|------|
| 内核调度 | O(1) 32 级优先级抢占调度器 (含 ISR-DPC/Audio/Sensor/Net-RX) | ✅ | 就绪位图 + 单指令硬件 CLZ 检索，侵入式循环链表 O(1) 调度，严格 Ready 状态校验与防伪唤醒 |
| 内核调度 | 帧感知调度 FrameSchedulerV2 (自适应 VSync) | ✅ | 真实 VSync 周期实时测量 + EMA 平滑，动态预测 expected_idle_ticks，INVALID_TASK_ID 哨兵防冲突 |
| 内核调度 | Cortex-M4F FPU 惰性保存 (Lazy Stacking) | ✅ | SCB_FPCCR ASPEN/LSPEN 硬件惰性压栈，PendSV 检查 EXC_RETURN bit 4，节省 30% 上下文切换时间 |
| 同步原语 | BASEPRI 中断选择性掩蔽 (Cortex-M3/M4/M4F) | ✅ | 仅掩蔽低于等于 `0x50U` 的系统调用中断，高优先级实时中断 (BLE) 零抖动直达 |
| 同步原语 | Mutex (PIP 优先级继承 + IPCP 优先级天花板 + 死锁检测) | ✅ | 传递性优先级继承、立即优先级天花板协议 (IPCP)、跨任务等待图闭环死锁检测 (EDEADLK)、递归加锁、超时机制、RAII UniqueLock |
| 同步原语 | Semaphore (零堆分配池 + 定时唤醒) | ✅ | 基于 `IrqGuard` 的计数信号量，支持超时等待与调度器休眠唤醒；POSIX `sem_*` 接口采用静态内存池 (`s_posix_sem_pool[16]`) 杜绝动态分配 |
| 同步原语 | MessageQueue SPSC / TaskNotify / Signal | ✅ | 无锁 SPSC 环形队列；32 位零开销通知；POSIX signal/kill/raise 与调度器开中断安全信号分发 |
| 定时器 | 进程级/任务级内核定时器 ProcessTimer | ✅ | 零堆分配静态管理，支持相对/绝对、单次/周期 (零漂移) 定时，支持 POSIX 信号、IPC 通知与事件唤醒，与 SysTick 和 Tickless 深度协同，任务退出自动级联回收 |
| 内存管理 | TLSF 实时内核堆分配器 KernelHeap | ✅ | $O(1)$ 分配与释放 (<2μs)，384 个独立分箱，物理双向边界标记即时合并，精确内存记账，全堆物理链表完整性校验 |
| 内存管理 | FastRAM 8 字节对齐与高速 RAM 优化 | ✅ | `memory_attributes.hpp` 强制 TCB/VNode 8 字节对齐，适配 Cortex-M LDRD/STRD 与 DTCM/CCMRAM |
| 内存管理 | MemoryPool (O(1) 固定块分配器) | ✅ | 空闲链表，边界检查，双重释放检测 |
| 内存保护 | MPU Sub-Region Disable (SRD) 硬件栈哨兵 | ✅ | 4KB 区域切分 8×512B 子区域，禁用 subregion 0 实现零内存浪费的硬件栈溢出防御 |
| 内存保护 | AArch64 MMU + VAS | ✅ | 4级4KB页表管理 (`arch/arm/cortex-a/mmu/mmu_manager.cpp`)、PTE位域与MAIR配置、虚实转换、权限修改与递归回收，支持 QEMU virt 目标与 CI 构建测试 |
| 存储 | VFS (VNode 多态) + RamFS + ProcFS | ✅ | open/read/write/close/lseek/ioctl 完整接口，路径遍历防护，caller 能力校验（跨信任域 IPC：fail-closed、内核特权旁路、Device 能力 rights 匹配、撤销即时生效），8KB M0+ 目标自适应缩容 |
| 存储 | LittleFS + PhotonCache (LRU 页缓存) | ✅ | 掉电安全日志式文件系统，8 槽 LRU 缓存，脏页延迟写，3 次重试 |
| 存储 | SoftBus (UART RPC 总线) | ✅ | 有 `.cpp` 实现，非 M0+ 目标编译时包含，带凭证验证 |
| 网络 | 可插拔链路层 LinkLayer 与 L4 ProtocolRegistry | ✅ | `net/link_layer.hpp` 抽象 L2 网卡设备 (`NetDevice`)、旁路嗅探 (`ILinkTap`)、准入过滤 (`ILinkFilter`) 与 L2 协议分发 (`ILinkProtocolHandler`)；`net/protocol_registry.hpp` 提供零堆分配 L4 协议解复用注册表 (`IProtocolHandler`)；lwIP、分布式软总线 (UDP 8899)、BLE HCI/L2CAP (ATT/SMP)、包捕获 (`PacketCapture`) 与 NIDS/防火墙均作为可插拔链路/协议注册，消除驱动与协议互相穿透 |
| 网络 | lwIP 2.x 全栈 (IPv4/TCP/UDP/ICMP/ARP/DHCP) | ✅ | Socket + Netconn 双 API，`LWIP_TCPIP_CORE_LOCKING` 核心锁 |
| 网络 | 以太网驱动 (StellarisEth, LM3S6965) | ✅ | 独立 RX/TX 互斥锁，4 字节对齐 memcpy，异常包 FIFO 排空 |
| 网络 | 防火墙 FirewallEngine | ✅ | 规则匹配 (IP+Port) + 流量整形 (抗 DDoS) + Shell 命令 + Lua 绑定 |
| 网络 | 数据包捕获 PacketCapture | ✅ | `/dev/pcap0` 字符设备，BPF 风格过滤器，Wireshark .pcap 格式 |
| 网络 | 网络扫描 NetworkScanner | ✅ | 端口/主机/服务/漏洞 4 模块，TaskNotify Worker 池，Lua `aurora.scan.*` 绑定 |
| 网络 | 分布式软总线 DistributedSoftBus | ✅ | HMAC-SHA256 挑战应答 + 防重放 + 能力白名单 + LRU 路由表 + DDoS 限速 |
| 安全 | Secure Storage HAL (密钥供应) | ✅ | `hal/secure_storage_hal.hpp` 抽象 + `secure_storage_stub.cpp` 弱符号 fail-closed；miband8 从 customer OTP 读取每设备唯一 SoftBus 密钥，未烧录时拒绝返回（`#error` 已移除） |
| 网络 | BLE 协议栈与安全中枢 | ✅ | 板级 UART 中断喂数 (feed_rx_byte/feed_rx_bytes) + NimBLE Host 桥接 (NimbleBridge)，H4 状态机驱动 ACL/Event 解析，连接状态机 + GATT + Ed25519 签名验签；BleStealth / BleIDS / BleMitmDetector / GattAuditor 全链路通电联动 |
| 网络 | BLE 真实硬件驱动路径 | ✅ | `hal_ble_impl.cpp` 把 HalBle 抽象映射为 HCI Command；`hci_packet.hpp` 编解码 + `hci_event_dispatch.hpp` 统一分发 Event (连接/断开/广播) 与 ACL (ATT发现风暴/未授权写/SMP弱配对降级)；`hci_uart_transport.cpp` H4 UART 支持批量喂数与收发异常统计；打通 miband8 UART1 中断与全套单元测试 |
| 网络 | 局域网隐身伪装 StealthIdentity | ✅ | MAC OUI 厂商欺骗 + DHCP 主机名伪装 + DHCP Option 55 指纹伪装，Kconfig 可选 7 种身份预设 |
| 网络 | BLE 隐身伪装 BleStealth | ✅ | GAP Flags 隐藏 (不可发现) + iBeacon 制造商数据伪造 (Apple 0x004C)，Kconfig 可选 4 种 Apple 外设预设 |
| 网络 | WiFi 安全审计 WirelessIDS | ✅ | 5 模块 header-only 完整；USB 驱动与监控任务 .cpp 已合入 CMakeLists.txt SOURCES 并参与编译，支持 Lua 绑定与单元测试 |
| 安全 | 嵌入式 NIDS (网络入侵检测) | ✅ | `security/ids/` 5 模块 header-only：Aho-Corasick 特征匹配 + 流量基线 + 协议异常 + 告警管理；检测端口/主机扫描、SYN 洪水、ARP 欺骗、DNS 隧道、畸形包/分片/TCP 标志位扫描、载荷特征、基线离群点；经 ethernetif 收发钩子观察流量，`/proc/ids` 状态节点，联动 SecurityMonitor，含 9 个单元测试 |
| 安全 | 主机入侵检测 HIDS | ✅ | `security/hids/` 6 模块 header-only：文件完整性（FNV-1a 哈希）+ 任务行为监控（栈溢出/终止）+ 权限审计（CSpace grant）+ Rootkit 扫描（堆魔数/函数序言）；复用 CSpace/Scheduler 金丝雀/TLSF 魔数，`/proc/hids` 状态节点 + 低优先级监控任务，联动 SecurityMonitor，含 8 个单元测试 |
| 安全 | 自动响应系统 | ✅ | `security/response/` 5 模块 header-only：自动封禁（动态防火墙规则）+ 隔离（任务挂起/设备封禁）+ 取证快照（内存+流量）+ 响应策略引擎；按严重度执行封禁/隔离/快照策略，`/proc/response` 状态节点 + 低优先级响应任务轮询 NIDS/HIDS 告警，联动 SecurityMonitor，含 10 个单元测试 |
| 系统调用/安全 | 系统调用特权校验与地址空间强隔离 SyscallValidator | ✅ | 严格区分内核与用户特权级，内核 Data/BSS/Heap/Flash 仅限内核特权访问；用户任务限制在用户栈/堆与映射 MMU 页，16MB 长度上限防 DoS |
| IPC/安全 | IPC (seL4 风格 Endpoint) + 阻塞状态语义 + PIP | ✅ | 明确 Blocked 挂起语义，优先级有序等待队列杜绝队头阻塞，同步 IPC 优先级继承协议 (PIP) 与应答/撤销自动恢复；阻塞方挂起时内核记录其异常帧返回槽，唤醒时把终态 (Ok/Timeout/Interrupted/ReceiverDead) 与真实 sender_id 投递回去，`LM3S6965` QEMU `selftest` 覆盖该往返 |
| IPC/安全 | 能力空间 CSpace (16 槽位硬件位图加速) | ✅ | uint16_t 位图管理，CTZ $O(1)$ 快速分配，设备铸造与删除严格同步 occupied_mask，任务销毁自动级联清理 |
| IPC/安全 | 安全监控 SecurityMonitor | ✅ | 心跳监考 + 看门狗联动 + 堆压力检测 + 栈溢出计数 |
| IPC/安全 | 看门狗管理 WatchdogManager | ✅ | 80% idle 阈值喂狗，弱符号透明接入调度循环 |
| IPC/安全 | 系统调用审计 AuditEngine | ✅ | 128 槽环形缓冲 + 规则引擎 + `/proc/audit_log` |
| IPC/安全 | 安全启动 (Ed25519 + OTA) | ✅ | Ed25519 验签 + A/B 双分区断电安全，4 字节对齐边界越界防护，生产构建 `#error` 强制真实密钥 |
| 显示 | 帧缓冲 + 脏区域渲染 | ✅ | set_pixel/fill_rect 自动标记脏矩形，flush 只刷新变动区域 |
| 显示 | OLED 驱动 (Mock) | ✅ | SPI 接口框架 + 窗口化局部更新协议，无真实 SPI/DMA |
| 显示 | SSD1306 驱动 (I2C OLED) | ✅ | 0.96" 单色 128×64 SSD1306 I2C 屏真实驱动，复用 `II2cHal`，页式显存 + 脏页刷新，内嵌 5×7 字模，零动态分配 |
| 显示 | ST7789 驱动 (MiBand) | ✅ | 完整初始化序列 (RGB565/MADCTL/时序/Gamma/反相) + DMA 路径 (WFI 替代忙等) + 硬件复位/偏移/亮度/休眠，板级 Apollo3 IOM SPI/GPIO HAL 已打通；待真机验证 |
| 显示 | Renderer2D 2D 引擎 | ✅ | 基本图元、Scissor 裁剪、`blend_pixel` Q8 混色，支持 UTF-8 解码、1bpp/4bpp 抗锯齿字形、`FontDef`/`.afont` 渲染与 `font5x7` ASCII 等比回退 |
| 显示 | 中文与 4bpp 抗锯齿字体管线 | ✅ | `drivers/display/bitmap_font.hpp`（`decode_utf8`、稀疏 `UnicodeGlyphEntry` 二分查表、`MemoryFontSource`、`StreamFontSource` `.afont` O(log N) 按需寻址与静态 LRU 缓存、`FallbackFontSource`）、`ui/vfs_font_reader.hpp` 与 `scripts/gen_font.py` 打包工具 |
| 显示 | RGB565 高斯模糊（软 GPU 算子） | ✅ | `drivers/gpu/gaussian_blur.hpp`：Q16 定点真高斯核 + 二项式近似核、可分离卷积、ROI 原地模糊与 clamp-to-edge；经 `GpuOpcode::GaussianBlur` 接入 `SoftGpuDevice`，工作缓冲由调用方借用，全程无浮点、零动态分配、BSS 零增长 |
| 显示 | UI 毛玻璃与条带内模糊 | ✅ | `ui/blur_ops.hpp` 条带安全 `UI::blur_rect`（ROI 须完整落在 damage ∩ band 内，否则拒绝以避免接缝）；`ui/widgets/blurred_backdrop_view.hpp` 离屏整块模糊 + 按可见行 blit，跨带无接缝；`Renderer2D` 零改动、零静态大数组 |
| virtio | virtio-blk 块设备 `/dev/vda` | 🚧 | `drivers/virtio/`（virtio-mmio modern v2 传输 + split virtqueue 轮询模式）实现 `BlockDevice` 契约（512B 扇区、部分扇区读-改-写），`disktest` 板上写读校验 + QEMU 串口断言；仅 qemu_rv32_virt / qemu_aarch64_virt，LittleFS 挂载未做 |
| virtio | virtio-net 网卡 | 🚧 | `net/virtio_net.*` 实现 `NetDevice` 契约接 lwIP（RX 轮询任务 + DHCP 获取 IP），未接 PacketCapture/Firewall 过滤链；轮询模式无 IRQ（PLIC/GIC 注册框架为后续项）；仅 QEMU 验证 |
| virtio | virtio-gpu 显示后端 | 🚧 | 与 OLED-Mock 同契约（set_window/write_patch）接入 `g_fb.flush`，1-bit 单色→B8G8R8X8 整数放大 scanout（128×64→512×256），`gputest` 扫描出自检 + `display oled|gpu` 运行时切换；2D only，无 virgl 3D |
| 输入 | 触摸手势引擎 GestureRecognizer | ✅ | 统一事件抽象，支持连续拖拽 (DragStart/Move/End)、三击 (TripleTap)、边缘滑动手势 (SwipeEdge) 与动态灵敏度阈值自适应 |
| 输入 | 汇顶 GT316 电容触控驱动 | ✅ | 真实硬件驱动 (`drivers/input/gt316_driver.hpp`)，基于 Apollo3 IOM I2C1 (400kHz) 与边沿中断，完整实现设备探测/坐标翻转/校验和防抖，通过单元与板级集成测试 |
| 电源 | 5 级功耗管理 (ACTIVE→DIM→IDLE→SLEEP→CRITICAL) | ✅ | 固件实际状态机 (`kernel/core/power/power_manager.hpp`)，联动 30/15/1/0fps 帧率，含抬腕唤醒与 BLE 状态绑定 |
| 电源 | 充电管理 | ✅ | 电池状态机 (DISCHARGING/PRE_CHARGE/FAST_CHARGE/CHARGE_DONE/FAULT) |
| 时钟 | 电池供电 RTC 设备 API `rtc_driver.hpp` | ✅ | `IRtcDriver` 抽象 + `BrokenDownTime`/`RtcError` 语义 + 共用日历工具（闰年/月天数/ISO 星期/日期合法性/1-4°C 定点换算）。显式错误码而非 bool：区分「总线上没有芯片」（可降级）与「芯片在但晶振停了」（必须重新对时），二者对闹钟类终端处置相反 |
| 时钟 | Maxim DS3231 I2C RTC 驱动 `ds3231_driver.hpp` | ✅ | 00h-06h 单次突发读（防跨秒进位拼出 23:59:60）、BCD 半字节脏值校验、12/24 小时制完整解码（12 AM→0 / 12 PM→12）、世纪位、OSF/EOS 停振上报 `kTimeNotValid`、10 位二进制补码温度 (0.25°C)、对时顺带清停振标志并强制 EOSC=0（保证拔充电线后电池供电下晶振不停）。**已知限制**：未实现 DS3231 硬件闹钟 (07h-0Dh)，闹钟调度走 ProcessTimerManager；真机 HIL 未验证 |
| 时钟 | 闹钟领域逻辑 `apps/clock/` | ✅ | 三模块纯逻辑、零堆分配、无内核依赖，host 侧可完整测试。`alarm.hpp` 闹钟模型（一次性/每日/星期掩码重复）与触发点推算，含跨月跨年闰日处理与贪睡；`alarm_store.hpp` 32 字节定长二进制 + FNV-1a 校验，损坏/版本不符一律拒绝且**不污染已有状态**；`rtc_clock.hpp` 三态时间源（kRtc/kTick/kNone × kTrusted/kUntrusted/kDegraded）。**核心不变量：绝不静默降级**——RTC 失效只上报不兜底，避免系统在用户无感的情况下退化成「重启即失忆」；空星期掩码的闹钟在入口即拒绝，杜绝「已启用却永不响」的幽灵闹钟。**已知限制**：调度适配器（接 ProcessTimerManager）、BLE 对时通道与 VFS 落盘未包含，真机 HIL 未验证 |
| 传感器 | 传感器框架 (Zephyr 风格) | ✅ | SensorDriver 抽象，HeartRateSensor (模拟 75 BPM)，Accelerometer |
| 传感器 | BHI260AP 加速度计真实 I2C 读取 `bhy2_driver.hpp` | 🚧 | BHY2 主机接口协议层（寄存器映射/CONFIG_SENSOR 命令包/FIFO 字节流解析，常量源自 Bosch BHY2-Sensor-API v1.6.0）；`AccelerometerSensor` 数据优先级：mock 注入 → 真实 I2C → 返回 false（已移除假 1g 兜底）。**已知限制**：BHI260AP 须有固件（flash 自举或主机上传）才产出数据，固件上传为后续任务；passthrough 帧按 1 LSB=1mg 解释待真机标定；真机 HIL 未验证 |
| 射频 | 频谱传感器抽象 `spectrum_sensor.hpp` | ✅ | `ISpectrumSensor` 接口 (init/sweep/set_freq_range/功率上下电) + Q8 定点功率类型，附 `MockSpectrumSensor` 可编程注入器 |
| 射频 | 异常信号检测 `rf_analyzer.hpp` | ✅ | 逐分箱噪声底 EMA + 绝对偏差，检测 AboveNoiseFloor/AbsoluteHigh/SuddenBurst/WidebandRise 四类异常，宽带压制优先输出 |
| 射频 | 干扰信号识别 `jamming_detector.hpp` | ✅ | 组合复用 RfAnalyzer，跨帧环形缓冲识别 ContinuousWave/Narrowband/BroadbandNoise/SweepingChirp/Pulsed 五类物理层干扰，含中心频率/带宽/置信度，上报告警由调用方决定 |
| 射频 | 频谱守护引擎 `spectrum_monitor.hpp/.cpp` | ✅ | 组合传感器 + 分析器 + 干扰检测器，告警环形缓冲 + `/proc/rf_spectrum` ProcFS 节点 + `NullSpectrumSensor` 默认传感器，高严重度异常/干扰经冷却去抖后联动 SecurityMonitor，`create_spectrum_monitor_task()` 启动低优先级守护任务，已接入 CMakeLists |
| 传感器 | 健康算法 (PPG 滤波 + 计步 + 活动识别) | ✅ | 滑动窗口 + 中值预滤波 + 动态 IIR 低通（按活动态切换 α），自适应基线校准计步 + 能量二次校验，活动状态识别 (静止/行走/跑步/睡眠) 含睡眠置信度计数与缓冲退出 |
| UI | 页面栈与转场引擎 ScreenNavigator | ✅ | Push/Pop/Replace/PopToRoot/PopTo，8 向推拉/覆盖转场动画，定点缓动 (Ease-Out) 平滑减速，边缘滑动返回 (SwipeBack)，NavigationListener 页面生命周期感知 |
| UI | 交互目标捕获与手势拦截 | ✅ | UiManager 树状递归命中测试 find_view_at、触控目标捕获 capture_touch、ViewGroup 级 on_intercept_gesture 手势拦截、IGestureFilter 全局手势过滤 |
| UI | 现代可穿戴控件族 (Widgets) | ✅ | Toggle 开关 (SwitchView)、Scissor 裁剪滚动容器 (ScrollView)、RGB565+ChromaKey 关键色抠图图像 (ImageView)、模态弹窗 (DialogView)、UTF-8/4bpp 多对齐文本 (TextView：`set_font`/`set_font_source` 支持中英混排，`NotificationOverlayView` 同步支持 `set_font_source`)、圆角抗锯齿按钮与进度条 (Button/ProgressBar/ArcProgress/SliderView) |
| UI | QuickJS / Lua 声明式 UI 绑定与动态表盘 | ✅ | `apps/js_ui_binding.hpp` 与 `apps/lua_ui_binding.cpp` 对齐暴露 `aurora.ui.*` 控件树构建、事件监听、页面栈导航 (`set_root_view`/`navigator_push`/`navigator_pop`/`navigator_pop_to_root`)，严格执行 `attached` 所有权移交与 `gc_mark` 自捕获闭包环路回收；配 `DynamicWatchFaceScreen` (Lua) 与 `DynamicJsWatchFaceScreen` (QuickJS) 动态表盘宿主 |
| UI | 表盘 Complication 引擎 | ✅ | 数据驱动 UI，预定义心率和计步回调（数据变化时才触发局部重绘） |
| 运行时 | Lua 5.4.6 独立私有堆 LuaHeap | ✅ | 32KB 独立 TLSF 私有池，8 字节紧凑头部与就地扩容，GC 抖动零污染内核堆 |
| 运行时 | ELF 动态加载器 | ✅ | ARM Thumb ELF 加载，地址回绕校验，W^X 保护，MPU 沙盒 |
| 运行时 | 应用生命周期 ACB | ✅ | FOREGROUND/BACKGROUND/SUSPENDED 状态机，动态优先级调整 |
| 运行时 | 意图引擎 IntentEngine (legacy) | ✅ | 基于传感器步数规则决策，自动提升/降级健身应用优先级 (`ai/intent_engine.hpp`) |
| AI 运行时 | February 意图引擎 (EventBus + 规则表 + 唤醒词门控) | ✅ | 传感器驱动 (步数/心率/电量) + 文本规则匹配，CooldownGate + LevelLatch 防抖，经 EventBus 发布意图 |
| AI 运行时 | February Planner (固定深度规划器) | ✅ | 单意图 → 有序动作序列 (≤4 步)，静态 PlanRule 表，`set_rules()` 运行时替换，零堆分配 |
| AI 运行时 | February Persona (人格/语音) | ✅ | 固定回复模板 + 4 种语调 (Calm/Friendly/Professional/Minimal)，负责语音文本输出 |
| AI 运行时 | February SoftBus (跨设备传输) | ✅ | 二进制意图帧编解码 + 传输适配层 + OpenHarmony 适配器；`DistributedSoftBus` 对入/出站 `0xFB02` 帧强制执行 HMAC-SHA256 验签与按 `peer_id` 防重放，远程意图可让渡给本地处理 |
| AI 运行时 | February PeerTable + 板级绑定 | ✅ | 固定容量对等节点表 (last-seen/TX-RX/会话)，`board_bind.hpp` 10 行完成板级接入；`ai/february/Kconfig` 已接入根 `Kconfig` 并与 `config.hpp` 宏同源裁剪 |
| AI 运行时 | February 外接大模型 API (`llm_*.hpp` + `scripts/llm_proxy.py`) | ✅ | 零堆 OpenAI 兼容 Chat Completions 客户端（含嵌套感知零堆 JSON 编解码、防 CRLF 注入 HTTP/1.1 + chunked 解码、lwIP Socket TCP 传输与 UART/BLE CRC32 帧代理传输）；配套零依赖本地 TLS 转发脚本 `scripts/llm_proxy.py`（支持 OpenAI/DeepSeek/Ollama/离线 Mock），Kconfig 默认对窄 SRAM 板关闭，通过 `AURORA_KCONFIG_OVERLAY=config/presets/mps2-an500-llm-agent.config` 一键启用 |
| AI 运行时 | February 系统级高权限 Agent (`agent_*.hpp`) | ✅ | 策略模式工具注册表 + 有界 ReAct 多步循环 + 本地规则优先回退 (`ask_assistant`)；16 个内置系统工具（只读遥测/内存/任务/VFS/节点/CSpace/审计、服务控制通知/DND/电源/App/SoftBus、高危 `task_kill`/`vfs_write`/`fw_control`/`sys_reboot`）；强制分级 `AgentCap` 能力位图、可选内核 `CSpace` 能力门控、高危操作一次性确认令牌与 `AuditEngine` 审计闭环，接入 `aurorash` `ai`/`agent` 命令 |
| AI 运行时 | February 固件集成状态 | ✅ | 经 `ai/february/firmware_bridge.hpp`（运行时传输回调绑定，无 ODR 违例）编入 `lm3s6965-qb` (`apps/kernel.cpp` + `apps/net_app.cpp`) 与 `miband8` (`apps/watch/watch_app.cpp`) 系统服务主循环，打通传感器采集、`NotificationCenter` 通知浮层、`PowerManager`、`AppControlBlock` 与 `DistributedSoftBus` (`0xFB02` 鉴权二进制意图帧单播/广播收发与节点发现) 闭环 |
| 移植 | Cortex-M3 (LM3S6965, QEMU) | ✅ | 主 HIL 平台，完整可运行 |
| 移植 | RISC-V RV32 (QEMU) | ✅ | 独立异常向量，完整可运行 |
| 移植 | Cortex-M0+ (Nucleo-L031K6) | ✅ | 8KB SRAM / 64KB Flash 极简优化适配，BSS 精简至 4.8KB，稳固运行 Shell 与 VFS |
| 移植 | Cortex-M4F (MiBand 8) | 🚧 | `apps/watch/miband_main.cpp` `kernel_main` → `miband_kernel_main()` 完整启动链路：时钟树初始化、UI 渲染线程 + 传感器/BLE 守护线程 + Idle 线程、SysTick 1ms tick、首次上下文切换进入调度器；**CI 按 Apollo3 实际容量门禁（576KB Flash / 384KB SRAM），当前 BSS ≈ 105KB（107920 B），余量充足**；Kconfig 陈旧产物问题见 `DOCS/KNOWN_ISSUES.md` §1/§4b |
| 移植 | Cortex-M7 (QEMU MPS2+ AN500) | ✅ | `qemu_mps2_an500` 目标：ARMv7E-M + FPv5-SP 硬浮点 ABI（CPACR/FPCCR 早期使能 + 惰性压栈上下文切换）、32B line I/D-Cache 冷启动使能、CMSDK APB UART 驱动、4MB SSRAM 链接脚本；CI 串口断言门禁（`-M mps2-an500 -cpu cortex-m7`，需 QEMU ≥ 8.0）；**仅 QEMU 仿真验证，无真机目标** |
| 服务 | 通知中心 NotificationCenter (`services/notification/`) | ✅ | 优先级堆队列 + **满队列 `critical`/`call` 抢占淘汰保底** + BLE TLV 解析 + `INotificationOverlay` 依赖倒置；已从 `experimental/apps/` 毕业并端到端接入 MiBand 8 固件与 February AI `FirmwareBridge`（`NotificationOverlayView` 经 `OverlayRootView` 叠加，banner/fullscreen 分权手势） |
| 实验性 | NFC 卡模拟 | 🚧 | 控制器抽象，有 .cpp 实现 |
| 驱动 | 摄像头子系统 (OV2640 / OV7670 / Mock) | ✅ | `ICameraHal` 硬件抽象、OV2640 SCCB 探测与 DSP 缩放/特效寄存器表、VFS `/dev/video0` 节点与 IOCTL 集、乒乓双缓冲 DMA、SMPTE 8 色彩条/动态小球 Mock 驱动 |
| 实验性 | SoftGPU (experimental/soft_gpu_device) | ❌ | `experimental/` 下源存在，无 CMake 目标；稳定版软 GPU `drivers/gpu/soft_gpu.cpp` 已编入固件（见根 CMakeLists.txt SOURCES） |
| 实验性 | GUIX 图形框架 | 🚧 | 窗口合成器 + 多态窗口 + 脏矩形差量合并 + 2D光栅化原语 + Widget 控件树；仅参与 host 测试编译，未入固件 |
| 实验性 | WiFi 驱动 (RTL8187L/RTL8812AU) | 🚧 | 驱动已实现，缺物理 USB 硬件 |
| 工程 | 主机单元测试 | ✅ | 983 个 GoogleTest + SdkContractSync 契约一致性校验（ctest 共 984 项；新增 14 项 February 外接大模型 API / 高权限系统 Agent / `0xFB02` 鉴权防重放与单次发包回归测试，含 3 项 `SchedulerTest` 临界区原子性/`sleep_ms` 回归测试、13 项 `VfsAudit*` VFS/RamFS/ProcFS/PhotonCache/LittleFS/SoftBus P0-P2 修复回归测试、8 项 `BitmapFontTest` UTF-8/4bpp 抗锯齿/VFS `.afont` 按需查表/LRU 缓存与分带一致测试、5 项网络分层 LinkLayer/ProtocolRegistry 解耦测试与 18 项 QuickJS 声明式 UI 控件树测试；含 18 项高斯模糊算子/软 GPU 命令测试、11 项 UI 渲染管线模糊测试、11 项安全负向测试、February AI 框架端到端/可靠性/SoftBus/LLM/Agent 集成测试、通知浮层与根容器测试与 I2C 总线串行化测试，`ctest -R February` 可单独运行） |
| 工程 | CI/CD (GitHub Actions) | ✅ | 28 jobs：6 目标固件构建 (LM3S6965 / RV32 / M0+ / MiBand8 / AArch64 / Cortex-M7) + 单元测试（64 位阻塞 + 32 位 bootstrap） + 安全负向测试 + ASAN+UBSAN + TSAN 并发检测 + clang-tidy + cppcheck + CodeQL 跨文件数据流分析 + clang-format 增量门禁 + 编译告警棘轮 (`-Wall -Wextra` 全固件 + 主机测试，4/6 板已有基线，rv32/aarch64 暂为报告模式) + 覆盖率 ratchet + 模糊测试（PR 30s 冒烟 + 夜间 4 harness × 600s 长跑，corpus 跨运行缓存） + 性能基准 + 固件大小预算 (`config/size_budget.json` 按板硬限 + 段棘轮) + Kconfig 覆盖矩阵（net-off / Lua-on / QuickJS-off） + SDK 模板编译 + 启动镜像契约校验 + 合规基线 + 架构依赖方向扫描 + gitleaks 密钥扫描 + Release；QEMU 串口断言与 HIL 脚本内置于各 QEMU 构建 Job，HIL 为 QEMU 仿真验证 |
| 工程 | 性能度量 Metrics (DWT) | ✅ | DWT 采样 + QEMU 基准测试套件 (benchmark_runner.py 自动化采集 ProcFS 指标输出 benchmark_report.md) |

---

## 快速开始

### 🛠️ 环境准备

| 工具 | 说明 |
|------|------|
| `arm-none-eabi-gcc` / `arm-none-eabi-g++` | ARM GNU Toolchain |
| `gcc-riscv64-unknown-elf` | RISC-V GNU Toolchain (可选) |
| `CMake` >= 3.20 | 构建系统 |
| `Make` / `Ninja` | 构建后端 |
| `QEMU` | qemu-system-arm + qemu-system-misc |
| `Python 3` + `kconfiglib` | Kconfig 配置生成 |

```bash
pip install kconfiglib
```

### 🚀 构建并运行 (LM3S6965, QEMU)

```bash
git clone --recursive https://github.com/jencaoking/auroraOS.git
cd auroraOS

# 生成 Kconfig 配置
python scripts/genconfig.py

# 构建
mkdir build && cd build
cmake -DBOARD=lm3s6965-qb ..
make -j8

# 在 QEMU 中运行
qemu-system-arm -M lm3s6965evb -nographic -kernel auroraOS.elf
```

启动后进入 `aurora>` 终端，支持 `help`、`ps`、`free`、`cat`、`ifconfig`、`ping`、`udpsend` 等命令。

### ✅ QEMU 串口断言（关键路径门禁）

CI 不再只检查 `aurora> ` 提示符是否出现，而是按目标逐条核对启动日志。期望清单位于 `scripts/qemu_expectations/<target>.txt`，支持三种指令：

```text
CHECK-SUCC: <必须出现的日志>     # 启动横幅、MPU、VFS、网络、显示、capability、selftest ...
CHECK-FAIL: <必须不出现的日志>   # FATAL / panic / HardFault / selftest FAIL
SEND: <shell 命令>               # 先驱动 shell 再匹配后续输出
```

`scripts/qemu_log_check.py` 会自行启动 QEMU（TCP serial），逐条打印 PASS/FAIL，未命中时回显期望文本与实际日志尾部，任一条不符即非零退出：

```bash
# 启动 QEMU、驱动 shell 并断言（示例：LM3S6965）
python3 scripts/qemu_log_check.py --target lm3s6965-qb \
  --elf build/auroraOS.elf --qemu qemu-system-arm \
  --machine lm3s6965evb --cpu cortex-m3 --port 1230 --out boot.log

# 复检一份已捕获的日志（CI 的 AArch64 bootstrap 步骤用这种方式）
python3 scripts/qemu_log_check.py --target qemu_aarch64_virt --log boot_aarch64.log
```

### 🧭 架构依赖方向检查

`scripts/check_arch_layers.py` 把 `AGENTS.md` §5/§42 的"禁止反向依赖"变成可执行门禁：解析仓库自有源码的 `#include`，映射到应用/服务/子系统 API/kernel/HAL/驱动层，校验 kernel → ui/apps/net/drivers/experimental、drivers → apps、stable → experimental、vfs → apps、net → ui、通用上行依赖以及 include 环。违规输出含文件、行号、include 目标与违反的规则；例外必须在 `scripts/arch_layers_allowlist.txt` 中逐条写明 `reason:`。

```bash
python3 scripts/check_arch_layers.py --repo-root . --report arch_layers_report.txt
```


### 🎛️ Kconfig 覆盖配置（可选）

板级默认只覆盖配置空间的一个点。`-DAURORA_KCONFIG_OVERLAY` 可在板级默认之上叠加一份 `.config`，用于裁剪或验证非默认特性；直接传 `-DCONFIG_*` 缓存变量会被 CMake 拒绝（Kconfig 是唯一配置源）：

```bash
mkdir build-netoff && cd build-netoff
cmake -DBOARD=lm3s6965-qb \
  -DAURORA_KCONFIG_OVERLAY=../config/presets/lm3s6965-net-off.config ..
make -j8
```

仓库自带三个 CI 使用的预设：`config/presets/lm3s6965-net-off.config`（关闭网络栈）、`mps2-an500-lua-on.config`（启用通用 Lua 路径）、`miband8-no-quickjs.config`（关闭 QuickJS）。

### 🔧 构建其他目标

```bash
# RISC-V RV32
cmake -DBOARD=qemu_rv32_virt -DCMAKE_TOOLCHAIN_FILE=../config/toolchain_rv32.cmake ..
make -j8
# virtio 设备（-device 声明顺序 net→blk→gpu 与 board.h 槽位常量耦合；缺设备时驱动 fail-safe 跳过）
dd if=/dev/zero of=vd0.img bs=1M count=8
qemu-system-riscv32 -M virt -nographic -kernel auroraOS.elf \
  -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
  -drive id=vd0,file=vd0.img,if=none,format=raw -device virtio-blk-device,drive=vd0 \
  -device virtio-gpu-device
# shell 自检：disktest（块设备写读校验）/ gputest（GPU 扫描出）/ display oled|gpu（显示后端切换）

# Cortex-M0+ (Nucleo-L031K6)
cmake -DBOARD=nucleo_l031k6 -DCMAKE_TOOLCHAIN_FILE=../config/toolchain.cmake ..
make -j8

# MiBand 8 (Apollo3 M4F)
cmake -DBOARD=miband8 -DCMAKE_TOOLCHAIN_FILE=../config/toolchain_miband.cmake ..
make -j8

# AArch64 (QEMU Virt, 实验性)
cmake -DBOARD=qemu_aarch64_virt -DCMAKE_TOOLCHAIN_FILE=../config/toolchain_aarch64.cmake ..
make -j8
# virtio 设备参数与 RV32 相同（-device 顺序 net→blk→gpu）
qemu-system-aarch64 -M virt -cpu cortex-a53 -nographic -kernel auroraOS.elf \
  -netdev user,id=n0 -device virtio-net-device,netdev=n0 \
  -drive id=vd0,file=vd0.img,if=none,format=raw -device virtio-blk-device,drive=vd0 \
  -device virtio-gpu-device

# Cortex-M7 (QEMU MPS2+ AN500, 需 QEMU >= 8.0)
cmake -DBOARD=qemu_mps2_an500 -DCMAKE_TOOLCHAIN_FILE=../config/toolchain.cmake ..
make -j8
qemu-system-arm -M mps2-an500 -cpu cortex-m7 -nographic -kernel auroraOS.elf
```

### 🧪 构建并运行主机单元测试

```bash
cmake -S tests -B build_tests -DCMAKE_BUILD_TYPE=Debug
cmake --build build_tests -j
ctest --test-dir build_tests --output-on-failure
```

本地门禁自检（不依赖固件构建）：

```bash
python scripts/size_budget.py --self-test
python scripts/verify_boot_image.py --self-test
python scripts/warning_gate.py --self-test
```

### 🚀 构建并运行主机性能基准

独立于 `aurora_tests` 的微基准目标，不注册到 CTest，因此不影响单元测试的通过判定：

```bash
cmake -S tests/bench -B build_perf -DCMAKE_BUILD_TYPE=Release
cmake --build build_perf -j
./build_perf/aurora_perf_bench --csv perf-results.csv
```

覆盖调度器就绪队列/选路、IPC 收发与 call/reply、capability 查找、TLSF 堆分配；输出每操作中位耗时（ns/op）与 ops/sec。CI 的 `perf-bench` job 会把同一份 CSV 写入 job summary 并上传 artifact，首版不设硬性阈值（设阈值方法见工作流注释）。

### ⚙️ 持续集成流水线 (CI/CD 28 Jobs)

GitHub Actions 工作流包含 28 个独立 Job，保证多架构固件与算法质量：

| 分类 | Job 名称 | 触发与验证目标 | 门禁性质 |
| :--- | :--- | :--- | :--- |
| **固件构建** | `build-lm3s6965` | TI LM3S6965 (Cortex-M3) 固件 + 启动镜像契约校验（分区表/头部/签名/载荷一致性） + QEMU 串口断言（横幅/MPU/VFS/网络/显示/watchdog/capability/ping 失败路径/selftest） + HIL 脚本测试 (QEMU 仿真，非真机在环) | 阻塞门禁 |
| | `build-rv32` | RISC-V RV32IMAC (QEMU Virt) 固件编译 + QEMU 串口断言（同一套关键路径期望清单 + virtio-net/blk/gpu 设备断言与 `disktest`/`gputest` 板上自检、DHCP 获取 IP） | 阻塞门禁 |
| | `build-miband8` | 小米手环 8 (Ambiq Apollo3 Blue / M4F) 固件编译 + 576KB Flash / 384KB SRAM (BSS) 检查 | 阻塞门禁 |
| | `build-m0plus` | ST Nucleo-L031K6 (Cortex-M0+) 固件编译 + 64KB Flash / 8KB SRAM 资源检查 | 阻塞门禁 |
| | `build-aarch64` | QEMU AArch64 Virt (ARMv8-A, 实验性) 固件编译 + QEMU 串口断言（bootstrap 观察期，启动步骤非阻塞；挂 virtio-net/blk/gpu 设备） | 阻塞门禁（构建） |
| | `build-cortex-m7` | QEMU MPS2+ AN500 (Cortex-M7, ARMv7E-M + FPv5-SP) 固件编译 + QEMU 串口断言 | 阻塞门禁 |
| | `kconfig-matrix` | Kconfig 覆盖矩阵：LM3S6965 net-off、MPS2 AN500 Lua-on、MiBand 8 QuickJS-off；逐项断言 overlay 生效并完成固件编译 | 阻塞门禁 |
| | `sdk-template` | 用 arm-none-eabi 工具链编译并链接 `sdk/template`，保证镜像到 SDK 的契约头自包含 | 阻塞门禁 |
| **质量与安全** | `unit-tests` | 957 个 GoogleTest 单元与集成测试 + SdkContractSync (`ctest` 共 958 项, 100% 通过) | 阻塞门禁 |
| | `unit-tests-32bit` | `-m32` ILP32 主机测试构建与运行，捕获指针/`size_t` 截断（bootstrap 观察期，非阻塞；首轮已发现并修复 LuaHeap 尺寸分级与 AArch64 MMU 移位两处 32 位缺陷，见 `DOCS/KNOWN_ISSUES.md` §5） | 观察期 |
| | `sanitize` | ASAN (AddressSanitizer) + UBSAN 运行时内存安全检查 | 阻塞门禁 |
| | `tsan` | ThreadSanitizer 并发数据竞争检测（调度器 / IPC / 互斥 PIP 主机测试，`setarch -R` 规避 ASLR 阴影内存冲突） | 阻塞门禁 |
| | `static-analysis` | `clang-tidy` 全固件源码静态检查，生成并归档诊断报告制品 | 报告归档 |
| | `cppcheck` | `cppcheck` 增量扫描本次变更的驱动与 OSAL 适配层源文件 | 阻塞门禁 |
| | `codeql` | `CodeQL` 跨过程/跨文件污点数据流分析（独立工作流 `codeql.yml`，`security-extended` 查询集；追踪 lm3s6965 固件 + 主机测试两棵源码树取证，覆盖单次构建编译不到的 `net/`、`services/` 与 `experimental/`），告警进入 Security 页并标注 PR，SARIF 上传前剔除 `3rdparty/`/`tests/`（同 cppcheck 抑制策略），另每周定时运行以跟上查询库更新 | 报告归档（Security 告警） |
| | `clang-format` | 仅对本次变更的 C/C++ 代码行做格式检查（增量门禁，排除 `3rdparty/` 与 `tests/`） | 阻塞门禁 |
| | `compiler-warnings` | 6 板级矩阵以 `-Wall -Wextra` 全量编译固件，`scripts/warning_gate.py` 对照 `config/warning_baseline/<board>.txt` 做告警棘轮：出现基线外的新告警即失败，只减不增；过滤 `3rdparty/`（AGENTS.md §26 禁止改第三方），仅统计 AuroraOS 自有代码。已有基线：lm3s6965 / nucleo_l031k6 / miband8 / qemu_mps2_an500；rv32 / aarch64 暂为报告模式 | 阻塞门禁（已有基线的板）/ 报告归档（尚无基线的板） |
| | `compiler-warnings-host` | 主机测试构建同样带 `-Wall -Wextra`，按平台选用 `host-tests-Linux.txt` / `host-tests-Windows.txt` 基线（`socklen_t` 在 `_WIN32` 下才 typedef 为 `int`，故两平台诊断集不同）；本 Job **不排除 `tests/`**，覆盖固件矩阵编译不到的测试桩与主机专用代码 | 阻塞门禁 |
| | `gitleaks` | 全历史密钥/凭据泄漏扫描（默认规则 + `.gitleaks.toml` 允许 vendored 依赖） | 阻塞门禁 |
| **度量与测试** | `coverage` | `gcovr` 代码覆盖率报告 + 行覆盖率 ratchet 门禁（`COVERAGE_MIN_LINE`，首轮后设基线激活） | 报告归档 |
| | `fuzzing` | LibFuzzer PR 冒烟：单进程按首字节 4 路分发 vfs/net/ipc/elf 四个靶子，30s，崩溃/OOM/超时制品即失败 | 阻塞门禁 |
| | `fuzz-nightly` | 夜间长跑（独立工作流 `fuzz-nightly.yml`，每日 03:17 UTC + 手动触发）：4 个 harness 拆 matrix 并行各 600s（可调），`AURORA_FUZZ_HARNESS` 锁定单靶子避免 4 片重复劳动，corpus 以 `fuzz-corpus-<target>-` 前缀跨运行缓存并裁剪至 20000 单元，崩溃制品上传 artifact（保留 90 天） | 阻塞门禁（夜间） |
| | `benchmark` | QEMU 中运行真实基准工作负载，自动化提取 ProcFS 延迟生成报告 | 报告归档 |
| | `perf-bench` | 主机微基准（独立工作流 `perf.yml`）：调度器选路/就绪队列、IPC 收发、capability 查找、TLSF 堆分配的 ns/op；结果写入 job summary 并上传 CSV artifact，首版仅记录不设硬阈值 | 报告归档 |
| | `firmware-size` | 跟踪全目标 Flash / RAM 段大小变动，并按 `config/size_budget.json` 执行按板硬限（linker MEMORY）与 text/data/bss 棘轮；PR 自动评论 | 阻塞门禁 |
| | `compliance-check` | 解析 `docs/compliance_baseline.md` 注解并逐条核验仓库合规基线 | 阻塞门禁 |
| | `arch-layers` | 扫描仓库自有源码的 `#include` 关系，按目录映射到应用/服务/子系统/kernel/HAL/驱动层，校验 AGENTS.md 禁止的反向依赖与 include 环；例外须在 `scripts/arch_layers_allowlist.txt` 写明理由 | 阻塞门禁 |
| **发布** | `release` | Git Tag (v*) 触发自动化打包全目标固件与 Release 发布（依赖全部阻塞门禁通过） | 自动化发布 |

---

## 核心架构

auroraOS 采用经典的**纵向分层 + 横向能力隔离**架构：自顶向下分为应用、内核、子系统（VFS/网络）、驱动、架构抽象、板级六层，层间仅通过明确定义的边界（系统调用、HAL 接口、Kconfig 裁剪）通信，严格禁止反向依赖（如内核不依赖应用或实验性代码，详见 `AGENTS.md` 架构边界约束）。下方给出分层全景图与关键的数据/控制流向。

```
                                        ┌─────────────────────────────────────────┐
                                        │              应用层  apps/               │
                                        │  Shell · Lua MiniProgram · ELF Loader   │
                                        │  February AI 运行时 · WatchFace 表盘     │
                                        │  AppLifecycle · DistributedSoftBus       │
                                        └───────────────────┬─────────────────────┘
                                                            │  ║ SVC / ECALL 系统调用边界 ║
                                                            │  (用户态 → 内核态 唯一入口)
                                        ┌───────────────────▼─────────────────────┐
                                        │           内核核心  kernel/               │
                                        │  调度: Scheduler(32级抢占)·FrameScheduler  │
                                        │  同步: MutexPI·Semaphore·MsgQueue·Signal │
                                        │  内存: KernelHeap·MemoryPool·MPU         │
                                        │  安全: IPC Endpoint·CSpace·AuditEngine   │
                                        │        SecurityMonitor·Watchdog         │
                                        └───────────────────┬─────────────────────┘
                                            ┌───────────────┼────────────────┐
                                            │               │                │
                              ┌─────────────▼──────┐  ┌──────▼────────┐  ┌────▼──────────┐
                              │  文件系统  vfs/    │  │  网络  net/    │  │  服务 services/│
                              │ VNode·RamFS·ProcFS│  │ lwIP·Firewall  │  │ vfs/fw 接入   │
                              │ LittleFS+Photon   │  │ Scan·SoftBus   │  │ 固件构建      │
                              │ Cache             │  │ Stealth·Ble    │  │               │
                              └─────────────┬──────┘  └──────┬────────┘  └────┬──────────┘
                                            │               │                │
                                        ┌───────────────────▼─────────────────────┐
                                        │            驱动层  drivers/              │
                                        │  display(帧缓冲/SSD1306/ST7789/OLED-Mock)│
                                        │  input · sensor · storage · usb · power  │
                                        │  watchdog   (全部经 HAL 抽象解耦)          │
                                        └───────────────────┬─────────────────────┘
                                                            │  HAL 抽象边界 (II2cHal/ISpiHal/IGpioHal)
                                        ┌───────────────────▼─────────────────────┐
                                        │        架构抽象层  arch/ + hal/          │
                                        │  Arch::(开关中断/wfi/触发切换)·arch_impl   │
                                        │  start_first_task · systick · 栈初始化    │
                                        └───────────────────┬─────────────────────┘
                                                            │
                                        ┌───────────────────▼─────────────────────┐
                                        │        板级支持  boards/ + boot/         │
                                        │  ti/lm3s6965 · st/nucleo-l031k6          │
                                        │  qemu/rv32_virt · xiaomi/miband8          │
                                        └─────────────────────────────────────────┘
```

设计要点：

- 依赖方向单向向下：应用 → 服务 → 子系统 → 内核/系统调用 → HAL/架构 → 硬件。内核核心只暴露接口供上层使用，自身不持有应用、UI 或实验性代码引用（`AGENTS.md` §5）。
- 能力隔离：用户态应用只能通过 `syscall/` 定义的能力化系统调用进入内核，能力由 `CSpace` 签发与回收，越权访问在 IPC 入口即被拒绝。
- HAL 解耦：驱动不直接触碰寄存器，统一经 `hal/i2c_hal.hpp`、`hal/spi_hal.hpp`、`hal/gpio_hal.hpp` 抽象，板级在 `boards/` 中实现 `get_*_hal()` 工厂，因此同一驱动可跨 MCU 复用（如 SSD1306 驱动在 Cortex-M0+ 与 M4F 上无需改动）。
- 可裁剪：所有子系统和 AI 模块由 Kconfig 特性开关控制，未启用的目标不产生代码体积开销。

---

## 🤖 AI 运行时 (February)

auroraOS 内置一套轻量级、可裁剪的**嵌入式 AI 运行时** (`ai/`)，代号 **February**，作为万物互联智能 AIOS 的端侧智能核心，面向智能手表、物联网终端及各类智能设备，采用**「本地确定性规则优先 + 可选外接大模型 API 与系统级高权限 Agent」**混合架构。仓库同时保留遗留实现 `ai/intent_engine.hpp` 与模块化主线 `ai/february/`。全部模块均为 header-only、零堆分配、固定容量并受根 `Kconfig`（`source "ai/february/Kconfig"`）裁剪：窄 SRAM 目标（如 Cortex-M0+ / 8KB RAM）可完全关闭外部 LLM 与 Agent，无体积开销。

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

auroraOS 的显示驱动集中在 `drivers/display/`，按协议与屏型分为三层：**帧缓冲 + 脏区域渲染**内核、`Renderer2D` 2D 引擎，以及具体的屏驱动（SSD1306 I2C OLED、ST7789 SPI LCD、OLED Mock）。所有已适配硬件的完整规格、初始化序列、接线与最小接入示例，请参阅 **[硬件适配指南](DOCS/porting/hardware.md)**。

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

auroraOS 内置一套局域网隐身伪装引擎 (`net/stealth_identity.hpp`)，设备在接入有线/无线局域网时，会在 `netif_add` 与 `dhcp_start` 之前自动伪装成局域网中最无害的普通办公设备，使路由器 DHCP 客户端列表与网络行为分析仪无法识别其真实内核身份 (STM32/lwIP)。伪装由 Kconfig 的 "Stealth Identity Preset" choice 编译期选定，包含三层：

- **MAC 地址厂商欺骗 (OUI Spoofing)**：在网卡初始化前，将 MAC 前三个字节改写为设备厂商 OUI。可选前缀包括 `10:DD:B1` (Apple Inc.)、`00:26:55` (HP 惠普打印机)、`8C:F5:A3` (Samsung 三星)。后三个字节由 DWT 硬件高精度周期计数器混合位旋转生成高熵随机值，并确保第 7 位为 0 (单播)、第 8 位为 0 (全局唯一地址)，避免局域网 MAC 冲突。MAC 通过 `NetDevice::set_mac_address()` 写入 `StellarisEth` 的 MAC 地址过滤寄存器。
- **DHCP 主机名伪装 (Hostname Masking)**：开启 `LWIP_NETIF_HOSTNAME` 后，将默认主机名由 `lwip`/`stm32` 改写为所选身份，例如 `HP-LaserJet-M402dn`、`iPad-of-Staff`、`iPhone-15`、`MacBook-Pro`、`Galaxy-S24`，作为 DHCP Option 12 在路由器客户端列表中隐藏真实身份。
- **DHCP Option 55 指纹伪装**：专业网络行为分析仪通过 DHCP 请求的参数列表 (Option 55 参数顺序) 判定操作系统类型。auroraOS 通过 `AURORA_DHCP_OPTION55_CUSTOM` 宏 (在 `3rdparty/lwip/.../dhcp.c` 最小化 patch) 让 `adapter/net/aurora_dhcp_opts.c` 接管参数请求列表，提供 iOS 15.x (10 参数，含 WPAD)、Windows 10/11 (12 参数，含 NetBIOS/MS Classless Route)、HP 打印机固件 (6 参数极简列表) 等指纹，参数顺序与条目数量均匹配真实设备。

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

auroraOS 内置一套 BLE 蓝牙广播隐身引擎 (`net/ble/ble_stealth.hpp`)，当设备开启蓝牙以便手机连接和控制时，自动伪装成周边最常见的 Apple 智能小外设，混入蓝牙无线电背景噪音中，避免被 BLE IDS 与周边手机的系统蓝牙设置列表识别为可疑设备。伪装由 Kconfig 的 "BLE Stealth Identity Preset" choice 编译期选定，包含两层：

- **GAP Flags 隐藏 (非可发现模式)**：在构建广播 AD 数据时，故意不广播 Limited Discoverable (`0x01`) 和 General Discoverable (`0x02`) 标志位，仅保留 `BR/EDR Not Supported` (`0x04`)。效果是周边任何人的手机进入系统蓝牙设置扫描列表时，完全搜不到该设备；但主人的手机控制端 APP 知道其物理 MAC 地址，可通过定向连接强行连入并正常使用 GATT 服务。
- **iBeacon 指纹欺骗 (Apple iBeacon Spoofing)**：在广播包中插入 Manufacturer Specific Data (AD Type `0xFF`)，公司 ID 设为 `0x004C` (Apple Inc.，小端序 `0x4C, 0x00`)，payload 完全符合 Apple iBeacon 规范 (iBeacon Type `0x02`、21 字节 UUID + Major/Minor + TX Power)。周边蓝牙 IDS 和安全检测器将其归类为合法 Apple AirTag 追踪器或 AirPods，过路行人的 iPhone 甚至会弹出无害的 Find My 配对提示。

隐身模式下广播的完整 AD 数据包 (≤30 字节，BLE 规范上限 31 字节)：

```
[0x02, 0x01, 0x04,           ← Flags: 非可发现 (仅 BR/EDR Not Supported)
 0x1A, 0xFF, 0x4C, 0x00,     ← Manufacturer Data: Apple 公司 ID
 0x02, 0x15,                  ← iBeacon Type + Data Length
 UUID(16), Major(2), Minor(2), TX_Power(1)]
```

`BleStealth::build_advertisement()` 在 `BleManager::init()` 被调用前构建整个 AD buffer，通过新增的 `HalBle::start_advertising_raw()` 直接注入底层 HAL，不做任何包装。断开重连 (`EVENT_DISCONNECT`) 同样走隐身路径，确保射频生命周期内身份一致。

可用预设 (Kconfig choice `BLE Stealth Identity Preset`，默认 `STEALTH_BLE_AIRTAG`)：

| 预设 | GAP Flags | iBeacon TX Power | 模拟设备 |
|------|-----------|------------------|----------|
| `STEALTH_BLE_AIRTAG` (默认) | 非可发现 | -59 dBm | Apple AirTag 追踪器 |
| `STEALTH_BLE_AIRPODS_PRO` | 非可发现 | -54 dBm | Apple AirPods Pro |
| `STEALTH_BLE_AIRPODS` | 非可发现 | -55 dBm | Apple AirPods (标准版) |
| `STEALTH_BLE_APPLE_PENCIL` | 非可发现 | -62 dBm | Apple Pencil (第 2 代) |
| `STEALTH_BLE_NONE` | 可发现 (正常) | 无 iBeacon | 正常广播 Aurora_MiBand8 |

集成位置：在 `net/ble/` 与 `3rdparty/nimble_port/` 架构下，`HalBle::init()` 初始化 BLE 控制器，`NimbleBridge::instance().init()` 建立 Host 协议栈桥接，板级 UART 中断（`board_ble_uart_feed_rx` / `HalBle::feed_rx_byte`）向内部 H4 状态机投递字节流，驱动 Event 与 ACL 数据包解析。在广播流程中，`ble_start_advertising()` 根据配置选择正常路径 (`HalBle::start_advertising`) 或隐身路径 (`BleStealth::build_advertisement` → `HalBle::start_advertising_raw`)。当进入数据交互与深度包检测时，`BleIDS`（入侵检测）、`BleMitmDetector`（中间人攻击防御）和 `GattAuditor`（GATT 服务安全审计）同步对 ACL 流实施零堆内存开销的深度包检测（DPI）。BLE 整体协议栈依赖 `CONFIG_BLE_ENABLED` Kconfig 开关，由板级 `ENABLE_BLE_5_2` 宏统一使能。

---

## 📡 射频频谱感知 (Spectrum Sensing)

auroraOS 在 `drivers/rf/` 下提供一套 header-only、与硬件解耦的射频频谱感知框架，用于检测非法射频压制、干扰与异常信号（如无线干扰机、宽带噪声压制、扫频干扰）。框架分三层，遵循 AGENTS.md 的定点运算、零堆分配、`noexcept` 与单一职责约定，可同 `net/wireless/` 的无线安全审计能力互补，并与 `SecurityMonitor` 联动上报安全告警。

- **频谱传感器抽象 `spectrum_sensor.hpp`**：定义功率 Q8 定点类型（`PowerQ8 = int16_t`，实际 dBm = value/256，覆盖约 -128 ~ +127.99 dBm，含 `from_dbm` / `to_dbm` / `to_dbm_tenths` 换算），以及 `SpectrumBin` / `SpectrumSweep` 数据结构与纯虚接口 `ISpectrumSensor`（`init` / `sweep` / `set_freq_range` / `set_resolution_bw` / `power_up` / `power_down`）。同一抽象可对接 SDR 前端、专用频谱芯片或收发器 RSSI 通道。附 `MockSpectrumSensor` 可编程注入器（`fill` / `inject_cw` / `inject_band` / `add_cw`），供 host 测试与算法验证，不依赖真实射频硬件。
- **异常信号检测 `rf_analyzer.hpp`**：消费 `SpectrumSweep`，逐分箱维护噪声底估计（EMA 指数滑动平均 + 绝对偏差，无浮点无开方），检测四类异常——`AboveNoiseFloor`（超本地噪声底）、`AbsoluteHigh`（超绝对上限）、`SuddenBurst`（相邻采样瞬时跳变）、`WidebandRise`（大量分箱同时抬升的宽带压制）。输出策略为宽带压制优先输出全局告警、抑制 bin 级噪音；`analyze()` 在 `out=nullptr` 时仅推进基线，供干扰检测器复用。
- **干扰信号识别 `jamming_detector.hpp`**：组合持有 `RfAnalyzer` 引用以复用其噪声底与活动分箱判定，跨帧（固定环形历史缓冲）识别五类物理层干扰——`ContinuousWave`（单频点持续高功率）、`Narrowband`（局部窄带干扰）、`BroadbandNoise`（全频带均匀抬升）、`SweepingChirp`（峰值频率随时间线性移动）、`Pulsed`（高功率间歇出现）；并保留 `Spoofing` 类型供协议层协同确认。输出含中心频率、带宽估算、严重度与置信度的 `JammingAlert`，由调用方决定是否上报 `SecurityMonitor`，模块自身不耦合内核。

该框架除纯算法层外，还提供 `spectrum_monitor.hpp/.cpp` 守护引擎：`SpectrumMonitor` 单例组合传感器 + `RfAnalyzer` + `JammingDetector`，维护告警环形缓冲与 `/proc/rf_spectrum` ProcFS 节点，高严重度异常与干扰识别结果经冷却窗口去抖后联动 `SecurityMonitor` 上报，附 `NullSpectrumSensor` 默认被动传感器与低优先级守护任务 `create_spectrum_monitor_task()`。`spectrum_monitor.cpp` 已在 `CONFIG_VFS` 下接入 `CMakeLists.txt` 固件构建（排除 RAM 紧张的 nucleo_l031k6/miband8）；接入真实 SDR/频谱芯片时只需实现 `ISpectrumSensor`、绑定到 `SpectrumMonitor::instance().init(&sensor)` 并启动守护任务，上层无需改动。

---

## 🖼️ GUIX 图形框架 (GUIX Engine)

auroraOS 在 `experimental/guix/` 下提供了一套现代化、模块化、高能效的嵌入式多窗口与 UI 控件图形框架。该框架自底向上由 **窗口合成器 (Compositor)**、**多态窗口 (Window)**、**面向对象控件树 (Widget Tree)** 与 **标准控件族 (Controls)** 四层构成，并与底层 `SoftGpuDevice`（纯 C++ 软件光栅化 GPU）深度协同。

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
- **脏矩形差量合并**：窗口移动、缩放、内容更新或控件点击时自动向合成器注册脏区域 (`add_damage`)，`composite()` 仅刷新受影响的屏幕子区域，避免全屏无效重绘。
- **壁纸与背景恢复**：在合成被损毁区域时，自动恢复背景单色或壁纸表面 (`set_wallpaper_surface`)。
- **事件分发中心**：从顶层窗口向底层进行几何命中测试 (`find_window_at`)，将指针移动、按下、抬起及键盘焦点事件无缝分发给前台窗口与焦点控件。

### 2. Window 多态窗口 (`window.hpp/.cpp`)
- **独立离屏显存**：每个 Window 持有独立的 `gpu::Surface` 离屏缓冲区，支持透明度 (`set_alpha`) 与动态扩缩容 (`resize`)。
- **全套 2D 光栅化原语**：内置 Bresenham 直线算法、中点画圆与实心圆、矩形填充与描边、5x7 ASCII 矢量点阵字体渲染（支持多倍缩放与透明背景绘制）。
- **控件宿主与双向分发**：支持通过 `set_root_widget()` 挂载控件树，自动在事件到达时转换屏幕坐标为窗口局部坐标，并触发控件树重绘与脏标记。

### 3. Widget 控件体系 (`widget.hpp/.cpp`)
- **树形层级管理**：内建侵入式树状节点（`parent`、`first_child`、`next_sibling`、`prev_sibling`），支持绝对窗口坐标与相对几何计算 (`get_window_bounds`)。
- **标准生命周期与渲染流**：统一的 `paint(Window*)` 虚函数与 `paint_tree(Window*)` 递归绘制流水线，配合 `invalidate(Window*)` 精准标记控件自身包围盒。
- **内置丰富控件族**：
  - **Button (`widget_button.hpp/.cpp`)**：支持正常态、按下态、禁用态色彩定制，文字自动居中，支持 `PointerDown/Up/Move` 手势判定并触发 `ButtonClickHandler` 点击回调。
  - **Label (`widget_label.hpp/.cpp`)**：支持纯文本与多行字符、前景色/背景色/透明背景切换、水平对齐方式（左对齐、居中、右对齐）与多倍字体缩放。
  - **ProgressBar (`widget_progress.hpp/.cpp`)**：支持任意数值范围（Min/Max/Value），自动边界钳位，底层轨道与填充条渲染，可选居中百分比数字显示。
  - **Slider (`widget_slider.hpp/.cpp`)**：可拖拽滑块控件，实时响应触控滑动，支持高亮激活轨道、滑块旋钮绘制与 `SliderValueChangedHandler` 数值变更回调。
  - **Panel (`widget_panel.hpp/.cpp`)**：通用容器控件，支持背景填充、边框绘制与子控件自动化递归布局。

---

## 🗺️ 开发路线图

基于当前功能状态，以下方向仍是进行中或尚未落地，可作为后续贡献重点：

- ✅ **SoftBus 密钥供应 (Secure Storage)**：`net/distributed_bus.hpp` 的密钥加载 `#error` 已移除，改为 `hal/secure_storage_hal.hpp` 抽象；miband8 从 customer OTP 读取每设备唯一密钥，其余板级走弱符号 fail-closed。
- ✅ **BLE 协议栈完整化**：板级 UART 中断喂数 (`feed_rx_byte` / `feed_rx_bytes`) 与 NimBLE Host 桥接 (`NimbleBridge`) 已打通，H4 状态机驱动 ACL/Event 解析，安全模块 (BleStealth 隐身伪装、BleIDS 入侵检测、BleMitmDetector 降级防护、GattAuditor 审计) 全链路通电工作。
- ✅ **WiFi 安全审计 WirelessIDS 接入编译**：USB 驱动与监控任务 `.cpp` 已加入 `CMakeLists.txt SOURCES` 参与构建。
- ✅ **ST7789 显示驱动 (MiBand)**：完整初始化序列 + DMA 路径（WFI 等待替代忙等），复位/偏移/亮度/休眠与 PowerManager 联动。
- ✅ **微内核同步原语加固**：跨任务死锁检测 (WFG ABBA 检测)、立即优先级天花板协议 (IPCP)、静态无堆 POSIX 信号量池与定时等待唤醒。
- ✅ **进程级/任务级内核定时器**：零堆分配 `ProcessTimerManager`，相对/绝对/周期 (零漂移) 定时与 POSIX 信号/IPC/事件多通道通知。
- ✅ **GUIX 图形框架**：多窗口合成器 + 脏矩形差量裁剪 + 面向对象 Widget 树与标准控件族 (Button/Label/Progress/Slider/Panel)。
- 🚧 **WiFi 驱动 (RTL8187L / RTL8812AU)**：等待物理 USB 硬件接入。
- ✅ **触摸驱动与手势引擎**：完成汇顶 GT316 真实电容触控驱动 (I2C1 + 边沿中断)、多点手势识别器 (连续拖拽/边缘手势/动态阈值) 与 UI 事件拦截分发。
- ✅ **AArch64 MMU + VAS**：实现完整 4 级 4KB 页表管理、虚实映射/解映射/权限修改/自动剪枝、QEMU virt 构建目标与 CI 测试流水线。
- ✅ **摄像头驱动子系统**：包含 `ICameraHal` 硬件抽象、OV2640 传感器驱动（SCCB 探测/缩放/特效）、MockCamera 测试驱动（SMPTE 8 彩条/动态小球）、乒乓双缓冲 DMA 与 `/dev/video0` VFS / IOCTL 交互接口。
- ❌ **SoftGPU**：仅抽象接口或占位源，无构建目标。

---

## 📜 发展时间线

auroraOS 于 2026 年 7 月 11 日从零起步，在约 5 周内完成了从内核骨架到安全能力体系的初步构建。以下时间线依据仓库 git 提交历史整理，按阶段划分里程碑（日期为对应阶段的首个提交）。

**内核命名日**：项目采用「AuroraOS = 完整操作系统，July = 微内核」的二分模型（见 `docs/roadmap.md` 长期规划基线）。微内核定名为 **July Kernel**，职责限定为任务/线程管理、基础同步原语、时钟与定时、IPC、Capability、内存隔离与底层硬件抽象，明确不承载网络、VFS、UI、AI 等高层能力——这些均按「服务 → 子系统 API → 内核/Syscall → HAL → 硬件」的分层外置于内核之外。据此，本时间线所称「内核」即指 July Kernel。

### 2026-07-11 · 内核与硬件抽象奠基
项目以 capability 微内核为核心目标启动：搭建 `arch/`（ARM Cortex-M 与 RISC-V RV32）架构抽象、平台无关 `hal/` 硬件抽象层、`kernel/` 调度/内存/IPC/中断子系统、`syscall/` ABI、`boot/`/`bootloader/` 引导链。同期确定 QEMU `lm3s6965-qb` HIL 测试框架，`tests/` 目录以 GoogleTest 主机测试形式落地，为后续「host 侧验证内核算法」奠定工程基础。

### 2026-07-13 · 系统服务与外设驱动
引入驱动层 `drivers/`（显示帧缓冲、SSD1306/ST7789/OLED、输入、传感器、USB、存储、看门狗、电源）与服务层 `services/`（充电、低功耗电源管理、OTA 升级、系统时间）。内核安全机制成型：capability 能力系统、设备对象表 `DeviceRegistry`、权限/策略引擎，并补齐 `security_monitor` 与 `mutex`/`irq` 等同步原语。

### 2026-07-14 · 用户态应用与 AI 集成
`apps/` 用户态应用接入（看板手表应用、GUI 原型、Lua 脚本宿主）。`ai/` 模块引入 ONNX Runtime Micro 推理后端与 `ModelBundle` 模型封装，配套 `metrics/` 运行时指标与 `experimental/` 研究实现（如运行时解释器、轻量级调度器），形成「用户态 — 服务 — 内核」完整依赖分层。

### 2026-07-15 · 网络安全审计能力
`net/` 子系统扩展为安全审计中枢：无线入侵检测 `wireless_ids`（deauth 探测、信标伪造、握手重放）、BLE IDS、TCP 扫描器、Lua 网络协处理器。射频感知与安全监控打通，奠定「万物互联智能 AIOS」的联网与威胁检测底座。

### 2026-07-16 · 安全强化与零信任软总线
集中加固安全基座：`SecurityMonitor` 安全告警分级、OTA 安全校验与回滚、`secure_boot` 信任链校验、看门狗故障恢复。新增 `net/distributed_bus.hpp` SoftBus 分布式软总线（安全信道 + 设备发现 + 密钥供应），整体走向零信任分布式架构。

### 2026-08-14 至 08-15 · February AI 框架落地
`February` 分支在本轮集中实现并合并入主线（含 PR #4、#5 两次 Merge）。AI 子系统以 **February** 为代号完成三阶段演进：`FebruaryCore` / `persona` / `context_manager` / `event_bus` / `action_executor` / `intent_engine` / `compat_intent_engine` 等 Phase-1 核心头文件落地；Phase-1.5 补上 `log` / `cooldown` / `memory` / `intent_rules` 与 `SessionMemory`，`intent_engine` 改用规则表 + 冷却 + 记忆驱动；Phase-2 打通 `SoftBus` 软总线（`codec` / `transport` / `facade` / `OH adapter` / `PeerTable` / `close_peer`），将 `Planner` 接入 `FebruaryCore::on_intent`，并新增 `FebruaryCrit` 临界区钩子与 `SetPower` 等动作。同步修复 SoftBus 溢出、悬空 RX 接收槽、本地回显、虚假 TX 成功（Codex 评审），并补齐 February 可靠性/压力测试套件（环形溢出、编解码、对等节点、生命周期）。

### 2026-08-15 · 射频频谱感知与显示驱动重构
本轮收尾多项架构治理与能力扩展：新增 `drivers/rf/` 频谱感知框架（频谱传感器抽象 + 异常信号检测 + 五类物理层干扰识别，全定点零堆分配、14 个单元测试）；统一显示驱动形态（抽取 `SpiLcdDriverBase` 基类消除 OLED/ST7789 重复、St7789 改继承 `CharDevice`），修复 FontEngine 直写显存不触发脏标记导致文字不显示的隐患，并在 README 与功能状态表中沉淀健康算法优化与射频感知文档。

### 2026-08-18 · 微内核同步原语强化、死锁检测、进程级定时器与摄像头驱动体系
本轮集中治理并大幅加固了微内核核心同步机制、定时体系与外设驱动矩阵：
1. **死锁检测与天花板协议**：在 `Mutex` 中实现了跨任务等待图闭环检测（Deadlock Detection），遇 ABBA 循环死锁时主动中止加锁并置位 `EDEADLK`；落地立即优先级天花板协议（IPCP），支持持有锁期间即时提权与释放后的传递性优先级连锁恢复。
2. **POSIX 信号量静态内存池**：重构内核 `Semaphore` 与 `posix.cpp`，采用基于 `IrqGuard` 的无堆分配架构和静态内存池（`s_posix_sem_pool[16]`），消除动态 `new/delete`，补齐带超时唤醒的 `wait(timeout_ticks)` 与 `sem_trywait`。
3. **进程级内核定时器子系统**：新增 `kernel/core/process_timer.hpp/.cpp`，支持相对/绝对、单次/周期（零漂移重装）定时以及 POSIX 信号/IPC/事件三种异步通知机制，与硬件 SysTick 及 Tickless 低功耗深度集成，任务终止自动级联清理。
4. **摄像头驱动子系统**：实现 `hal/camera_hal.hpp` 底层 DVP/DMA 硬件抽象、`drivers/camera/ov2640_driver.hpp` 传感器驱动（SCCB 探测/双 Bank 切换/DSP 缩放/特效寄存器表）、`drivers/camera/mock_camera_driver.hpp` 仿真驱动（SMPTE 8 饱和彩条/动态弹跳小球），并打通 VFS `/dev/video0` 节点注册与标准 IOCTL 控制集。

### 2026-08-22 · RISC-V 硬件看门狗虚拟化修复与 GUIX 现代化图形框架全面落地
本轮重点修复了 RISC-V 目标启动与定时器中断异常，并全面推进了 GUIX 现代化多窗口与控件图形框架：
1. **RISC-V 虚拟化看门狗与时钟硬化**：排查并修复了在 QEMU RISC-V 平台定时器中断触发后出现的 `mcause: 0x5 (load access fault)` 空指针偏移 `0x1C` 崩溃；将 `SoftWdt` 驱动声明提升至文件静态作用域，确保 GNU 工具链将其虚表构造函数自动注入 `.init_array` 并在引导时确定性初始化；定时器重装载全面采用 64 位原子 `Arch::get_mtime()` 防止高位时间戳截断。
2. **GUIX 图形框架全栈实现**：
   - **Compositor (合成器)**：实现 Z 序双向链表管理 (`raise_to_top` / `send_to_back`)、局部脏矩形差量裁剪与合并、单色/壁纸表面背景恢复、自顶向下命中测试与输入事件路由、硬件/软件混合渲染管线（直拷与 Alpha 混合）。
   - **Window (多态窗口)**：支持独立离屏 Backing Store Surface、动态重设尺寸保留图像、局部重绘通知、全套 2D 光栅化绘图原语（Bresenham 直线、中点圆与实心圆、矩形、5x7 ASCII 字模）与控件树宿主。
   - **Widget 控件体系与标准控件族**：构建了支持树形层级、窗口坐标转换与事件分发的面向对象 `Widget` 基类，并完整实现了 `Button`（交互反馈与点击回调）、`Label`（对齐与字号缩放）、`ProgressBar`（范围钳位与百分比绘制）、`Slider`（滑块拖拽与数值变动回调）、`Panel`（容器与复合布局）标准控件族。
3. **测试工程扩充**：全自动化 GoogleTest 测试用例扩充至 **433 个**，100% 通过验证。

### 2026-08-23 · 内核全维度安全加固、内存隔离防御与正确性缺陷彻底治理
本轮针对微内核特权边界、系统调用校验、内存隔离、IPC 阻塞模型及任务生命周期进行了全方位的代码审计与加固，彻底修复 18 项安全与正确性缺陷：
1. **系统调用与特权隔离加固 (P0)**：
   - `SYS_DEV_REGISTER` 强制调用者特权级必须为 `TaskPrivilege::Kernel`，拒绝用户空间指针，杜绝用户态伪造虚函数表（vtable）劫持内核控制流。
   - `SyscallValidator` 彻底剔除将内核 Data/BSS/Heap/Flash 段及低地址空间（`< 0x20000000`）视为合法用户缓冲区的缺陷，用户任务仅允许读写自身栈/堆或映射的用户 MMU 页，杜绝特权数据泄露与任意写。
   - `handle_kill` 增加特权校验与 `CapType::Thread` 写权能控制，禁止用户任务向内核任务（TID 0）发送信号，信号位图并发修改置于 `IrqGuard` 保护下。
2. **资源释放与能力隔离 (P0)**：
   - 彻底重构 `Scheduler::free_task`：任务释放时自动从 `Endpoint` 等待队列安全摘除（投递 `IpcStatus::ReceiverDead` 唤醒对方），并级联释放 CSpace 中的所有能力对象引用及清零 `occupied_mask`，根治 TCB 槽位重用后的幽灵投递与能力泄漏。
   - 修复 `DeviceRegistry::open_device` 铸造能力后同步更新 `occupied_mask`，防止 `cap_alloc_slot` 发生双重占用。
3. **调度与 IPC 状态机完善 (P1)**：
   - 调度器引入严格的 `TaskState::Ready` 状态校验与 Idle 兜底机制，杜绝 `ready_bitmask == 0` 时非就绪任务被假唤醒。
   - IPC 端点引入 `IpcStatus::Blocked` 状态枚举，明确区分"即时完成"与"入队挂起"，消除调用方误判。
   - `handle_dev_open` 增强 32 字节以内的 `\0` 终结符与全字节用户地址校验，杜绝设备名越界读。
   - MMU 校验引入 16MB 长度上限，防止长虚地址遍历在关中断期间引发 DoS。
   - `tick_update` 过滤 `Unallocated` 与 `Terminated` 槽位，防止脏内存中的栈哨兵误杀空闲槽。
   - OTA 固件解包严格遵循 4 字节向上对齐的分区边界计算，防止跨分区末尾越界写入。
4. **算法与底层鲁棒性增强 (P2)**：
   - `handle_get_time` 毫秒计算升级为 64 位中间乘法，消除约 49.7 天后的时间回绕。
   - `KernelHeap` 修复 TLSF 块分裂与双向合并时的空闲内存精确记账，并在 `verify_integrity()` 中支持全堆物理链表多坏块连续检出。
   - 修复 `size_pow2 >= 32` 的未定义行为（UB）移位。
   - 信号分发 `dispatch_signals` 在调用用户注册函数时恢复中断，消除关中断重入风险；`send_signal` 增加原子锁保护。
   - `FrameSchedulerV2` 明确引入 `INVALID_TASK_ID = 0xFFFFFFFFU` 哨兵，消除与 TID 0 的歧义。
5. **测试工程扩充**：全自动化 GoogleTest 测试用例扩充至 **440 个**，100% 宿主机通过验证。

### 2026-09-20 · 现代化可穿戴 UI 体系全栈演进：页面栈导航、转场引擎、多点手势与复合控件库全面落地
本轮重点聚焦穿戴式人机交互体验与 UI 框架现代化演进，从底层输入驱动、手势识别、页面栈路由到高层控件库完成了全链路闭环：
1. **页面栈管理与转场引擎 (`ScreenNavigator`)**：
   - 实现了基于静态内存池的页面栈导航管理器，支持 `push` / `pop` / `replace` / `pop_to_root` 页面栈操作与双页面平滑过渡。
   - 提供 8 种转场动画模式（`SlideInRight/Left/Top/Bottom`、`PushRight/Left/Top/Bottom`、`Fade` 及 `None`），采用无浮点的高效整数定点加速减速缓动（Ease-Out）。
   - 完整支持屏幕边缘滑动手势实时跟手返回（Swipe Back），页面间解耦生命周期（`on_pause`/`on_resume`/`on_enter`/`on_exit`）与事件路由，并提供 `NavigationListener` 监听接口。
2. **交互目标捕获与手势拦截 (`UiManager`)**：
   - 实现 `find_view_at(x, y)` 递归命中测试与 `capture_touch()` / `release_touch()` 焦点捕获机制，确保滑动与长按时事件流的连续性。
   - 引入父容器 `on_intercept_gesture()` 优先拦截手势机制，支持父级容器（如下拉控制中心、滑动返回、列表滚动）在子视图消费前截获手势，彻底解决复杂嵌套视图下的手势争抢冲突。
3. **汇顶 GT316 真实触控驱动与手势引擎升级 (`GestureRecognizer`)**：
   - 补齐小米手环 8 汇顶 GT316 电容触控真实驱动支持（I2C1 + 边沿中断），打通裸机硬件多点触控与坐标滤波通道。
   - 手势识别引擎扩展支持持续拖拽（`Drag` 带实时位移增量 `dx/dy`）、三击（`TripleTap`）与屏幕边缘滑动（`EdgeSwipeLeft/Right/Top/Bottom`），并基于设备 DPI 与屏幕物理尺寸动态自适应判定阈值。
4. **可穿戴专用现代复合控件族 (Widgets)**：
   - 在 `apps/watch/` 体系下打造现代化轻量控件族：`SwitchView`（平滑平移滑动开关，带点击切换与动画插值）、`ScrollView`（支持平滑滚动与边界回弹的滚动列表视图）、`ImageView`（16-bit RGB565 图标与图片直接渲染）、`DialogView`（模态确认弹窗与背景暗化蒙层遮罩）、`TextView`（自适应行高与文本对齐框）、圆角按钮与胶囊进度条，全面构建穿戴端现代交互体验。

### 2026-09-21 · BLE 协议栈最后两公里攻坚与安全防御矩阵全链路通电
本轮完成了低功耗蓝牙（BLE）协议栈由底层硬件到上层安全防御矩阵的完整“通电”闭环，实现了真正的端到端数据流动与安全深度包检测：
1. **板级硬件中断喂数 (`feed_rx_byte` / `feed_rx_bytes`)**：
   - 打通小米手环 8 Apollo3 Blue 与标准板级 UART1 控制器接收中断，驱动在 ISR 顶半部通过 `board_ble_uart_feed_rx` 将原始字节流实时推入 `HalBle` 环形缓冲，彻底打通 BLE 物理射频到操作系统核心的数据链路。
2. **NimBLE Host 桥接与 H4 状态机 (`NimbleBridge`)**：
   - 实现了完整的 H4 状态机协议解析器，支持 HCI Command (0x01)、HCI Event (0x04)、ACL Data (0x02) 双向流水线分发与跨层内存池管理，零拷贝无缝桥接 Apache NimBLE 主机协议栈。
   - 修复了 HCI 命令缓冲区在处理 31 字节原始广播数据时的长度边界溢出隐患（`HCI_CMD_MAX_LEN` 扩容与长度校验）。
3. **四大 BLE 安全与对抗模块全链路通电**：
   - **`BleStealth` (广播隐身伪装)**：无缝激活广播隐身与 Apple AirTag / AirPods 伪装广播，有效抵抗射频指纹追踪与恶意扫描。
   - **`BleIDS` (BLE 入侵检测)**：零堆分配全流控监控连接洪水、重放攻击与非授权探测行为，异常流量秒级阻断。
   - **`BleMitmDetector` (中间人防御)**：实时监控 BLE 链路加密降级与异常配对劫持，维护连接鉴权基线。
   - **`GattAuditor` (服务审计)**：零开销 GATT 属性表安全审计与未授权特征写入深度包检测（DPI）。
4. **测试工程扩充**：
   - 全自动化 GoogleTest 测试套件规模扩充至 **508 个**（新增 UI 转场引擎、触摸分发、控件库、BLE H4 状态机、Host 桥接及双向数据流集成测试），100% 宿主机通过验证。

> 时间线精确到阶段首日；更早的小幅补丁（如 2026-07-12、07-17、07-18、07-27、08-14 的提交）多为对应阶段内的完善与缺陷修复，未单列。

---

## 📜 许可证

本项目采用 **CAOSL v2.0 (JENCAO Custom Advanced Open Source License v2.0)** 开源许可证。详见 [LICENSE](LICENSE) 文件。

这是一个自定义开源协议，包含强 Copyleft、专利保护、道德使用限制和商业双授权条款。

第三方依赖保留各自许可证：

- lwIP: BSD-3-Clause
- LittleFS: BSD-3-Clause
- Lua 5.4.6: MIT
- ed25519: MIT

---

<div align="center">

**auroraOS** · 万物互联智能 AIOS —— 让每一台智能终端自主互联、协同感知、智能决策

<p>
  <a href="https://github.com/JenTsao/AuroraOS">Repository</a> ·
  <a href="LICENSE">License</a> ·
  <a href="https://github.com/JenTsao/AuroraOS/issues">Issues</a>
</p>

</div>
