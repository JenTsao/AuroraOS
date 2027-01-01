#include "../kernel/task/task.hpp"
#include "../kernel/task/process.hpp"
#include "syscall.hpp"

namespace auroraos {
namespace apps {

// 对齐 4KB 静态栈用于用户进程 MPU/PMP 保护域（避免热路径堆分配）
alignas(4096) static uint32_t g_sandbox_app_stack[1024];

// This function will be spawned in an isolated User Mode Process!
void sandbox_malicious_task() {
    // 1. Legal Action: System call to print
    sys_print("[SandboxTest] I am an isolated User Mode process. Running legally...\r\n");

    // 2. Illegal Action: Try to write to a privileged memory address.
    // The SysTick Control and Status Register (SYST_CSR) is at 0xE000E010.
    // In Cortex-M, the System Control Space (0xE000E000 to 0xE000EFFF) is
    // ONLY accessible in Privileged mode.
    // If the Process Sandbox is working, the CPU will instantly throw a MemManage/HardFault
    // here and ProcessManager::terminate_process will fault-contain this process!
    sys_print("[SandboxTest] Attempting to hack SysTick (0xE000E010)...\r\n");

    volatile uint32_t* syst_csr = reinterpret_cast<volatile uint32_t*>(0xE000E010);
    *syst_csr = 0; // BAM! This should fault!

    // If we reach here, the sandbox FAILED.
    sys_print("[SandboxTest] SECURITY BREACH! The sandbox failed!\r\n");
    sys_proc_exit(-1);
    while (true) {}
}

void run_sandbox_test() {
    sys_print("[SandboxTest] Spawning isolated malicious User process...\r\n");

    (void)auroraos::kernel::ProcessManager::instance().spawn_user_process(
        "sandbox_test", sandbox_malicious_task, g_sandbox_app_stack, sizeof(g_sandbox_app_stack),
        /*stack_size_pow2=*/12u, TaskPriority::Normal);
}

} // namespace apps
} // namespace auroraos
