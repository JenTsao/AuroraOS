# Known Issues and Bug Fix Patterns
> **恢复与状态说明（2026-12-25）**
>
> 本文件于 2026-12-25 从提交 `3ca48c4^` 恢复。原文件曾在 `3ca48c4` 被误删，导致源码、
> 构建脚本与测试中 11 处对 `DOCS/KNOWN_ISSUES.md` 的引用悬空（TS-P0-04）。
> 下文保留全部原有章节与历史事实，作为历史问题、硬件约束与修复模式的归档参考；
> 章节编号（如 `4b`）、条目代号（如 `F2`/`F3`）均保持原样以兼容既有代码注释引用。
> 文中各已知问题/条目在下表分配稳定的归档 ID（`KI-001`…`KI-014`）。
> **当前活跃缺陷追踪通过 GitHub Issues + 本台账归档**：新发现的活跃缺陷请提交 GitHub Issue，
> 并在 Issue 中引用相关 `KI-` 编号或 `DS-`/`CC-`/`AR-` 编号；历史缺陷的复发与闭环情况在此补充记录。

## 缺陷 ID 索引表

| 缺陷 ID | 原文章节 / 条目 | 主题 | 历史状态（以原文为准） |
|---|---|---|---|
| KI-001 | §1 | Apollo3（MiBand8）SRAM/BSS 溢出、`_Min_Heap_Size` 与条带帧缓冲约束 | 硬件约束 / 设计约束 |
| KI-002 | §2 | 手动 `git clone` 第三方库未登记 `.gitmodules` 导致 CI submodule 失败 | 修复模式 / 工程约束 |
| KI-003 | §3 | NimBLE 上游新增平台文件与 `file(GLOB)` 风险、include 路径缺失 | 已修复（显式源文件列表） |
| KI-004 | §4a | `make` 与 CMake 生成器（Ninja）不匹配 | 修复模式（使用 `cmake --build`） |
| KI-005 | §4b | git 跟踪陈旧 Kconfig `autoconf.*` 导致跨板配置污染 | RESOLVED（机制上已解决） |
| KI-006 | §4c | 所有板卡 CI 必须递归初始化 NimBLE 子模块 | 工程约束 |
| KI-007 | §4d | 各板卡 Flash / BSS 资源上限与 CI 硬错误阈值 | 硬件约束 |
| KI-008 | §4e | 源文件必须按板卡条件编译（M0+/MiBand8 差异） | 工程约束 |
| KI-009 | §4f | 各板卡必须选用正确的交叉编译工具链文件 | 工程约束 |
| KI-010 | §5a | ILP32（`-m32`）下 TLSF `<32B` 与 `32..63B` 共用 `fl=0` 导致堆破坏 | 已修复（附回归测试） |
| KI-011 | §5b | 32 位 `uintptr_t` 上 `vaddr >> 39` 未定义行为导致 MMU 映射失败 | 已修复（`split_va()`） |
| KI-012 | Apollo3 GPIO「F2」 | GPIO `init_pin` 位域编码错误（CFG/PADREG 混淆） | 已按手册重写（未真机验证） |
| KI-013 | Apollo3 GPIO「F3」 | GPIO 读分组错误（`pin/16` 四组 vs 实际 `pin/32` 两组）及偏移表错误 | 已按手册重写（未真机验证） |
| KI-014 | 「上真机前置条件」 | Mi Band 8 主控型号（Apollo3 Blue vs Apollo4 Blue Lite）未确认及真机验证阻塞 | 开放阻塞项（硬件待确认） |
| KI-015 | §KI-015 | QuickJS `alloca` 裸机链接失败与 64KB 小池初始化 OOM 栈溢出递归 | 已修复（含回归测试与本地补丁记录） |
| KI-016 | §KI-016 | QuickJS P1 适配：Flash/RAM 占用、JS C 栈预算与内核堆 OOM PANIC 隔离 | 已修复（含 P1 回归测试） |

---


This document records historical bug fix patterns, obscure toolchain behaviors, and strict hardware constraints. **Always consult this file when encountering strange CI failures or seemingly impossible bugs.**

