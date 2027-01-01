// =============================================================================
// kernel_stubs.cpp — Linker stubs for kernel symbols undefined on host
//
// Provides definitions for symbols declared in kernel/task.hpp with external
// linkage that are normally implemented in firmware-specific .cpp files:
//  - g_current_tcb_ptr / g_next_tcb_ptr  (apps/kernel.cpp on target)
//  - frame_scheduler_is_task_allowed     (apps/kernel.cpp on target)
//
// We include host_prelude.hpp first to resolve the POSIX signal macro
// conflict before pulling in task.hpp.
// =============================================================================

// Force-include the signal macro undef before pulling in task.hpp.
// (The -include CMake flag handles this for test_*.cpp files;  here we
// must do it explicitly because this file is compiled with the same flags.)
#include <signal.h>
#ifdef SIGINT
#undef SIGINT
#endif
#ifdef SIGKILL
#undef SIGKILL
#endif
#ifdef SIGALRM
#undef SIGALRM
#endif
#ifdef SIGUSR1
#undef SIGUSR1
#endif

#include "task.hpp" // Provides TaskControlBlock, Scheduler (resolved via stubs/ path)
#include "../../kernel/core/power/wake_lock_registry.hpp"
#include "../../metrics/metrics.hpp"

// ---------------------------------------------------------------------------
// Global TCB volatile pointers (extern "C" declarations in task.hpp).
// Scheduler::schedule() writes these before calling trigger_context_switch();
// on the host trigger_context_switch() is a no-op stub, so these pointers
// are never dereferenced during unit tests.
// ---------------------------------------------------------------------------
extern "C" {

TaskControlBlock* volatile g_current_tcb_ptr = nullptr;
TaskControlBlock* volatile g_next_tcb_ptr = nullptr;
volatile uint32_t g_switch_start_cycle = 0;

} // extern "C"

namespace Arch {
void (*g_arch_test_mpu_config_hook)(uint8_t idx, const MpuRegion& region) = nullptr;
void (*g_arch_test_mpu_disable_hook)(uint8_t idx) = nullptr;

void host_trigger_context_switch() {
    g_current_tcb_ptr = g_next_tcb_ptr;
}
} // namespace Arch

// ---------------------------------------------------------------------------
// frame_scheduler_is_task_allowed — C-linkage stub
//
// Returns true so Scheduler::schedule() never filters tasks based on
// frame budget during unit tests.
// ---------------------------------------------------------------------------
bool frame_scheduler_is_task_allowed(uint8_t /*priority*/) {
    return true;
}

extern "C" {
#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak)) void kernel_cleanup_task_timers(uint32_t /*task_id*/) {}
__attribute__((weak)) void kernel_process_on_task_exit(uint16_t /*pid*/, uint32_t /*task_id*/) {}
__attribute__((weak)) void kernel_process_on_scheduler_init(void) {}
__attribute__((weak)) bool kernel_validate_process_ptr(uint16_t /*pid*/, uintptr_t /*addr*/, size_t /*len*/,
                                                       bool /*need_write*/) {
    return false;
}
__attribute__((weak)) int kernel_validate_process_code_ptr(uint16_t /*pid*/, uintptr_t /*addr*/) {
    return 0;
}
#else
void kernel_cleanup_task_timers(uint32_t /*task_id*/) {}
void kernel_process_on_task_exit(uint16_t /*pid*/, uint32_t /*task_id*/) {}
void kernel_process_on_scheduler_init(void) {}
bool kernel_validate_process_ptr(uint16_t /*pid*/, uintptr_t /*addr*/, size_t /*len*/, bool /*need_write*/) {
    return false;
}
int kernel_validate_process_code_ptr(uint16_t /*pid*/, uintptr_t /*addr*/) {
    return 0;
}
#endif
}

namespace Arch {
void disable_systick() {}

void enable_systick() {}

void start_wakeup_timer(uint32_t /*ticks*/) {}

uint32_t stop_wakeup_timer() {
    return 0;
}
} // namespace Arch

// Metrics stubs
void Metrics::init() {}

void Metrics::start_measurement() {}

void Metrics::stop_measurement() {}

bool Metrics::is_active() {
    return false;
}

void Metrics::record(MetricId /*id*/, uint32_t /*value*/) {}

void Metrics::inc_net_drop() {}

void Metrics::inc_softbus_register() {}

void Metrics::inc_heap_defrag() {}

LatencyRecorder& Metrics::get_recorder(MetricId /*id*/) {
    static LatencyRecorder dummy;
    return dummy;
}

PowerProfiler& Metrics::get_power_profiler() {
    static PowerProfiler dummy;
    return dummy;
}

uint32_t Metrics::get_net_drops() {
    return 0;
}

uint32_t Metrics::get_softbus_registers() {
    return 0;
}

uint32_t Metrics::get_heap_defrags() {
    return 0;
}

namespace Arch {
void (*g_arch_test_interrupt_hook)() = nullptr;
}

// Weak stub for watchdog_feed — no-op in host tests
void watchdog_feed(uint32_t /*task_priority*/) {}

// System tick counter — normally defined in boot/interrupts.cpp
volatile uint32_t tick_count = 0;

extern "C" void kernel_compensate_global_ticks(uint32_t skipped_ticks) {
    tick_count += skipped_ticks;
}

extern "C" void kernel_release_task_wakelocks(uint32_t task_id) {
    WakeLockRegistry::instance().release_all(task_id);
}

extern "C" [[noreturn]] void aurora_task_exit_trampoline(void) {
    while (true) {}
}

extern "C" void aurora_user_sigreturn_trampoline(void) {}

#include <stdio.h>

extern "C" void sys_print(const char* str) {
    printf("%s", str);
}

extern "C" void kernel_uart_print(const char* str) {
    printf("%s", str);
}

extern "C" {
int (*g_host_uart_getc_nb_hook)(char*) = nullptr;

void uart_puts(const char* str) {
    printf("%s", str);
}

void uart_putc(char /*c*/) {}

int uart_getc_nb(char* c) {
    if (g_host_uart_getc_nb_hook) {
        return g_host_uart_getc_nb_hook(c);
    }
    return 0;
}

// Define linker section boundary symbols for host tests
uintptr_t _flash_start = 0;
uintptr_t _flash_end = 0;
uintptr_t _sdata = 0;
uintptr_t _edata = 0;
uintptr_t _sbss = 0;
uintptr_t _ebss = 0;
uintptr_t _heap_start = 0;
uintptr_t _heap_end = 0;

int* __errno_location() {
    TaskControlBlock* current = Scheduler::instance().get_current_tcb();
    if (current) {
        return &current->errno_val;
    }
    static int global_errno = 0;
    return &global_errno;
}
}

namespace auroraos {
namespace hal {
class ISecureStorageHal;

ISecureStorageHal* get_secure_storage_hal() {
    return nullptr;
}
} // namespace hal
} // namespace auroraos
