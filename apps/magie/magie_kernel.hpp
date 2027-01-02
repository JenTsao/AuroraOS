#ifndef AURORA_MAGIE_KERNEL_HPP
#define AURORA_MAGIE_KERNEL_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "arch_api.hpp"
#include "axp2101_driver.hpp"
#include "board.h"
#include "co5300_driver.hpp"
#include "cst820_driver.hpp"
#include "es8311_driver.hpp"
#include "frame_scheduler_v2.hpp"
#include "magie_acc_proto.hpp"
#include "magie_app_bridge.hpp"
#include "magie_app_launcher.hpp"
#include "magie_asset_player.hpp"
#include "magie_haptic.hpp"
#include "magie_input_router.hpp"
#include "magie_ota_security.hpp"
#include "magie_power_controller.hpp"
#include "magie_sync_proto.hpp"
#include "magie_ui_app.hpp"
#include "memory.hpp"
#include "pcf8563_driver.hpp"
#include "qmi8658_driver.hpp"
#include "secure_storage_hal.hpp"
#include "syscall_dispatcher.hpp"
#include "task.hpp"
#include "uart.h"

extern "C" uint32_t _psram_start;
extern "C" uint32_t _psram_end;

namespace auroraos {
namespace magie {

struct MagieSystemState {
    bool pmic_ready = false;
    bool rtc_ready = false;
    bool imu_ready = false;
    bool touch_ready = false;
    bool display_ready = false;
    bool audio_ready = false;
    bool storage_mounted = false;