## 1. SRAM Overflow and BSS Size Constraints on Apollo3 (MiBand8)
<!-- KI-001 -->

When developing for heavily resource-constrained targets like the MiBand 8 (Apollo3) which enforces a strict 64KB `.bss` limit in its CI build scripts, be extremely careful about static allocations and linker script configurations:

- **`arm-none-eabi-size` behavior**: GNU `size` categorizes all `SHT_NOBITS` (uninitialized memory) sections into the `bss` column. If your linker script defines an isolated stack/heap section like `._user_heap_stack`, its size (e.g., `_Min_Heap_Size = 0x10000` / 64KB) will be **added** to the final `bss` output. This can cause false-positive CI failures even if your actual `.bss` variables are small. To fix this, shrink `_Min_Heap_Size` (e.g., to 16KB) if you encounter a "BSS exceeds 64KB" error but your static arrays seem within limits.
- **Conditional Compilation Pitfalls**: Large mock components (like `FlashBlockDevice::memory_` using 128KB default) MUST be explicitly configured via CMake definitions (e.g., `target_compile_definitions` with `CONFIG_BOARD_MIBAND8=1`) to shrink them (e.g., to 16KB). Do not assume `#ifdef CONFIG_BOARD_MIBAND8` works unless the target explicitly injects it in its CMake configurations.
- **UI FrameBuffer Optimization**: On 384KB SRAM devices, full-screen `FrameBuffer` (e.g., 192x490x2 = 184KB) is untenable. You MUST utilize stripe-rendered chunk buffers (e.g., `AURORA_FB_CHUNK_HEIGHT=30` saving ~170KB) and point static components to a unified memory pool to stay under 64KB limits.

## 2. Git Submodule CI Failures
<!-- KI-002 -->

When introducing new third-party dependencies (like `NimBLE` or `btstack`) via `git clone --depth 1` into the `3rdparty/` directory, this will silently fail in CI environments (like GitHub Actions) with `fatal: No url found for submodule path...`. 

**Why:** A manually cloned repository contains a `.git` folder, causing Git to treat it as an untracked gitlink (submodule). However, CI workflows typically run `git submodule update --init --recursive` which strictly relies on `.gitmodules`. If the URL isn't in `.gitmodules`, the CI checkout step will crash.

**Fix:** ALWAYS register manually cloned dependencies in the root `.gitmodules` file (or use `git submodule add` instead of `git clone`), ensuring the CI checkout action can properly resolve the submodule URL during automated builds.

## 3. NimBLE Submodule — Upstream Adds Platform-Specific Files; Never Use `file(GLOB)`
<!-- KI-003 -->

The `3rdparty/nimble` submodule tracks Apache Mynewt NimBLE. Upstream commits (e.g. `70da7f3` on 2026-07-28) can add new `.c` files to `porting/nimble/src/` at any time. These files often contain platform-specific includes that do NOT exist in AuroraOS:

| Upstream file | Problem |
|---------------|---------|
| `hal_timer.c` | `#include "nrfx.h"` — Nordic nRF SDK, unavailable |
| `nimble_port.c` | `#include "nimble/transport.h"` plus controller init (`ble_ll.h`) |
| `os_cputime.c` / `os_cputime_pwr2.c` | Hardware timer HAL dependencies |

**Why:** The original `nimble_port/CMakeLists.txt` used `file(GLOB NIMBLE_SRC ".../porting/nimble/src/*.c")`. When upstream added 9 new files (including `hal_timer.c`, `nimble_port.c`, `os_cputime*.c`, `os_mbuf.c`, `os_mempool.c`, `os_msys.c`), the glob silently picked them all up. CI builds for ALL four targets (LM3S6965, RV32, MiBand8, M0+) then failed with `fatal error: nrfx.h: No such file or directory`, because `hal_timer.c` requires the Nordic nRF SDK header which is not vendored.

