#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <utility>
#include <vector>

#include "apps/magie/input/magie_button.hpp"
#include "apps/magie/input/magie_input_router.hpp"
#include "apps/magie/power/magie_power_controller.hpp"

namespace {

class MockInputGpioHal final : public auroraos::hal::IGpioHal {
public:
    std::map<uint32_t, bool> levels;
    void init_pin(uint32_t pin, auroraos::hal::GpioMode, auroraos::hal::GpioPull) override {
        if (levels.find(pin) == levels.end()) {
            levels[pin] = false;
        }
    }
    void set_pin(uint32_t pin, bool high) override {
        levels[pin] = high;
    }
    bool read_pin(uint32_t pin) override {
        auto it = levels.find(pin);
        return it != levels.end() ? it->second : false;
    }
    void toggle_pin(uint32_t pin) override {
        set_pin(pin, !read_pin(pin));
    }
};

class MockInputSpiHal final : public auroraos::hal::ISpiHal {
public:
    std::vector<uint8_t> cmds;
    void transmit_byte(uint8_t b) override {
        cmds.push_back(b);
    }
    void transmit(const uint8_t* data, size_t len) override {
        if (data && len == 4 && data[0] == 0x02) {
            cmds.push_back(data[2]);
        }
    }
    void receive(uint8_t* data, size_t len) override {
        if (data) {
            std::memset(data, 0, len);
        }
    }
    void transmit_dma(const uint8_t*, size_t) override {}
    void wait_transmit_complete() override {}
};

class MockImuI2cHal final : public auroraos::hal::II2cHal {
public:
    std::map<std::pair<uint8_t, uint8_t>, uint8_t> regs;
    bool write(uint8_t, const uint8_t*, size_t) override {
        return true;
    }
    bool write_reg(uint8_t dev, uint8_t reg, const uint8_t* data, size_t len) override {
        for (size_t i = 0; i < len; ++i) {
            regs[{dev, static_cast<uint8_t>(reg + i)}] = data[i];
        }
        return true;
    }
    bool read(uint8_t, uint8_t*, size_t) override {
        return true;
    }
    bool read_reg(uint8_t dev, uint8_t reg, uint8_t* data, size_t len) override {
        for (size_t i = 0; i < len; ++i) {
            auto it = regs.find({dev, static_cast<uint8_t>(reg + i)});
            if (it == regs.end()) {
                return false;
            }
            data[i] = it->second;
        }
        return true;
    }
    uint8_t get_reg(uint8_t dev, uint8_t reg) const {
        auto it = regs.find({dev, reg});
        return it != regs.end() ? it->second : 0u;
    }
};

TEST(MagieInputPowerTest, ButtonDebounceShortDoubleAndLongPress) {
    using namespace auroraos::magie::input;
    MagieButtonController btn;
    MagieButtonEvent ev[2];

    // 1. Glitch < 40ms must be rejected
    EXPECT_EQ(btn.poll(true, false, 20, ev, 2), 0u);
    EXPECT_EQ(btn.poll(false, false, 20, ev, 2), 0u);
    EXPECT_FALSE(btn.user_stable_pressed());

    // 2. Short click: press 60ms, release, wait 300ms double-click window
    EXPECT_EQ(btn.poll(true, false, 20, ev, 2), 0u);
    EXPECT_EQ(btn.poll(true, false, 20, ev, 2), 0u); // confirmed press at 40ms
    EXPECT_TRUE(btn.user_stable_pressed());
    EXPECT_EQ(btn.poll(false, false, 20, ev, 2), 0u);
    EXPECT_EQ(btn.poll(false, false, 20, ev, 2), 0u); // confirmed release
    size_t got = 0;
    for (int i = 0; i < 16; ++i) {
        got += btn.poll(false, false, 20, ev, 2);
        if (got > 0) {
            break;
        }
    }
    ASSERT_EQ(got, 1u);
    EXPECT_EQ(ev[0].id, MagieButtonId::kUser);
    EXPECT_EQ(ev[0].action, MagieButtonAction::kShortClick);

    // 3. Double click: press -> release -> second press within 300ms fires immediately
    EXPECT_EQ(btn.poll(true, false, 40, ev, 2), 0u);
    EXPECT_EQ(btn.poll(false, false, 40, ev, 2), 0u);
    EXPECT_EQ(btn.poll(false, false, 40, ev, 2), 0u);
    ASSERT_EQ(btn.poll(true, false, 40, ev, 2), 1u);
    EXPECT_EQ(ev[0].action, MagieButtonAction::kDoubleClick);
    // Release after double-click must stay silent
    EXPECT_EQ(btn.poll(false, false, 40, ev, 2), 0u);
    EXPECT_EQ(btn.poll(false, false, 400, ev, 2), 0u);

    // 4. Long press on SW2 (power): hold 1000ms fires kLongPress, release stays silent
    EXPECT_EQ(btn.poll(false, true, 40, ev, 2), 0u);
    size_t lp = 0;
    for (int i = 0; i < 55; ++i) {
        lp = btn.poll(false, true, 20, ev, 2);
        if (lp > 0) {
            break;
        }
    }
    ASSERT_EQ(lp, 1u);
    EXPECT_EQ(ev[0].id, MagieButtonId::kPower);
    EXPECT_EQ(ev[0].action, MagieButtonAction::kLongPress);
    EXPECT_EQ(btn.poll(false, false, 40, ev, 2), 0u);
    EXPECT_EQ(btn.poll(false, false, 400, ev, 2), 0u);
}

TEST(MagieInputPowerTest, TouchGestureAndButtonRoutingWithWakeConsume) {
    using namespace auroraos::magie;
    MockInputSpiHal spi;
    MockInputGpioHal gpio;
    auroraos::display::Co5300Driver lcd;
    lcd.configure(&spi, &gpio, 11, 15);
    ASSERT_TRUE(lcd.init(0xC0));

    auto& app = ui::MagieUiApp::instance();
    ASSERT_TRUE(app.init(&lcd, &gpio, 8));
    auto& pwr = power::MagiePowerController::instance();
    pwr.init(&lcd, nullptr, 0xC0);
    auto& router = input::MagieInputRouter::instance();
    router.reset();

    // 1. Swipe left -> switches from Ornament to WatchFace
    auroraos::input::Cst820Point pt{};
    pt.pressed = true;
    pt.finger_count = 1;
    pt.x = 160;
    pt.y = 200;
    router.feed_touch(pt, 100, app, pwr);
    pt.x = 100;
    router.feed_touch(pt, 140, app, pwr);
    pt.x = 40;
    router.feed_touch(pt, 180, app, pwr);
    pt.pressed = false;
    pt.finger_count = 0;
    const GestureEvent ev = router.feed_touch(pt, 200, app, pwr);
    EXPECT_EQ(ev.type, GestureType::SWIPE_LEFT);
    EXPECT_EQ(app.current_page(), ui::MagiePage::kWatchFace);

    // 2. Swipe right -> returns to Ornament
    pt.pressed = true;
    pt.finger_count = 1;
    pt.x = 40;
    pt.y = 200;
    router.feed_touch(pt, 500, app, pwr);
    pt.x = 140;
    router.feed_touch(pt, 560, app, pwr);
    pt.pressed = false;
    pt.finger_count = 0;
    router.feed_touch(pt, 600, app, pwr);
    EXPECT_EQ(app.current_page(), ui::MagiePage::kOrnament);

    // 3. Long press on Ornament toggles IMG <-> GIF mode
    const auto before_mode = app.ornament_screen().mode();
    pt.pressed = true;
    pt.finger_count = 1;
    pt.x = 96;
    pt.y = 200;
    router.feed_touch(pt, 1000, app, pwr);
    router.feed_touch(pt, 1900, app, pwr); // >= 800ms long press
    pt.pressed = false;
    pt.finger_count = 0;
    router.feed_touch(pt, 1950, app, pwr);
    EXPECT_NE(app.ornament_screen().mode(), before_mode);

    // 4. Put screen to IDLE via power button short-click, then verify wake touch is consumed
    pwr.toggle_screen_sleep();
    EXPECT_EQ(pwr.state(), power::MagiePowerState::kIdle);
    const auto page_before_wake = app.current_page();

    pt.pressed = true;
    pt.finger_count = 1;
    pt.x = 150;
    pt.y = 200;
    router.feed_touch(pt, 3000, app, pwr);
    EXPECT_EQ(pwr.state(), power::MagiePowerState::kActive);
    EXPECT_EQ(pwr.last_wake_reason(), power::MagieWakeReason::kUserActivity);
    // Swiping during the wake touch must NOT switch page
    pt.x = 30;
    router.feed_touch(pt, 3060, app, pwr);
    pt.pressed = false;
    pt.finger_count = 0;
    router.feed_touch(pt, 3100, app, pwr);
    EXPECT_EQ(app.current_page(), page_before_wake);
}

TEST(MagieInputPowerTest, PowerStateMachineImuWristAndPmicCritical) {
    using namespace auroraos::magie::power;
    MockInputSpiHal spi;
    MockInputGpioHal gpio;
    MockImuI2cHal i2c;

    auroraos::display::Co5300Driver lcd;
    lcd.configure(&spi, &gpio, 11, 15);
    ASSERT_TRUE(lcd.init(0xC0));

    constexpr uint8_t kImuAddr = auroraos::sensor::Qmi8658Driver::kDefaultAddr;
    i2c.regs[{kImuAddr, 0x00}] = 0x05;
    auroraos::sensor::Qmi8658Driver imu;
    imu.configure(&i2c, kImuAddr, -1);
    ASSERT_TRUE(imu.init());

    auto& pwr = MagiePowerController::instance();
    pwr.init(&lcd, &imu, 0xC0);
    EXPECT_EQ(pwr.state(), MagiePowerState::kActive);
    EXPECT_EQ(pwr.target_fps(), 30u);

    // 1. Timeout progression: ACTIVE -> DIM (5s) -> IDLE (3s) -> SLEEP (10s)
    pwr.on_tick(5000);
    EXPECT_EQ(pwr.state(), MagiePowerState::kDim);
    EXPECT_EQ(pwr.target_fps(), 15u);
    EXPECT_LT(lcd.brightness(), 0xC0u);

    pwr.on_tick(3000);
    EXPECT_EQ(pwr.state(), MagiePowerState::kIdle);
    EXPECT_FALSE(pwr.is_display_on());
    EXPECT_EQ(i2c.get_reg(kImuAddr, 0x03) & 0x0Fu, 0x07u); // 31.25 Hz low-power ODR

    pwr.on_tick(10000);
    EXPECT_EQ(pwr.state(), MagiePowerState::kSleep);

    // 2. IMU wrist raise wakes from SLEEP -> ACTIVE and restores 62.5 Hz ODR
    auroraos::sensor::Qmi8658Sample raise{};
    raise.accel_mg_x = 100;
    raise.accel_mg_y = -100;
    raise.accel_mg_z = 980;
    pwr.on_imu_sample(raise, 150);
    EXPECT_EQ(pwr.state(), MagiePowerState::kSleep);
    pwr.on_imu_sample(raise, 200);
    EXPECT_EQ(pwr.state(), MagiePowerState::kActive);
    EXPECT_EQ(pwr.last_wake_reason(), MagieWakeReason::kWristRaise);
    EXPECT_EQ(i2c.get_reg(kImuAddr, 0x03) & 0x0Fu, 0x06u); // 62.5 Hz active ODR

    // 3. IMU wrist drop puts ACTIVE straight to IDLE
    auroraos::sensor::Qmi8658Sample drop{};
    drop.accel_mg_x = 900;
    drop.accel_mg_y = 0;
    drop.accel_mg_z = 100;
    pwr.on_imu_sample(drop, 20);
    EXPECT_EQ(pwr.state(), MagiePowerState::kIdle);

    // 4. PMIC VBUS plug wakes from IDLE -> ACTIVE
    auroraos::power::Axp2101Status st{};
    st.vbus_good = true;
    st.battery_present = true;
    pwr.on_pmic_update(st, 40);
    EXPECT_EQ(pwr.state(), MagiePowerState::kActive);
    EXPECT_EQ(pwr.last_wake_reason(), MagieWakeReason::kChargerPlug);

    // 5. Unplugged low battery (<=5%) locks into CRITICAL; user activity ignored
    st.vbus_good = false;
    pwr.on_pmic_update(st, 4);
    EXPECT_EQ(pwr.state(), MagiePowerState::kCritical);
    EXPECT_FALSE(pwr.notify_user_activity());
    EXPECT_EQ(pwr.state(), MagiePowerState::kCritical);

    // 6. Plugging charger recovers from CRITICAL -> ACTIVE
    st.vbus_good = true;
    pwr.on_pmic_update(st, 6);
    EXPECT_EQ(pwr.state(), MagiePowerState::kActive);
    EXPECT_EQ(pwr.last_wake_reason(), MagieWakeReason::kChargerPlug);
}

} // namespace
