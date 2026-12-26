#ifndef AURORA_KERNEL_PANIC_HPP
#define AURORA_KERNEL_PANIC_HPP

#include <stdint.h>
#include "arch_api.hpp"

#ifdef AURORA_HOST_TEST
#include <cstdio>
#include <cstdlib>
#else
extern "C" void uart_puts(const char* s);
extern "C" void uart_putc(char c);
#endif

namespace auroraos {
namespace kernel {

using PanicHookFn = void (*)(const char* subsystem, const char* reason, uint32_t code);

// 可选的宿主机测试钩子：允许单元测试拦截 panic 而不终止测试进程。
inline PanicHookFn& panic_hook_slot() noexcept {
    static PanicHookFn hook = nullptr;
    return hook;
}

inline void set_panic_hook(PanicHookFn hook) noexcept {
    panic_hook_slot() = hook;
}

inline void panic_print_hex(uint32_t v) noexcept {
#ifdef AURORA_HOST_TEST
    ::fprintf(stderr, "0x%08X", static_cast<unsigned>(v));
#else
    uart_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        const uint32_t nibble = (v >> shift) & 0xFu;
        uart_putc(nibble < 10u ? static_cast<char>('0' + nibble) : static_cast<char>('A' + nibble - 10u));
    }
#endif
}

// 集中式内核致命错误处理（AGENTS.md §23）：
// 统一关中断、输出子系统/原因/诊断码并以架构安全方式停机（等待看门狗复位），
// 取代散落各处的裸 while(true){}。
[[noreturn]] inline void panic(const char* subsystem, const char* reason, uint32_t code = 0u) noexcept {
    Arch::disable_interrupts();

    if (PanicHookFn hook = panic_hook_slot(); hook != nullptr) {
        hook(subsystem ? subsystem : "kernel", reason ? reason : "fatal", code);
    }

#ifdef AURORA_HOST_TEST
    ::fprintf(stderr, "\n[KERNEL PANIC] [%s] %s (code=0x%08X)\n", subsystem ? subsystem : "kernel",
              reason ? reason : "fatal", static_cast<unsigned>(code));
    ::abort();
#else
    uart_puts("\r\n[KERNEL PANIC] [");
    uart_puts(subsystem ? subsystem : "kernel");
    uart_puts("] ");
    uart_puts(reason ? reason : "fatal");
    if (code != 0u) {
        uart_puts(" code=");
        panic_print_hex(code);
    }
    uart_puts("\r\n");

    // 停机等待硬件看门狗强制复位
    while (true) {
        Arch::wait_for_interrupt();
    }
#endif
}

} // namespace kernel
} // namespace auroraos

#endif // AURORA_KERNEL_PANIC_HPP