**Fix:** Replace `file(GLOB ...)` with an explicit source file list. The generic porting files safe to include are: `endian.c`, `mem.c`, `os_mbuf.c`, `os_mempool.c`, `os_msys.c`. Exclude `hal_timer.c`, `nimble_port.c`, `os_cputime.c`, and `os_cputime_pwr2.c`.

**Additional include-path fix:** `nimble_npl_os.cpp` uses `#include "kernel/mutex.hpp"` (with the `kernel/` prefix). The `nimble_host` library target's `target_include_directories` did not include `${CMAKE_SOURCE_DIR}` (the project root), so kernel headers were unresolvable — causing `fatal error: kernel/mutex.hpp: No such file or directory`. Fixed by adding `${CMAKE_SOURCE_DIR}` as the first include directory for the `nimble_host` target.

**Additional arch-include fix:** `nimble_npl_os.cpp` uses kernel primitives (`Mutex`, `Semaphore`, `Task`, `Arch::*`) that transitively pull in `arch_api.hpp` → `arch_impl.hpp`. The `nimble_host` target was missing `${CMAKE_SOURCE_DIR}/arch/${ARCH_DIR}` in its include paths, causing `fatal error: arch_impl.hpp: No such file or directory`. `ARCH_DIR` is set in the parent `CMakeLists.txt` before `add_subdirectory(3rdparty/nimble_port)` and is thus available. The NPL layer genuinely needs arch-level headers because it calls `Arch::disable_interrupts()`, `Arch::enable_interrupts()`, and `Arch::trigger_context_switch()` for critical section and scheduling operations.

Note: the host unit test build (`tests/CMakeLists.txt`) does NOT build `nimble_port` — it uses stubs under `tests/stubs/` that shadow real kernel headers. This issue only manifests in firmware (cross-compilation) builds.

**`file(GLOB)` audit result:** All other `file(GLOB)` uses in the project are safe because they target vendored libraries with stable file sets (Lua, lwIP) and include explicit `list(REMOVE_ITEM ...)` filtering. Only the NimBLE porting layer glob was dangerous because upstream can add platform-specific files that break cross-platform builds.

## 4. CI Firmware Build Troubleshooting — Common Failure Patterns

The CI (`.github/workflows/build.yml`) builds firmware for four targets. The following pitfalls cause firwmare build failures:

### 4a. `make` versus `cmake --build` generator mismatch
<!-- KI-004 -->
All firmware build jobs invoke `make -j$(nproc)` directly. If CMake's default generator is Ninja (which may be pre-installed on ubuntu-24.04 runners), the build directory contains `build.ninja` rather than a `Makefile`, and `make` fails. Always use `cmake --build <dir> -j$(nproc)`.

### 4b. Stale Kconfig output files tracked in git — RESOLVED
<!-- KI-005 -->
Historically `config/autoconf.h` / `config/autoconf.cmake` were tracked in git and `scripts/genconfig.py` skipped regeneration whenever `autoconf.h` already exists, so non-default boards silently inherited whichever board last wrote that file. Now resolved at the mechanism level: `genconfig.py` regenerates the full autoconf trio into the build directory on every configure (single source of truth = Kconfig, with a compile-time board guard rejecting stale/wrong-board `autoconf.h`), the tracked `config/autoconf.h` has been removed, and `scripts/gen_m0plus_config.py` delegates to `genconfig.py` instead of hardcoding M0+ values. The `rm -f config/autoconf.* .config` lines still present in some CI jobs are legacy belt-and-braces and are no longer required for correctness.

### 4c. NimBLE submodule must initialize for all boards
<!-- KI-006 -->
`CMakeLists.txt` line 269 unconditionally does `add_subdirectory(3rdparty/nimble_port)` for every board (including M0+ which has no networking). The NimBLE host sources reference `${CMAKE_SOURCE_DIR}/3rdparty/nimble/nimble/host/src/*.c`. Every CI job MUST use `submodules: recursive` in `actions/checkout@v4`.

