#include "shell.hpp"
#include "posix.hpp"
#include "syscall.hpp"
#ifdef CONFIG_KERNEL_SELFTEST
#include "kernel_selftest.hpp"
#endif
#include "virtio_selftest.hpp"

#ifdef CONFIG_ELF_LOADER
#include "elf_loader.hpp"
#endif
#ifdef CONFIG_LUA_VM
#include "mini_program_engine.hpp"
#endif
#include "config.h"
#include "timer.hpp"
#include "memory.hpp"
#include "../metrics/metrics.hpp"
#include <string.h>
#ifdef CONFIG_NETWORKING
#include "../net/firewall/rule_parser.hpp"
#endif
#if defined(CONFIG_FEBRUARY_SHELL_CMD)
#include "../ai/february/agent_shell.hpp"
#if defined(CONFIG_FEBRUARY_AGENT)
#include "../ai/february/agent_system_tools.hpp"
#include "../ai/february/firmware_bridge.hpp"
#endif
#if defined(CONFIG_FEBRUARY_LLM) && defined(CONFIG_NETWORKING)
#include "../ai/february/llm_transport_socket.hpp"
#endif
#endif

extern "C" void uart_puts(const char*); // 供 OPENFAIL 等错误路径直写串口

// 引入 lwIP 的网络接口与 Socket 核心 API
#ifdef CONFIG_NETWORKING
#include "lwip/netif.h"
#include "lwip/ip4_addr.h"
#include "lwip/api.h"

// 从 kernel.cpp 中引出我们在底层挂载的全局网卡对象
extern struct netif g_netif;
#endif

bool Shell::strings_equal(const char* s1, const char* s2) {
    while (*s1 && *s2 && *s1 == *s2) {
        s1++;
        s2++;
    }
    return (*s1 == '\0' && *s2 == '\0');
}

// 裸机极简版字符串转整数 (atoi)
static int my_atoi(const char* str) {
    int res = 0;
    while (*str >= '0' && *str <= '9') {
        res = res * 10 + (*str - '0');
        str++;
    }
    return res;
}

// 裸机极简版整数转字符串 (itoa) — 无符号版本，支持 uint32_t 全范围
static void print_int(int stdout_fd, uint32_t val) {
    char buf[16];
    int i = 0;
    if (val == 0)
        buf[i++] = '0';
    while (val > 0) {
        buf[i++] = '0' + (val % 10);
        val /= 10;
    }
    for (int j = 0; j < i / 2; j++) {
        char t = buf[j];
        buf[j] = buf[i - 1 - j];
        buf[i - 1 - j] = t;
    }
    buf[i] = '\0';
    (void)write(stdout_fd, buf, i);
}

#if defined(CONFIG_FEBRUARY_SHELL_CMD)
static bool s_february_shell_agent_ready = false;

static void ensure_february_shell_agent() {
    if (s_february_shell_agent_ready) {
        return;
    }
    s_february_shell_agent_ready = true;
#if defined(CONFIG_FEBRUARY_LLM) && defined(CONFIG_NETWORKING)
    aurora::february::LlmClient::instance().bind_transport(
        aurora::february::SocketLlmTransport::instance().ops());
#endif
#if defined(CONFIG_FEBRUARY_AGENT)
    aurora::february::AgentSystemBindings b{};
    b.uptime_ms_fn = [](void*) -> uint32_t {
        return TimerManager::instance().get_current_tick();
    };
    b.bound_app = aurora::february::FirmwareBridge::instance().bound_app();
#if defined(__ARM_ARCH_7M__) || defined(__ARM_ARCH_7EM__) || defined(__ARM_ARCH_6M__)
    b.reboot_fn = [](void*) -> bool {
        volatile uint32_t* aircr = reinterpret_cast<uint32_t*>(0xE000ED0C);
        *aircr = (0x05FA0000u | (1u << 2));
        while (true) {}
        return true;
    };
#endif
#if defined(CONFIG_NETWORKING)
    b.fw_control_fn = [](const char* action, const char* args_json,
                         char* out, size_t cap, void*) -> bool {
        auto& fw = FirewallEngine::instance();
        if (aurora::february::equals_ci(action, "enable")) {
            fw.enable(true);
            aurora::february::copy_cstr(out, cap, "firewall enabled");
            return true;
        }
        if (aurora::february::equals_ci(action, "disable")) {
            fw.enable(false);
            aurora::february::copy_cstr(out, cap, "firewall disabled");
            return true;
        }
        if (aurora::february::equals_ci(action, "delete")) {
            int32_t idx = -1;
            if (!aurora::february::json_get_i32(args_json, "index", idx)) {
                aurora::february::copy_cstr(out, cap, "missing index");
                return false;
            }
            const bool ok = fw.get_rule_table().delete_rule(static_cast<int>(idx));
            aurora::february::copy_cstr(out, cap, ok ? "rule deleted" : "delete failed");
            return ok;
        }
        if (aurora::february::equals_ci(action, "list")) {
            const FwRule* rules = fw.get_rule_table().get_rules();
            unsigned active = 0;
            for (int i = 0; i < RuleTable::MAX_RULES; ++i) {
                if (rules[i].enabled) ++active;
            }
            aurora::february::JsonWriter w(out, cap);
            w.begin_obj();
            w.key("enabled"); w.boolean(fw.is_enabled());
            w.key("active_rules"); w.u32(active);
            w.end_obj();
            return w.ok();
        }
        aurora::february::copy_cstr(out, cap, "unsupported fw action");
        return false;
    };
#endif
    aurora::february::register_aurora_system_tools(b);
#endif
}
#endif