    uint32_t ui_frames = 0;
    uint32_t daemon_ticks = 0;
    auroraos::power::Axp2101Status pmic_status{};
    uint16_t vbat_mv = 0;
    uint8_t battery_pct = 0;
    sensor::Qmi8658Sample imu_sample{};
    auroraos::input::Cst820Point last_touch{};
    bool user_button_pressed = false;
    bool power_button_pressed = false;
};

inline MagieSystemState& system_state() noexcept {
    static MagieSystemState state;
    return state;
}

inline auroraos::power::Axp2101Driver& pmic_driver() noexcept {
    static auroraos::power::Axp2101Driver drv;
    return drv;
}

inline rtc::Pcf8563Driver& rtc_driver() noexcept {
    static rtc::Pcf8563Driver drv;
    return drv;
}

inline sensor::Qmi8658Driver& imu_driver() noexcept {
    static sensor::Qmi8658Driver drv;
    return drv;
}

inline auroraos::input::Cst820Driver& touch_driver() noexcept {
    static auroraos::input::Cst820Driver drv;
    return drv;
}

inline display::Co5300Driver& display_driver() noexcept {
    static display::Co5300Driver drv;
    return drv;
}

inline auroraos::audio::Es8311Driver& audio_driver() noexcept {
    static auroraos::audio::Es8311Driver drv;
    return drv;
}

inline media::MagieHapticService& haptic_service() noexcept {
    static media::MagieHapticService svc;
    return svc;
}

inline media::MagieAssetManager& asset_manager() noexcept {
    static media::MagieAssetManager mgr;
    return mgr;
}

inline proto::AccHostSession& acc_session() noexcept {
    static proto::AccHostSession sess;
    return sess;
}

inline proto::MagieSyncService& sync_service() noexcept {
    static proto::MagieSyncService svc;
    return svc;
}

inline security::MagieOtaSecurity& ota_security() noexcept {
    static security::MagieOtaSecurity ota;
    return ota;
}

inline miniapp::MagieMiniAppLauncher& miniapp_launcher() noexcept {
    static miniapp::MagieMiniAppLauncher launcher;
    return launcher;
}

inline void register_builtin_rle565_assets() noexcept {
    // Compact 16x16 RLE565 built-in pendant assets (static IMG + 2-frame GIF)
    static constexpr uint8_t kStaticBadgeRle[] = {
        32, 0xFF, 0x07, // 2 rows cyan
        96, 0x1F, 0xF8, // 6 rows magenta
        96, 0xE8, 0x07, // 6 rows mint
        32, 0xFF, 0x07, // 2 rows cyan
    };
    static constexpr uint8_t kGifFrameARle[] = {
        64,  0x20, 0xFD, // 4 rows amber
        128, 0xFF, 0x07, // 8 rows cyan
        64,  0x20, 0xFD, // 4 rows amber
    };
    static constexpr uint8_t kGifFrameBRle[] = {
        64,  0x1F, 0xF8, // 4 rows magenta
        128, 0xE8, 0x07, // 8 rows mint
        64,  0x1F, 0xF8, // 4 rows magenta
    };
    static constexpr media::MagieFrameDesc kStaticFrames[1] = {
        {16u, 16u, 0u, true, kStaticBadgeRle, sizeof(kStaticBadgeRle)},
    };
    static constexpr media::MagieFrameDesc kGifFrames[2] = {
        {16u, 16u, 300u, true, kGifFrameARle, sizeof(kGifFrameARle)},
        {16u, 16u, 300u, true, kGifFrameBRle, sizeof(kGifFrameBRle)},
    };

    asset_manager().reset();
    asset_manager().register_asset({"aurora_badge", media::MagieAssetKind::kImage, kStaticFrames, 1u});
    asset_manager().register_asset({"aurora_pulse", media::MagieAssetKind::kGif, kGifFrames, 2u});
}

inline void print_u32(uint32_t val) {
    char buf[12];
    int i = 0;
    if (val == 0u) {
        uart_putc('0');
        return;
    }
    while (val > 0u && i < 11) {
        buf[i++] = static_cast<char>('0' + (val % 10u));
        val /= 10u;
    }
    while (i > 0) {
        uart_putc(buf[--i]);
    }
}

inline void print_hex32(uint32_t val) {
    uart_puts("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        const uint32_t nib = (val >> shift) & 0xFu;
        uart_putc(static_cast<char>(nib < 10u ? ('0' + nib) : ('A' + (nib - 10u))));
    }
}

inline void probe_board_peripherals() {
    MagieSystemState& st = system_state();
    hal::IGpioHal* gpio = hal::get_gpio_hal();
    hal::II2cHal* i2c = hal::get_i2c_hal(BOARD_I2C_BUS);
    hal::ISpiHal* spi = hal::get_spi_hal(BOARD_LCD_SPI_BUS);

    pmic_driver().configure(i2c, I2C_ADDR_PMIC);
    st.pmic_ready = pmic_driver().init();
    uart_puts(st.pmic_ready ? "[magie] PMIC AXP2101/TG28-ESP: OK\n"
                            : "[magie] PMIC AXP2101/TG28-ESP: deferred (I2C stub/NACK)\n");

    rtc_driver().configure(i2c, I2C_ADDR_RTC);
    st.rtc_ready = (rtc_driver().init() == rtc::RtcError::kOk);
    uart_puts(st.rtc_ready ? "[magie] RTC PCF8563: OK\n"
                           : "[magie] RTC PCF8563: deferred (I2C stub/NACK)\n");

    imu_driver().configure(i2c, I2C_ADDR_IMU, BOARD_IMU_XY_SIGN);
    st.imu_ready = imu_driver().init();
    uart_puts(st.imu_ready ? "[magie] IMU QMI8658A: OK\n"
                           : "[magie] IMU QMI8658A: deferred (I2C stub/NACK)\n");

    touch_driver().configure(i2c, gpio, PIN_TOUCH_RST, I2C_ADDR_TOUCH, DISPLAY_WIDTH, DISPLAY_HEIGHT);
    touch_driver().reset();
    uint8_t touch_id = 0;
    st.touch_ready = touch_driver().read_chip_id(touch_id);
    uart_puts(st.touch_ready ? "[magie] Touch CST820: OK\n"
                             : "[magie] Touch CST820: deferred (I2C stub/NACK)\n");

    display_driver().configure(spi, gpio, PIN_LCD_CS, PIN_LCD_RST);
    st.display_ready = display_driver().init();
    if (st.display_ready) {
        display_driver().set_window(0, 0, DISPLAY_WIDTH - 1, DISPLAY_HEIGHT - 1);
        uart_puts("[magie] Display CO5300 466x466 QSPI: initialized\n");
    }

    audio_driver().configure(i2c, hal::get_i2s_hal(0), gpio, PIN_AUDIO_PA_CTRL, I2C_ADDR_CODEC);
    st.audio_ready = audio_driver().init();
    uart_puts(st.audio_ready ? "[magie] Audio ES8311+NS4150B: OK\n"
                             : "[magie] Audio ES8311+NS4150B: deferred (I2C stub/NACK)\n");

    haptic_service().init(gpio, PIN_HAPTIC);
    register_builtin_rle565_assets();
    acc_session().reset();
    sync_service().bind(&rtc_driver(), &asset_manager());
    ota_security().reset();
    ota_security().begin_pending_verify();
    miniapp_launcher().reset();
}

// =============================================================================
// 1. UI Render Task (Priority: Realtime)
// =============================================================================
inline void magie_ui_task() {
    MagieSystemState& st = system_state();
    ui::MagieUiApp& app = ui::MagieUiApp::instance();
    power::MagiePowerController& pwr = power::MagiePowerController::instance();
    for (;;) {
        if (st.display_ready && pwr.is_display_on()) {
            ui::MagieUiTelemetry t{};
            t.battery_pct = st.battery_pct;
            t.vbat_mv = st.vbat_mv;
            t.charge_state = st.pmic_status.charge_state;
            t.vbus_good = st.pmic_status.vbus_good;
            t.imu_active = st.imu_ready;
            t.storage_mounted = st.storage_mounted;
            t.te_sync_enabled = app.te_sync_enabled();
            t.brightness = display_driver().brightness();
            if (st.rtc_ready) {
                rtc::BrokenDownTime now{};
                if (rtc_driver().get_time(now) == rtc::RtcError::kOk) {
                    t.year = now.year;
                    t.month = now.month;
                    t.day = now.day;
                    t.hour = now.hour;
                    t.minute = now.minute;
                    t.second = now.second;
                }
            }
            app.sync_telemetry(t);
            app.on_frame_render();
            ++st.ui_frames;
        }
        FrameSchedulerV2::instance().wait_for_next_frame();
    }
}

// =============================================================================
// 2. Sensor / PMIC / Touch / Button Daemon Task (Priority: High, 50 Hz / 20 ms)
// =============================================================================
inline void magie_daemon_task() {
    constexpr uint32_t kDaemonPeriodMs = 20u;
    MagieSystemState& st = system_state();
    hal::IGpioHal* gpio = hal::get_gpio_hal();
    ui::MagieUiApp& app = ui::MagieUiApp::instance();
    power::MagiePowerController& pwr = power::MagiePowerController::instance();
    input::MagieInputRouter& router = input::MagieInputRouter::instance();

    for (;;) {
        ++st.daemon_ticks;
        const uint32_t now_ms = st.daemon_ticks * kDaemonPeriodMs;

        if (gpio) {
            const bool user_lvl = gpio->read_pin(PIN_BUTTON_USER);
            const bool pwr_lvl = gpio->read_pin(PIN_BUTTON_POWER);
            st.user_button_pressed = (user_lvl == (BUTTON_USER_ACTIVE_LEVEL != 0));
            st.power_button_pressed = (pwr_lvl == (BUTTON_POWER_ACTIVE_LEVEL != 0));
            router.feed_buttons(st.user_button_pressed, st.power_button_pressed, kDaemonPeriodMs, app, pwr);
        }

        if (st.touch_ready && touch_driver().read_touch(st.last_touch)) {
            router.feed_touch(st.last_touch, now_ms, app, pwr);
        }

        if (st.imu_ready && imu_driver().read_sample(st.imu_sample)) {
            pwr.on_imu_sample(st.imu_sample, kDaemonPeriodMs);
        }

        // Poll PMIC at 1 Hz (every 50 ticks * 20 ms)
        if (st.pmic_ready && (st.daemon_ticks % 50u) == 0u) {
            if (pmic_driver().read_status(st.pmic_status)) {
                pmic_driver().read_vbat_mv(st.vbat_mv);
                pmic_driver().read_battery_percent(st.battery_pct);
                pwr.on_pmic_update(st.pmic_status, st.battery_pct);
            }
        }

        pwr.on_tick(kDaemonPeriodMs);
        haptic_service().on_tick(kDaemonPeriodMs);
        asset_manager().advance_time(kDaemonPeriodMs);
        ota_security().on_tick(kDaemonPeriodMs);
        Scheduler::instance().sleep_ms(kDaemonPeriodMs);
    }
}

// =============================================================================
// 3. UART0 Debug Shell Task (Priority: Normal)
// =============================================================================
inline void handle_shell_command(const char* cmd) {
    const MagieSystemState& st = system_state();

    if (strcmp(cmd, "help") == 0) {
        uart_puts("Magie S31 V2 commands:\n"
                  "  help          - Show commands\n"
                  "  status        - Show PMIC/RTC/IMU/Touch/Display/Audio/Storage/PSRAM state\n"
                  "  power         - Show power state machine and wake reason\n"
                  "  page <0..3>   - Switch round UI screen (0:ornament 1:watch 2:hub 3:power)\n"
                  "  bright <0..3> - Set display brightness preset\n"
                  "  beep          - Play 880 Hz audio confirmation tone\n"
                  "  haptic <0..3> - Trigger haptic feedback waveform\n"
                  "  asset <n|m>   - Next asset (n) or toggle IMG/GIF mode (m)\n"
                  "  acc           - Show H2 pogo accessory session state\n"
                  "  sec           - Show eFuse secure storage & OTA rollback status\n"
                  "  ota confirm   - Confirm current image valid (clear PENDING_VERIFY)\n"
                  "  run <path>    - Launch Lua mini-app from VFS (/storage/*.lua)\n"
                  "  free          - Show KernelHeap usage\n"
                  "  ps            - Show scheduler task counters\n");
        return;
    }

    if (strcmp(cmd, "beep") == 0) {
        const bool ok = miniapp::MagieMiniAppHost::instance().beep(880u, 60u);
        uart_puts(ok ? "Beep played\n" : "Audio codec unavailable\n");
        return;
    }

    if (strncmp(cmd, "haptic ", 7) == 0 && cmd[7] >= '0' && cmd[7] <= '3' && cmd[8] == '\0') {
        const uint8_t pat = static_cast<uint8_t>(cmd[7] - '0');
        miniapp::MagieMiniAppHost::instance().trigger_haptic(pat);
        uart_puts("Haptic pattern triggered\n");
        return;
    }

    if (strcmp(cmd, "asset n") == 0) {
        miniapp::MagieMiniAppHost::instance().next_asset();
        uart_puts("Next asset selected\n");
        return;
    }

    if (strcmp(cmd, "asset m") == 0) {
        miniapp::MagieMiniAppHost::instance().toggle_mode();
        uart_puts("Toggled IMG/GIF mode\n");
        return;
    }

    if (strcmp(cmd, "acc") == 0) {
        const auto& acc = acc_session();
        uart_puts("H2 acc_proto: ");
        uart_puts(acc.connected() ? "CONNECTED name=" : "DISCONNECTED");
        if (acc.connected()) {
            uart_puts(acc.device_info().name);
        }
        uart_puts(" dropped=");
        print_u32(acc.dropped_frames());
        uart_puts("\n");
        return;
    }

    if (strcmp(cmd, "sec") == 0) {
        auto* sec_hal = hal::get_secure_storage_hal();
        const bool provisioned = sec_hal && sec_hal->is_provisioned();
        uart_puts("eFuse key=");
        uart_puts(provisioned ? "PROVISIONED" : "UNPROVISIONED(fail-closed)");
        uart_puts(" OTA=");
        uart_puts(security::MagieOtaSecurity::rollback_state_name(ota_security().rollback_state()));
        uart_puts("\n");
        return;
    }

    if (strcmp(cmd, "ota confirm") == 0) {
        uart_puts(ota_security().confirm_app_valid() ? "OTA image confirmed VALID\n" : "OTA rollback required\n");
        return;
    }

    if (strncmp(cmd, "run ", 4) == 0 && cmd[4] != '\0') {
        const auto res = miniapp_launcher().launch_path(&cmd[4]);
        if (res == miniapp::LaunchResult::kOk) {
            uart_puts("Lua mini-app completed\n");
        } else if (res == miniapp::LaunchResult::kNotFound) {
            uart_puts("Script not found\n");
        } else {
            uart_puts("Lua error: ");
            uart_puts(miniapp_launcher().last_error());
            uart_puts("\n");
        }
        return;
    }

    if (strcmp(cmd, "power") == 0) {
        const power::MagiePowerController& pwr = power::MagiePowerController::instance();
        uart_puts("Power state=");
        uart_puts(power::MagiePowerController::state_name(pwr.state()));
        uart_puts(" wake=");
        uart_puts(power::MagiePowerController::wake_reason_name(pwr.last_wake_reason()));
        uart_puts(" bat=");
        print_u32(pwr.battery_percent());
        uart_puts("% vbus=");
        uart_puts(pwr.vbus_connected() ? "1\n" : "0\n");
        return;
    }

    if (strncmp(cmd, "page ", 5) == 0 && cmd[5] >= '0' && cmd[5] <= '3' && cmd[6] == '\0') {
        const uint8_t idx = static_cast<uint8_t>(cmd[5] - '0');
        ui::MagieUiApp::instance().switch_page(static_cast<ui::MagiePage>(idx));
        uart_puts("Switched page to ");
        print_u32(idx);
        uart_puts("\n");
        return;
    }

    if (strncmp(cmd, "bright ", 7) == 0 && cmd[7] >= '0' && cmd[7] <= '3' && cmd[8] == '\0') {
        static constexpr uint8_t kLevels[4] = {0x40, 0x80, 0xC0, 0xFF};
        const uint8_t lvl = kLevels[static_cast<uint8_t>(cmd[7] - '0')];
        ui::MagieUiApp::instance().set_brightness(lvl);
        uart_puts("Brightness set to ");
        print_u32(lvl);
        uart_puts("\n");
        return;
    }

    if (strcmp(cmd, "status") == 0) {
        uart_puts("Board: magie_s31_v2 (ESP32-S31 RV32IMAC)\n");
        uart_puts("  Storage(/storage): ");
        uart_puts(st.storage_mounted ? "mounted\n" : "unmounted\n");
        uart_puts("  PMIC: ");
        uart_puts(st.pmic_ready ? "OK" : "NACK");
        uart_puts("  RTC: ");
        uart_puts(st.rtc_ready ? "OK" : "NACK");
        uart_puts("  IMU: ");
        uart_puts(st.imu_ready ? "OK" : "NACK");
        uart_puts("  Touch: ");
        uart_puts(st.touch_ready ? "OK" : "NACK");
        uart_puts("  LCD: ");
        uart_puts(st.display_ready ? "OK\n" : "NACK\n");
        uart_puts("  PSRAM pool: ");
        print_hex32(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&_psram_start)));
        uart_puts(" .. ");
        print_hex32(static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&_psram_end)));
        uart_puts("\n");
        return;
    }

    if (strcmp(cmd, "free") == 0) {
        const size_t total = KernelHeap::instance().get_total_memory();
        const size_t free_mem = KernelHeap::instance().get_free_memory();
        const size_t used = (total >= free_mem) ? (total - free_mem) : 0u;
        uart_puts("Heap free=");
        print_u32(static_cast<uint32_t>(free_mem));
        uart_puts(" used=");
        print_u32(static_cast<uint32_t>(used));
        uart_puts(" total=");
        print_u32(static_cast<uint32_t>(total));
        uart_puts(" bytes\n");
        return;
    }

    if (strcmp(cmd, "ps") == 0) {
        uart_puts("ui_frames=");
        print_u32(st.ui_frames);
        uart_puts(" daemon_ticks=");
        print_u32(st.daemon_ticks);
        uart_puts(" active_ticks=");
        print_u32(Scheduler::instance().get_active_ticks());
        uart_puts("\n");
        return;
    }

    if (cmd[0] != '\0') {
        uart_puts("Unknown command. Type 'help'.\n");
    }
}