### 4d. Per-board resource limits enforced in CI
<!-- KI-007 -->
| Target | Flash | BSS | Hard Error? |
|--------|-------|-----|-------------|
| LM3S6965 | 256 KB | None | Warning only |
| MiBand8 | 512 KB | 64 KB | Yes (BSS includes `._user_heap_stack`) |
| M0+ | 64 KB | 8 KB | Flash: error, BSS: warning |
| RV32 | None | None | N/A |

### 4e. New source files must be conditioned on board
<!-- KI-008 -->
The `CMakeLists.txt` source list (lines 104-269) is organized by `if(BOARD STREQUAL "...")` blocks. Not all sources compile for all boards: networking/lwIP/firewall/scanner are excluded from M0+; OTA and symbol_export are excluded from M0+; `apps/shell.cpp` is excluded from MiBand8 (which uses `apps/watch/miband_main.cpp` instead).

### 4f. Correct toolchain file per board
<!-- KI-009 -->
- LM3S6965 & M0+: `config/toolchain.cmake`
- MiBand8: `config/toolchain_miband.cmake` (hard-float FPU: `-mfloat-abi=hard -mfpu=fpv4-sp-d16`)
- RV32: `config/toolchain_rv32.cmake` (picolibc, not newlib)

## 5. `-m32` (ILP32) 主机测试暴露的两类可移植性缺陷

`unit-tests-32bit` 用 `-m32` 构建主机测试。64 位主机上全绿的用例，在 ILP32 下曾整组
SEGFAULT / 失败。这两类缺陷与"指针截断"无关，值得单独记录：

### 5a. TLSF 尺寸分级：<32B 与 32..63B 共用 `fl = 0`
<!-- KI-010 -->

`runtime/lua_heap.hpp` 的 `mapping_insert()` 把 `fl` 算成 `msb - FL_INDEX_SHIFT`，
于是 32..63B 的块与 16..31B 的块落进同一个 `fl = 0`，而 `sl` 仍按 `size ^ (1<<msb)`
计算——`sl` 随尺寸单调递增的前提被破坏。一次 40B 请求会命中 `sl = 12` 的 24B 空闲块，
返回只有 16B payload 的块。**32 位下 `MIN_BLOCK_SIZE = 16`，16/24B 小块远多于 64 位**，
Lua GC 第一次 `lua_close` 释放就写穿相邻块头（`remove_free_block` 里
`node->prev_free` 是垃圾指针），表现为 15 个 Lua 用例 SEGFAULT。

**修复：** `fl = msb - FL_INDEX_SHIFT + 1`（槽位 0 专用于 <32B 小块），
`FL_INDEX_COUNT` 相应 `+2`。回归用例：
`LuaHeapMappingTest.SmallFreeBlockDoesNotSatisfyLargerRequest`（40B 写入后校验 64B
guard 区未被破坏）。

### 5b. 32 位 `uintptr_t` 上的 `vaddr >> 39` 是未定义行为
<!-- KI-011 -->

`arch/arm/cortex-a/mmu/mmu_manager.cpp` 按 AArch64 四级页表取索引时直接写
`vaddr >> 39/30/21/12`。`-m32` 下 `uintptr_t` 只有 32 位，移位量 ≥ 位宽是 UB；
x86 只取移位量低 5 位，`>> 39` 实际等价于 `>> 7`。于是 L0 索引变成 `vaddr` 的
bit7..15——每 128 字节就换一项、每 64KB 回绕一次；128MB 内核映射会反复重建
页表子树，4MB 页表池瞬间耗尽，`map_kernel_regions()` 整体失败（5 个 MMU 用例
报 `translate()` 失败）。

**修复：** 引入 `split_va()`，先把 `vaddr` 提升为 `uint64_t` 再移位，四级索引统一
由它产出。AArch64 固件行为不变（`uintptr_t` 本就是 64 位），只是让主机测试能真实
覆盖页表逻辑。

**教训：** 这两个缺陷都只在 ILP32 下可见，64 位主机测试无法替代 `-m32` 门禁；
新增位运算/尺寸分级逻辑时，应同时检查移位量是否可能超过 `sizeof(uintptr_t) * 8`。