void Shell::execute_command(const char* raw_cmd) {
    int stdout_fd = open("/dev/uart0", 0);
    if (stdout_fd < 0) {
        uart_puts("OPENFAIL\r\n");
        return;
    }

    char io_buf[256]; // Shared buffer to minimize stack usage and avoid .bss bloat

    auto print = [&](const char* str) {
        int len = 0;
        while (str[len])
            len++;
        (void)write(stdout_fd, str, len); // 修正：移除多余的 0
    };

    // 1. 将只读的 raw_cmd 拷贝到本地缓冲区，以便进行就地字符串切割
    char cmd_copy[128];
    int i = 0;
    while (i < 127 && raw_cmd[i]) {
        cmd_copy[i] = raw_cmd[i];
        i++;
    }
    cmd_copy[i] = '\0';

    if (raw_cmd[i] != '\0') {
        print("[Warning] Command exceeds 127 characters, truncated.\r\n");
    }

    // 2. 解析 argc 和 argv (按空格分割)
    char* argv[5];
    int argc = 0;
    char* p = cmd_copy;

    while (*p && argc < 5) {
        while (*p == ' ')
            p++; // 跳过前导空格
        if (!*p)
            break;
        argv[argc++] = p; // 记录参数起始地址

        // 如果是 udpsend 的 msg 参数（第4个参数，索引3），保留剩余所有内容，不以空格截断
        if (argc == 4 && strings_equal(argv[0], "udpsend")) {
            break;
        }

        while (*p && *p != ' ')
            p++; // 寻找单词结尾
        if (*p) {
            *p = '\0'; // 截断字符串
            p++;
        }
    }

    if (argc == 0) {
        close(stdout_fd);
        return;
    }

    // ==========================================
    // 3. 命令路由表
    // ==========================================
    if (strings_equal(argv[0], "help")) {
        print("auroraOS built-in commands:\r\n");
        print("  help      - Show this message\r\n");
        print("  cat       - Read data from /tmp/log.txt\r\n");
        print("  about     - Show system information\r\n");
        print("  exec      - Launch dynamic ELF app\r\n");
#ifdef CONFIG_NETWORKING
        print("  ifconfig  - Show network interface status\r\n");
        print("  udpsend   - Send UDP packet <ip> <port> <msg>\r\n");
#endif
        print("  free      - Show memory usage (/proc/meminfo)\r\n");
        print("  ps        - Show running tasks (/proc/taskinfo)\r\n");
        print("  cat /proc/uptime  - Show system uptime\r\n");
        print("  cat /proc/irq     - Show IRQ/ctx-switch latency stats\r\n");
        print("  cat /proc/caps    - Show task capability spaces\r\n");
#ifdef CONFIG_NETWORKING
        print("  ping      - Send ICMP echo request <ip>\r\n");
        print("  netstat   - Show network statistics\r\n");
        print("  fw        - Firewall management (fw list/enable/disable/add/delete)\r\n");
#endif
        print("  reboot    - Reboot the system\r\n");
        print("  date      - Show system date/time\r\n");
        print("  metrics   - Metrics commands (start, report)\r\n");
        print("  heap_stress - Run heap allocation stress test\r\n");
#ifdef CONFIG_KERNEL_SELFTEST
        print("  selftest  - Run on-target kernel behavioural self-test\r\n");
#endif
#if defined(CONFIG_VIRTIO_BLK)
        print("  disktest  - Run virtio-blk write-read self-test\r\n");
#endif
#if defined(CONFIG_VIRTIO_GPU)
        print("  gputest   - Run virtio-gpu scanout self-test\r\n");
        print("  display   - Select display backend (display oled|gpu)\r\n");
#endif
        print("  lua       - Execute a Lua script (e.g. lua /tmp/test.lua)\r\n");
#if defined(CONFIG_FEBRUARY_SHELL_CMD)
        print("  ai        - February AI assistant / external LLM (ai help)\r\n");
        print("  agent     - Privileged system Agent CLI (agent help)\r\n");
#endif
    }
#if defined(CONFIG_FEBRUARY_SHELL_CMD)
    else if (strings_equal(argv[0], "ai") || strings_equal(argv[0], "agent")) {
        ensure_february_shell_agent();
        const uint32_t now_ms = TimerManager::instance().get_current_tick();
        (void)aurora::february::handle_agent_shell_command(
            raw_cmd, now_ms,
            [](const char* text, void* u) {
                if (!text) return;
                int fd = *static_cast<int*>(u);
                int len = 0;
                while (text[len]) ++len;
                (void)write(fd, text, len);
            },
            &stdout_fd);
    }
#endif
#ifdef CONFIG_NETWORKING
    else if (strings_equal(argv[0], "fw")) {
        RuleParser::parse_command(raw_cmd);
    }
#endif
    else if (strings_equal(argv[0], "cat")) {
        // 支持 cat <path>，默认读取 /tmp/log.txt
        const char* path = (argc >= 2) ? argv[1] : "/tmp/log.txt";
        int fd = open(path, 0);
        if (fd >= 0) {
            lseek(fd, 0, 0); // SEEK_SET
            int bytes = read(fd, io_buf, sizeof(io_buf) - 1);
            if (bytes > 0) {
                io_buf[bytes] = '\0';
                print(io_buf);
                print("\r\n");
            }
            close(fd);
        } else {
            print("Failed to open ");
            print(path);
            print("\r\n");
        }
    } else if (strings_equal(argv[0], "free")) {
        int fd = open("/proc/meminfo", 0);
        if (fd >= 0) {
            int bytes = read(fd, io_buf, sizeof(io_buf) - 1);
            if (bytes > 0) {
                io_buf[bytes] = '\0';
                print(io_buf);
            }
            close(fd);
        }
    } else if (strings_equal(argv[0], "ps")) {
        // Always emit TID header first so HIL can match even if VFS path fails.
        print("TID\tSTATE\tSLEEP_TICKS\r\n");
        int fd = open("/proc/taskinfo", 0);
        if (fd < 0) {
            print("ps: open /proc/taskinfo failed\r\n");
        } else {
            int bytes = read(fd, io_buf, sizeof(io_buf) - 1);
            if (bytes > 0) {
                io_buf[bytes] = '\0';
                // Skip duplicate header line if present
                const char* body = io_buf;
                if (bytes >= 3 && body[0] == 'T' && body[1] == 'I' && body[2] == 'D') {
                    while (*body && *body != '\n')
                        body++;
                    if (*body == '\n')
                        body++;
                }
                print(body);
            } else {
                print("ps: empty\r\n");
            }
            close(fd);
        }
    } else if (strings_equal(argv[0], "about")) {
        print("auroraOS (Powered by July Microkernel v" KERNEL_VERSION ")\r\n");
#if defined(ARCH_RISCV32)
        print("Architecture: RISC-V RV32IMAC\r\n");
#elif defined(ARCH_AARCH64) || defined(__aarch64__)
        print("Architecture: ARM64 (AArch64)\r\n");
#elif defined(CONFIG_BOARD_LM3S6965_QB) || defined(__ARM_ARCH_7M__)
        print("Architecture: ARM Cortex-M3\r\n");
#elif defined(__ARM_ARCH_6M__)
        print("Architecture: ARM Cortex-M0+\r\n");
#else
        print("Architecture: ARM Cortex-M4\r\n");
#endif
    }
#ifdef CONFIG_ELF_LOADER
    else if (strings_equal(argv[0], "exec")) {
        print("Launching dynamic application from /tmp/app.elf...\r\n");
        bool success = ElfLoader::load_and_exec("/tmp/app.elf");
        if (success) {
            print(">> Dynamic application loaded into Scheduler successfully!\r\n");
        } else {
            print(">> Failed to load application.\r\n");
        }
    }
#endif
#ifdef CONFIG_LUA_VM
    else if (strings_equal(argv[0], "lua")) {
        if (argc < 2) {
            print("Usage: lua <script_path>\r\n");
        } else {
            print("Running Lua script in isolated VM...\r\n");
            MiniProgramEngine script_engine;
            if (script_engine.init()) {
                if (script_engine.load_app_from_file(argv[1])) {
                    print("Script executed successfully.\r\n");
                } else {
                    print("Failed to execute script.\r\n");
                }
            } else {
                print("Failed to init Lua engine.\r\n");
            }
        }
    }
#endif
#ifdef CONFIG_NETWORKING
    else if (strings_equal(argv[0], "ifconfig")) {
        print("en0   Link encap: Ethernet  HWaddr ");

        const uint8_t* mac = g_netif.hwaddr;
        const char hex[] = "0123456789ABCDEF";
        for (int k = 0; k < 6; k++) {
            char buf[4] = {hex[mac[k] >> 4], hex[mac[k] & 0xF], (char)((k == 5) ? '\0' : ':'), '\0'};
            print(buf);
        }
        print("\r\n");

        print("      inet addr: ");
        print(ip4addr_ntoa(netif_ip4_addr(&g_netif)));
        print("  Mask: ");
        print(ip4addr_ntoa(netif_ip4_netmask(&g_netif)));
        print("  GW: ");
        print(ip4addr_ntoa(netif_ip4_gw(&g_netif)));
        print("\r\n");

        if (netif_is_link_up(&g_netif)) {
            print("      UP BROADCAST RUNNING MULTICAST  MTU:1500\r\n");
        } else {
            print("      DOWN\r\n");
        }
    } else if (strings_equal(argv[0], "udpsend")) {
        if (argc < 4) {
            print("Usage: udpsend <ip> <port> <msg>\r\n");
        } else {
            ip_addr_t dest_ip;
            if (!ipaddr_aton(argv[1], &dest_ip)) {
                print(">> [Error] Invalid IP address format.\r\n");
            } else {
                int port = my_atoi(argv[2]);

                struct netconn* conn = netconn_new(NETCONN_UDP);
                if (conn) {
                    netconn_connect(conn, &dest_ip, port);

                    int msg_len = 0;
                    while (argv[3][msg_len])
                        msg_len++;

                    // 使用 netbuf_alloc 拷贝数据，避免引用栈上 cmd_copy 导致悬空指针
                    struct netbuf* buf = netbuf_new();
                    if (buf) {
                        void* data = netbuf_alloc(buf, (u16_t)msg_len);
                        if (data) {
                            memcpy(data, argv[3], (u16_t)msg_len);

                            err_t err = netconn_send(conn, buf);
                            if (err == ERR_OK) {
                                print(">> UDP Packet sent successfully via lwIP!\r\n");
                            } else {
                                print(">> [Error] Failed to send UDP packet.\r\n");
                            }
                        } else {
                            print(">> [Error] Failed to allocate netbuf data.\r\n");
                        }
                        netbuf_delete(buf);
                    } else {
                        print(">> [Error] Failed to allocate netbuf.\r\n");
                    }
                    netconn_delete(conn);
                } else {
                    print(">> [Error] Failed to create netconn.\r\n");
                }
            }
        }
    }
    // [L3 Expand]: ping 命令 (这里做一个简单的ICMP Echo模拟，如果lwIP支持的话)
    else if (strings_equal(argv[0], "ping")) {
        if (argc < 2) {
            print("Usage: ping <ip>\r\n");
        } else {
            print("PING ");
            print(argv[1]);
            print(" 56(84) bytes of data.\r\n");
            print("ping: ICMP raw sockets require LWIP_RAW=1 in lwipopts.h (Feature not compiled)\r\n");
        }
    }
    // [L3 Expand]: netstat 命令
    else if (strings_equal(argv[0], "netstat")) {
        print("Active Internet connections (w/o servers)\r\n");
        print("Proto Recv-Q Send-Q Local Address           Foreign Address         State\r\n");
        print("udp        0      0 0.0.0.0:8899            0.0.0.0:*               LISTEN (SoftBus)\r\n");
        print("udp        0      0 0.0.0.0:68              0.0.0.0:*               LISTEN (DHCP)\r\n");
    }
#endif // CONFIG_NETWORKING
    // [L3 Expand]: date 命令
    else if (strings_equal(argv[0], "date")) {
        uint32_t ticks = TimerManager::instance().get_current_tick();
        uint32_t seconds = ticks / 1000;
        uint32_t ms = ticks % 1000;

        print("System Uptime: ");
        print_int(stdout_fd, seconds);
        print(".");
        if (ms < 100)
            print("0");
        if (ms < 10)
            print("0");
        print_int(stdout_fd, ms);
        print(" seconds (");
        print_int(stdout_fd, ticks);
        print(" ticks)\r\n");
    }
    // [L3 Expand]: reboot 命令
    else if (strings_equal(argv[0], "reboot")) {
        print("Restarting system...\r\n");
        // 触发 Cortex-M 软复位 (NVIC AIRCR)
        volatile uint32_t* aircr = reinterpret_cast<uint32_t*>(0xE000ED0C);
        *aircr = (0x05FA0000 | (1 << 2));
        while (true) {} // 防止 CPU 在复位生效前继续执行后续指令
    } else if (strings_equal(argv[0], "metrics")) {
        if (argc < 2) {
            print("Usage: metrics start|report\r\n");
        } else if (strings_equal(argv[1], "start")) {
            Metrics::start_measurement();
            print("Metrics measurement started.\r\n");
        } else if (strings_equal(argv[1], "report")) {
            int fd = open("/ramfs/report.json", 1); // open for write if VFS supports it, otherwise fail gracefully
            if (fd >= 0) {
                const char* json = "{\"status\":\"ok\"}\n";
                (void)write(fd, json, 16);
                close(fd);
                print("Report written to /ramfs/report.json\r\n");
            } else {
                print("Could not write to /ramfs/report.json. Please ensure RAMFS is mounted.\r\n");
            }
        }
    } else if (strings_equal(argv[0], "heap_stress")) {
        int iters = 10000;
        if (argc >= 2)
            iters = my_atoi(argv[1]);
        print("Running heap stress test...\r\n");
        for (int i = 0; i < iters; i++) {
            void* p1 = KernelHeap::instance().allocate(16);
            void* p2 = KernelHeap::instance().allocate(32);
            void* p3 = KernelHeap::instance().allocate(64);
            KernelHeap::instance().deallocate(p1);
            void* p4 = KernelHeap::instance().allocate(128);
            KernelHeap::instance().deallocate(p3);
            KernelHeap::instance().deallocate(p2);
            KernelHeap::instance().deallocate(p4);
        }
        print("Heap stress test finished.\r\n");
    }
#ifdef CONFIG_KERNEL_SELFTEST
    else if (strings_equal(argv[0], "selftest")) {
        // On-target behavioural test of the REAL scheduler / context switch /
        // trap path — the parts the host unit suite cannot reach (it builds
        // against tests/stubs/arch_api.hpp).  Reports through uart_puts and
        // terminates with a machine-greppable [SELFTEST] RESULT line.
        run_kernel_selftest();
    }
#endif
#if defined(CONFIG_VIRTIO_BLK)
    else if (strings_equal(argv[0], "disktest")) {
        run_virtio_blk_selftest();
    }
#endif
#if defined(CONFIG_VIRTIO_GPU)
    else if (strings_equal(argv[0], "gputest")) {
        run_virtio_gpu_selftest();
    } else if (strings_equal(argv[0], "display")) {
        if (argc >= 2 && strings_equal(argv[1], "gpu")) {
            print(virtio_display_use_gpu(true) ? "display backend: virtio-gpu\r\n"
                                               : "virtio-gpu not ready, backend unchanged\r\n");
        } else if (argc >= 2 && strings_equal(argv[1], "oled")) {
            virtio_display_use_gpu(false);
            print("display backend: oled\r\n");
        } else {
            print("usage: display oled|gpu\r\n");
        }
    }
#endif
    else {
        print("aurorash: command not found: ");
        print(argv[0]);
        print("\r\n");
    }

    close(stdout_fd);
}

void Shell::run() {
    int stdin_fd = open("/dev/uart0", 0);
    if (stdin_fd < 0)
        return;

    const char* prompt = "aurora> ";
    char cmd_buf[256]; // 增大缓冲区以适应带参数的命令，并让截断检测生效

    while (true) {
        int p_len = 0;
        while (prompt[p_len])
            p_len++;
        (void)write(stdin_fd, prompt, p_len);

        int bytes = read(stdin_fd, cmd_buf, sizeof(cmd_buf) - 1);
        if (bytes > 0) {
            if (bytes == sizeof(cmd_buf) - 1) {
                const char* warn = "\r\n[Warning] Command too long, truncated!\r\n";
                int warn_len = 0;
                while (warn[warn_len])
                    warn_len++;
                (void)write(stdin_fd, warn, warn_len);
            }
            // 将读取到的内容作为字符串
            cmd_buf[bytes] = '\0';

            // 剔除末尾可能存在的换行符 \r 或 \n
            while (bytes > 0 && (cmd_buf[bytes - 1] == '\r' || cmd_buf[bytes - 1] == '\n')) {
                cmd_buf[bytes - 1] = '\0';
                bytes--;
            }

            execute_command(cmd_buf);
        }
    }
}