inline void magie_shell_task() {
    char line[64];
    size_t pos = 0;

    uart_puts("magie> ");
    for (;;) {
        char ch = 0;
        if (uart_getc_nb(&ch)) {
            if (ch == '\r' || ch == '\n') {
                uart_puts("\n");
                line[pos] = '\0';
                handle_shell_command(line);
                pos = 0;
                uart_puts("magie> ");
            } else if ((ch == '\b' || ch == 0x7F) && pos > 0) {
                --pos;
                uart_puts("\b \b");
            } else if (ch >= 0x20 && ch < 0x7F && pos + 1 < sizeof(line)) {
                line[pos++] = ch;
                uart_putc(ch);
            }
        } else {
            Scheduler::instance().sleep_ms(10u);
        }
    }
}

// =============================================================================
// 4. System Idle Task (Priority: Idle)
// =============================================================================
inline void magie_idle_task() {
    for (;;) {
        board_enter_wfi();
    }
}

} // namespace magie
} // namespace auroraos

extern "C" void magie_kernel_main(void) {
    board_hardware_init();

    if (KernelHeap::instance().get_heap_start() == 0) {
        extern uint32_t _heap_start;
        extern uint32_t _heap_end;
        KernelHeap::instance().init(&_heap_start, &_heap_end);
    }

    auroraos::magie::probe_board_peripherals();
    auroraos::magie::power::MagiePowerController::instance().init(&auroraos::magie::display_driver(),
                                                                  &auroraos::magie::imu_driver());
    auroraos::magie::input::MagieInputRouter::instance().reset();
    auroraos::magie::input::MagieInputRouter::instance().bind_launcher(&auroraos::magie::miniapp_launcher());
    auroraos::magie::ui::MagieUiApp::instance().init(&auroraos::magie::display_driver(), auroraos::hal::get_gpio_hal(),
                                                     PIN_LCD_TE);
    auroraos::magie::ui::MagieUiApp::instance().ornament_screen().set_asset_manager(&auroraos::magie::asset_manager());
    auroraos::magie::miniapp::MagieMiniAppHost::instance().bind(
        &auroraos::magie::ui::MagieUiApp::instance(), &auroraos::magie::power::MagiePowerController::instance(),
        &auroraos::magie::asset_manager(), &auroraos::magie::audio_driver(), &auroraos::magie::haptic_service(),
        &auroraos::magie::system_state().last_touch, &auroraos::magie::system_state().imu_sample,
        &auroraos::magie::system_state().vbat_mv);

    auroraos::kernel::SyscallDispatcher::init();
    Scheduler& sched = Scheduler::instance();
    sched.init();

    static uint32_t ui_stack[1024];     // 4 KiB
    static uint32_t daemon_stack[512];  // 2 KiB
    static uint32_t shell_stack[512];   // 2 KiB
    static uint32_t idle_stack[128];    // 512 B

    TaskControlBlock* ui_tcb =
        sched.create_task(auroraos::magie::magie_ui_task, ui_stack, sizeof(ui_stack), TaskPriority::Realtime);
    if (ui_tcb) {
        FrameSchedulerV2::instance().init(30, ui_tcb->scheduler.id);
    }

    sched.create_task(auroraos::magie::magie_daemon_task, daemon_stack, sizeof(daemon_stack), TaskPriority::High);
    sched.create_task(auroraos::magie::magie_shell_task, shell_stack, sizeof(shell_stack), TaskPriority::Normal);
    sched.create_task(auroraos::magie::magie_idle_task, idle_stack, sizeof(idle_stack), TaskPriority::Idle);

    uart_puts("[magie] Scheduler starting (4 tasks: ui, daemon, shell, idle)\n");
    sched.start();
}

#endif // AURORA_MAGIE_KERNEL_HPP