## Apollo3 GPIO 位域与读分组缺陷（F2/F3，硬件阻塞项）
<!-- KI-012 / KI-013 -->

**状态：已按 Apollo3 Blue 官方寄存器表重写（2026-11-07，未真机验证）。**
**仍是硬件阻塞项**，因为主控芯片型号尚未确认，见文末「上真机前置条件」。

### 核查结论：比原记录更严重

原记录只写了「位域编码错」和「读分组错」。逐条核对 AmbiqSuite SDK 后发现
**旧实现的整张寄存器偏移表都是错的**，GPIO 读写从未落到数据寄存器：

| 旧宏 | 偏移 | 该偏移的真实寄存器 |
|---|---|---|
| `AM_REG_GPIO_CFG_A` | 0x010 | PADREGE（pads 16-19 配置） |
| `AM_REG_GPIO_WTS_A` | 0x030 | PADREGM（pads 48-49 配置） |
| `AM_REG_GPIO_WTC_A` | 0x040 | CFGA（pads 0-7 输出类型） |
| `AM_REG_GPIO_WTT_A` | 0x050 | CFGE（pads 32-39 输出类型）；**Apollo3 无 WTT 寄存器** |
| `AM_REG_GPIO_RD_A` | 0x060 | **PADKEY**（配置锁密钥寄存器） |

即旧 `read_pin()` 读的是 PADKEY 的锁存值而非引脚电平，`set_pin()` 写的是
pad 配置字。此外 PADKEY 从未解锁，`PADnFNCSEL` 从未设为 GPIO(0x3)，
`PADnINPEN` 从未使能（按手册此时读回恒 0）。

- **F2（位域编码错误）**：旧 `init_pin` 把 pull 编码成 `(1u<<2)`/`(2u<<2)`
  写进 4bit 字段。该字段是 CFG：`bit0=INCFG, bit[2:1]=OUTCFG, bit3=INTD`，
  所以 PullUp 实际把输出配成开漏、PullDown 实际置位中断判别位。上下拉属于
  **PADREG**（每 pad 8bit）：`bit0=PADnPULL, bit1=PADnINPEN,
  bit2=PADnSTRNG, bit[5:3]=PADnFNCSEL(0x3=GPIO), bit[7:6]=PADnRSEL`。
  注：PADnPULL 只使能**上拉**，PADnRSEL 仅在 I2C 能力引脚上选阻值；
  **Apollo3 没有通用下拉**，`GpioPull::PullDown` 现退化为无上下拉。
- **F3（读分组错误）**：旧 `group_reg()` 按 `pin/16` 分四组、`bit=pin%16`。
  真实布局只有两组：RDA(0x080, GPIO 0-31) / RDB(0x084, GPIO 32-49)，
  位号 `pin & 0x1F`。SDK 的 `am_hal_gpio_input_read(n)` 用
  `RDA + ((n & 0x20) >> 3)` 选寄存器（0x20>>3 == 4），与此一致。
  WTS/WTCA/WTA 同样按 bit5 分 A/B 两组。

### 权威寄存器表（Apollo3 Blue，base 0x40010000）

| 偏移 | 寄存器 | 分组 |
|---|---|---|
| 0x000–0x030 | PADREGA..M | 4 pads/word，8 bit/pad |
| 0x040–0x058 | CFGA..G | 8 pads/word，4 bit/pad |
| 0x060 | PADKEY | 写 0x73 解锁 / 写 0 上锁 |
| 0x080 / 0x084 | RDA / RDB | 输入 0-31 / 32-49 |
| 0x088 / 0x08C | WTA / WTB | 输出数据 |
| 0x090 / 0x094 | WTSA / WTSB | 写后置位 |
| 0x098 / 0x09C | WTCA / WTCB | 写后清零 |

### 已做的修复

- 新增 `boards/xiaomi/miband8/apollo_gpio_regs.hpp`：把偏移表、分组与位域
  编码抽成 header-only `constexpr` 纯函数，供 HAL 与 host 测试共用。
- 重写 `Apollo3GpioHal`：init_pin 走 PADKEY 解锁 → 改 PADREG（FNCSEL=GPIO、
  输入使能、上拉）→ 改 CFG（输出推挽 / INCFG / INTD 归零）→ PADKEY 上锁；
  read/set 改用 RDA/RDB、WTSA/WTSB、WTCA/WTCB 的 bit5 分组；toggle 改为对
  WTA/WTB 做 `^=`（Apollo3 无 WTT，SDK 的 toggle 宏同理，**ISR 与任务并发
  翻转需调用方加临界区**）。
- 新增 `tests/unit/test_miband8_gpio_regs.cpp`：13 项回归测试覆盖偏移表、
  分组、位号、位域编码、PADKEY 序列与影子寄存器不串脚。
- `board.h` 的 `PIN_BUTTON_SIDE` 去掉「必须落在 0-15」限制。

### 核查来源

- AmbiqSuite SDK `utils/am_util_regdump.c`（g_sRegdumpGPIO[] 偏移表）
  https://gitee.com/cocos_yang/hal_ambiq/blob/main/utils/am_util_regdump.c
- AmbiqSuite `mcu/apollo3/hal/am_hal_gpio.h`（input_read / output_set 宏）
  https://gitee.com/Darber-Wear-Middle/Ambiq2ApolloSuiteSDK/blob/master/mcu/apollo3/hal/am_hal_gpio.h
- Apollo3 Blue MCU Datasheet v0.10.0 §11.7（Table 621/623/649/662–679）
  https://cdn.sparkfun.com/assets/c/1/b/7/6/Apollo3_Blue_MCU_Data_Sheet_v0_10_0.pdf
- Apollo3 Porting Guide（am_hal_gpio_pincfg_t 位域映射注释）
  https://contentportal.ambiq.com/documents/20123/388380/Apollo3-Porting-UsersGuide.pdf
- Apollo3 SVD 寄存器字段（PADREGA / CFGA）
  https://www.chipselect.org/peripheral_id.php?id=94871
- Zephyr 邮件列表（RDA 前 32 脚 / RDB 后 18 脚）
  https://lists.zephyrproject.org/g/devel/topic/82365367

<!-- KI-014 -->
### 上真机前置条件（仍是阻塞项）

1. **确认主控型号**。`board.h` 全篇按 Apollo3 Blue 描述（96 MHz、1 MB Flash、
   384 KB SRAM、50 GPIO），但 Mi Band 8 量产机疑为 **Apollo4 Blue Lite
   (AMA4BL)**（192 MHz、2 MB MRAM、1.4 MB SRAM）。两者 GPIO 基址/偏移/位域
   是否兼容**未核实**。型号确认前，本实现只能保证「符合 Apollo3 手册」，
   不能保证真机可用；须按 Apollo4 手册复核后方可改动寄存器常量。
2. `GpioPull::PullDown` 与 `GpioMode::Alternate/Analog` 未实现，接口层无错误
   返回值，调用方需自行知悉退化行为。
3. 尚未真机验证：上拉是否生效、按键读数、输出电平、toggle 并发均需实板确认。

---

<!-- KI-015 -->
## KI-015. QuickJS `alloca` 链接失败与 64KB 小池初始化 OOM 栈溢出（2026-12-26）

QuickJS 2024-01-13 引入时固件从未真正实例化 `JsMiniProgramEngine`，`--gc-sections`
丢弃了全部 QuickJS 代码，掩盖了两个 P0 缺陷。一旦固件引用 `JsMiniProgramEngine`：

1. **P0-1 `undefined reference to alloca`（5 处：`quickjs.c` 4 处、`libregexp.c` 1 处）**
   - 根因：两个源文件调用 `alloca()` 却未 `#include <alloca.h>`（glibc 下由
     `<stdlib.h>` 隐式声明掩盖）；AuroraOS 编译参数含 `-ffreestanding -fno-builtin`，
     GCC 不再将 `alloca` 识别为内建，生成外部函数引用，而 newlib libc 不提供 `alloca` 符号。
   - 修复（遵循 `AGENTS.md` §26 不改 vendored 源码的构建适配层方案）：根 `CMakeLists.txt`
     与 `tests/CMakeLists.txt` 对 QuickJS C 源设置 `COMPILE_OPTIONS` 强制包含
     `config/quickjs_compat.h`（有 `<alloca.h>` 则包含，否则回退 `__builtin_alloca`；
     兼容含 `<alloca.h>` 的 newlib 与不含该头的 MinGW-w64）。

2. **P0-2 64KB 池在 `JS_NewContext` 阶段 OOM 并触发 `build_backtrace` 无限递归栈溢出**
   - 现象：`JsMiniProgramEngine<65536>::init()` 或裸 `JsHeap<65536>` + `JS_NewContext`
     在未修复时直接以原生栈溢出崩溃（host Windows 异常码 `0xC00000FD`）。
   - 根因：`JS_ThrowError2` 分配 Error 对象失败回退 `obj = JS_NULL`（`quickjs.c:6644`），
     但 `if (add_backtrace)` 在 `else` 外仍调用 `build_backtrace`；`build_backtrace`
     末尾 `JS_DefinePropertyValue(error_obj, stack, ...)`（`quickjs.c:6610`）对非对象抛
     `TypeError`，此时外层 `in_out_of_memory` 已复位为 `FALSE`，`add_backtrace` 重新为
     真，形成 6 帧递归循环直至物理栈击穿。
   - 修复：
     - 集成层：`JsHeap` 默认 `PoolSize` 由 65536 改为 131072，新增
       `JsHeap::kMinPoolSize = 98304`（96KB，实测裸初始化峰值约 70KB、含绑定约 74KB）；
       `JsMiniProgramEngine::init()` 对 `HeapSize < kMinPoolSize` 安全返回 `false`；
       `Kconfig` 文案同步更正。
     - vendored 本地补丁（经用户明确指示「修复 P0」授权修改 `3rdparty/`）：
       `3rdparty/quickjs/quickjs.c` 中 `build_backtrace` 增加非对象 / `in_out_of_memory`
       入口检查并在构建期间临时置位 `in_out_of_memory` 抑制嵌套 backtrace，
       `JS_ThrowError2` 的 `build_backtrace` 调用增加 `JS_TAG_OBJECT` 条件。
       **升级 QuickJS 版本时必须保留或确认上游已含等价防护（上游注释/代码标记 `AURORA PATCH (KI-015)`）。**
- 回归测试：`tests/unit/test_quickjs_vm.cpp` 的
  `SmallPoolBelowMinimumRefusesInitSafely`、
  `BareRuntimeSmallPoolContextCreationDoesNotRecurseOnOom`（修复前前两者均
  `0xC00000FD` 栈溢出崩溃）与 `OomPropertyChurnStressIsRecoverable`。

---

<!-- KI-016 -->
## KI-016. QuickJS P1 适配：Flash/RAM 占用、C 栈预算与内核堆 OOM PANIC 隔离（2026-12-26）

承接 KI-015 修复完成后继续收口适配评估中发现的 3 项 P1：

1. **P1-1 Flash 增量与 VM 初始化 RAM 过大**
   - 实测基线：接入完整 `JsMiniProgramEngine<131072>` 并开启 `CONFIG_BIGNUM` 时，
     Cortex-M4F 固件 Flash 占用达 `572,592 B`（576 KiB 分区的 **97.11%**，余量仅 16.8 KiB）。
   - 措施：
     - 新增 Kconfig `QUICKJS_BIGNUM`（默认 `n`），根 `CMakeLists.txt` 仅在开启时定义
       `CONFIG_BIGNUM`。去掉非标准 BigFloat/BigDecimal 扩展可省 **27.7 KiB Flash**
       （接入后 `544,216 B` / 92.27%，余量回升至 **44.5 KiB**）；标准 BigInt 不受影响。
     - 新增 Kconfig `QUICKJS_LEAN_INTRINSICS`（固件默认 `y`，Host 默认 `FULL`）与
       `JsIntrinsicProfile::{FULL, WEARABLE_LEAN}`、`set_intrinsic_profile()`。
       WEARABLE_LEAN 经 `JS_NewContextRaw` 仅注册 Base+Eval+JSON+RegExp+Date+MapSet，
       实测裸 VM 初始化内存从 **67.5KB 降到 50.5KB**（每实例省约 17KB RAM）。
     - Kconfig `QUICKJS_ENGINE` help 如实标注 Cortex-M4F 上 QuickJS 的 Flash 成本。

2. **P1-2 JS C 栈上限（原硬编码 32768B）与 4KB 任务栈错配**
   - 措施：
     - 新增 Kconfig `QUICKJS_MAX_STACK_SIZE`（默认 **4096B**）与
       `set_max_stack_size()` / `get_max_stack_size()`（Runtime 存活时调用立即生效）。
       Host 默认仍保持 32KB 以兼容既有测试。
     - miband8 `apps/watch/miband_kernel.hpp` 的 `ui_stack` 从 4KB 扩至 **8KB**
       （`ui_stack[2048]`，`create_task` 直接传 `sizeof(ui_stack)` 防漂移），
       使 4KB JS 栈预算外仍有约 4KB 原生渲染/绑定/ISR 余量（仅 +4KB 静态 BSS）。
     - `begin_execution_budget()` 每次执行前调用 `JS_UpdateStackTop(rt_)` 重新锚定
       栈顶，防止 `init()` 与脚本执行不在同一调用栈深度时栈检查基准漂移。

3. **P1-3 JS 控件与含大引擎的 Screen 冲击 16KB 内核堆触发 OOM PANIC**
   - 根因：全局 `operator new` 走 KernelHeap，耗尽时关中断死循环 PANIC；而 miband8
     内核堆仅 16KB。JS 控件 `new UI::*` 绕过 `JsHeap`；内嵌 32KB `LuaHeap` / 128KB
     `JsHeap` 的 `DynamicWatchFaceScreen` / `DynamicJsWatchFaceScreen` 若用普通 `new`
     分配必超内核堆容量（原 `WatchFaceStoreScreen` 即如此调用，且 `push` 失败会泄漏）。
   - 措施：
     - `apps/js_ui_binding.hpp` 新增 `kernel_heap_has_headroom()` / `new_checked<T>()`，
       每次 `new` 控件（含 `JsScreen`）或 `JsCallbackCtx` 前预检内核堆余量（除对象外
       至少保留 `kKernelHeapSafetyReserve = 2048B` 安全水位），不足时抛
       `JS_ThrowOutOfMemory` 走 JS 异常与熔断路径；`wrap_view` / `JsTextView` / `JsScreen`
       对 `nullptr` 正确返回 `JS_EXCEPTION` 且不破坏 `attached` 所有权状态。
     - 新增 `runtime/static_slot_pool.hpp`（IRQ 临界区保护槽位、placement-new 创建），
       两个动态表盘 Screen 提供 `try_create()`（静态槽位 0 内核堆占用，占用中返回
       `nullptr`）与类级 `operator delete`（配合 `UI::Screen` 虚析构归还槽位）。
       `WatchFaceStoreScreen` 改用 `try_create` + `push` 失败 `delete` 兜底。

- 回归测试（新增 6 项，全部通过）：
  - `QuickJsVmTest.LeanIntrinsicProfileReducesRamAndKeepsCoreBuiltins`
  - `QuickJsVmTest.ConfigurableMaxStackSizeContainsDeepRecursion`
  - `JsUIBindingTest.WidgetAllocationUnderTightKernelHeapFailsGracefullyWithoutPanic`
  - `JsUIBindingTest.DynamicJsWatchFaceSlotTryCreateBypassesKernelHeap`
  - `DynamicWatchFaceTest.DynamicLuaWatchFaceSlotTryCreateBypassesKernelHeap`
  （其中栈测试另验证了正常脚本在预算内通过、无限递归被栈上限终止且恢复求值成功。）
