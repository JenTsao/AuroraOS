#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <utility>
#include <vector>

#include "drivers/display/co5300_driver.hpp"
#include "drivers/input/cst820_driver.hpp"
#include "drivers/power/axp2101_driver.hpp"
#include "drivers/rtc/pcf8563_driver.hpp"
#include "drivers/sensor/qmi8658_driver.hpp"

namespace {

class MockI2cHal final : public auroraos::hal::II2cHal {
public:
    std::map<std::pair<uint8_t, uint8_t>, uint8_t> regs;
    bool fail_reads = false;
    bool fail_writes = false;

    uint8_t get_reg(uint8_t dev_addr, uint8_t reg_addr) const {
        auto it = regs.find({dev_addr, reg_addr});
        return it != regs.end() ? it->second : 0u;
    }

    bool write(uint8_t, const uint8_t*, size_t) override {
        return !fail_writes;
    }

    bool write_reg(uint8_t dev_addr, uint8_t reg_addr, const uint8_t* data, size_t len) override {
        if (fail_writes || !data) {
            return false;
        }
        for (size_t i = 0; i < len; ++i) {
            regs[{dev_addr, static_cast<uint8_t>(reg_addr + i)}] = data[i];
        }
        return true;
    }

    bool read(uint8_t, uint8_t*, size_t) override {
        return !fail_reads;
    }

    bool read_reg(uint8_t dev_addr, uint8_t reg_addr, uint8_t* data, size_t len) override {
        if (fail_reads || !data) {
            return false;
        }
        for (size_t i = 0; i < len; ++i) {
            auto it = regs.find({dev_addr, static_cast<uint8_t>(reg_addr + i)});
            if (it == regs.end()) {
                return false;
            }
            data[i] = it->second;
        }
        return true;
    }
};

class MockGpioHal final : public auroraos::hal::IGpioHal {
public:
    std::map<uint32_t, bool> levels;
    std::vector<std::pair<uint32_t, bool>> transitions;

    void init_pin(uint32_t pin, auroraos::hal::GpioMode, auroraos::hal::GpioPull) override {
        if (levels.find(pin) == levels.end()) {
            levels[pin] = false;
        }
    }

    void set_pin(uint32_t pin, bool high) override {
        levels[pin] = high;
        transitions.emplace_back(pin, high);
    }

    bool read_pin(uint32_t pin) override {
        auto it = levels.find(pin);
        return it != levels.end() ? it->second : false;
    }

    void toggle_pin(uint32_t pin) override {
        set_pin(pin, !read_pin(pin));
    }
};

class MockSpiHal final : public auroraos::hal::ISpiHal {
public:
    std::vector<std::vector<uint8_t>> tx_chunks;

    void transmit_byte(uint8_t byte) override {
        tx_chunks.push_back({byte});
    }

    void transmit(const uint8_t* data, size_t len) override {
        if (data && len > 0) {
            tx_chunks.emplace_back(data, data + len);
        }
    }

    void receive(uint8_t* data, size_t len) override {
        if (data && len > 0) {
            std::memset(data, 0, len);
        }
    }

    void transmit_dma(const uint8_t* data, size_t len) override {
        transmit(data, len);
    }

    void wait_transmit_complete() override {}
};

TEST(MagieDriversTest, Axp2101InitStatusAndAdc) {
    MockI2cHal i2c;
    constexpr uint8_t kAddr = auroraos::power::Axp2101Driver::kDefaultAddr;
    i2c.regs[{kAddr, 0x03}] = 0x4A; // IC_TYPE
    i2c.regs[{kAddr, 0x68}] = 0x00; // BAT_DET_CTRL
    i2c.regs[{kAddr, 0x30}] = 0x00; // ADC_CTRL

    auroraos::power::Axp2101Driver pmic;
    pmic.configure(&i2c, kAddr);
    ASSERT_TRUE(pmic.init());
    EXPECT_EQ(pmic.chip_id(), 0x4A);
    EXPECT_EQ(i2c.get_reg(kAddr, 0x68) & 0x01u, 0x01u);
    EXPECT_EQ(i2c.get_reg(kAddr, 0x30) & 0x0Du, 0x0Du);

    // STATUS1: VBUS_GOOD (bit5) + BAT_PRESENT (bit3) = 0x28
    // STATUS2: VINDPM (bit3) + CC charging (2) = 0x0A
    i2c.regs[{kAddr, 0x00}] = 0x28;
    i2c.regs[{kAddr, 0x01}] = 0x0A;
    auroraos::power::Axp2101Status st{};
    ASSERT_TRUE(pmic.read_status(st));
    EXPECT_TRUE(st.vbus_good);
    EXPECT_TRUE(st.battery_present);
    EXPECT_TRUE(st.vindpm_active);
    EXPECT_EQ(st.charge_state, auroraos::power::Axp2101ChargeState::kConstantCurrent);

    // VBAT = 4150 mV -> 0x1036
    i2c.regs[{kAddr, 0x34}] = 0x10;
    i2c.regs[{kAddr, 0x35}] = 0x36;
    i2c.regs[{kAddr, 0xA4}] = 87;
    uint16_t vbat = 0;
    uint8_t pct = 0;
    ASSERT_TRUE(pmic.read_vbat_mv(vbat));
    ASSERT_TRUE(pmic.read_battery_percent(pct));
    EXPECT_EQ(vbat, 4150u);
    EXPECT_EQ(pct, 87u);

    i2c.fail_reads = true;
    EXPECT_FALSE(pmic.read_status(st));
}

TEST(MagieDriversTest, Pcf8563SetGetAndVlFlag) {
    MockI2cHal i2c;
    constexpr uint8_t kAddr = auroraos::rtc::Pcf8563Driver::kDefaultAddr;
    i2c.regs[{kAddr, 0x00}] = 0x20; // STOP bit initially set

    auroraos::rtc::Pcf8563Driver rtc;
    rtc.configure(&i2c, kAddr);
    ASSERT_EQ(rtc.init(), auroraos::rtc::RtcError::kOk);
    EXPECT_EQ(i2c.get_reg(kAddr, 0x00) & 0x20u, 0u);

    auroraos::rtc::BrokenDownTime set_t{};
    set_t.year = 2027;
    set_t.month = 1;
    set_t.day = 2;
    set_t.hour = 14;
    set_t.minute = 35;
    set_t.second = 49;
    ASSERT_EQ(rtc.set_time(set_t), auroraos::rtc::RtcError::kOk);
    EXPECT_TRUE(rtc.oscillator_running());

    auroraos::rtc::BrokenDownTime got_t{};
    ASSERT_EQ(rtc.get_time(got_t), auroraos::rtc::RtcError::kOk);
    EXPECT_EQ(got_t.year, 2027u);
    EXPECT_EQ(got_t.month, 1u);
    EXPECT_EQ(got_t.day, 2u);
    EXPECT_EQ(got_t.hour, 14u);
    EXPECT_EQ(got_t.minute, 35u);
    EXPECT_EQ(got_t.second, 49u);

    // Invalid date rejected without touching I2C
    auroraos::rtc::BrokenDownTime bad_t = set_t;
    bad_t.month = 2;
    bad_t.day = 30;
    EXPECT_EQ(rtc.set_time(bad_t), auroraos::rtc::RtcError::kInvalidArgument);

    // Setting VL bit reports kTimeNotValid
    i2c.regs[{kAddr, 0x02}] |= 0x80u;
    EXPECT_FALSE(rtc.oscillator_running());
    EXPECT_EQ(rtc.get_time(got_t), auroraos::rtc::RtcError::kTimeNotValid);

    int16_t temp = 0;
    EXPECT_EQ(rtc.get_temperature_c_x4(temp), auroraos::rtc::RtcError::kUnsupported);
}

TEST(MagieDriversTest, Qmi8658WhoAmIAndBoardAxisRotation) {
    MockI2cHal i2c;
    constexpr uint8_t kAddr = auroraos::sensor::Qmi8658Driver::kDefaultAddr;
    i2c.regs[{kAddr, 0x00}] = 0x05; // WHO_AM_I

    auroraos::sensor::Qmi8658Driver imu;
    imu.configure(&i2c, kAddr, -1);
    ASSERT_TRUE(imu.init(auroraos::sensor::Qmi8658Rate::kNormal62Hz));
    EXPECT_EQ(i2c.get_reg(kAddr, 0x02), 0x40u);
    EXPECT_EQ(i2c.get_reg(kAddr, 0x03), 0x16u);
    EXPECT_EQ(i2c.get_reg(kAddr, 0x04), 0x56u);
    EXPECT_EQ(i2c.get_reg(kAddr, 0x08), 0x03u);

    // Raw AX=+8192 (+1g), AY=-8192 (-1g), AZ=+8192 (+1g), GX=+6400, GY=-6400, GZ=+6400
    const int16_t vals[6] = {8192, -8192, 8192, 6400, -6400, 6400};
    for (size_t i = 0; i < 6; ++i) {
        const uint16_t u = static_cast<uint16_t>(vals[i]);
        i2c.regs[{kAddr, static_cast<uint8_t>(0x35 + i * 2)}] = static_cast<uint8_t>(u & 0xFFu);
        i2c.regs[{kAddr, static_cast<uint8_t>(0x35 + i * 2 + 1)}] = static_cast<uint8_t>(u >> 8);
    }

    auroraos::sensor::Qmi8658Sample sample{};
    ASSERT_TRUE(imu.read_sample(sample));
    // XY rotated 180 deg around Z -> AX/AY/GX/GY negated, AZ/GZ unchanged
    EXPECT_EQ(sample.raw_ax, -8192);
    EXPECT_EQ(sample.raw_ay, 8192);
    EXPECT_EQ(sample.raw_az, 8192);
    EXPECT_EQ(sample.accel_mg_x, -1000);
    EXPECT_EQ(sample.accel_mg_y, 1000);
    EXPECT_EQ(sample.accel_mg_z, 1000);
    EXPECT_EQ(sample.gyro_mdps_x, -100000);
    EXPECT_EQ(sample.gyro_mdps_y, 100000);
    EXPECT_EQ(sample.gyro_mdps_z, 100000);
}

TEST(MagieDriversTest, Cst820TouchDecodeAndClamp) {
    MockI2cHal i2c;
    MockGpioHal gpio;
    constexpr uint8_t kAddr = auroraos::input::Cst820Driver::kDefaultAddr;
    i2c.regs[{kAddr, 0xA7}] = 0xB7;

    auroraos::input::Cst820Driver touch;
    touch.configure(&i2c, &gpio, 17, kAddr, 466, 466);
    touch.reset();
    EXPECT_TRUE(gpio.read_pin(17));

    uint8_t id = 0;
    ASSERT_TRUE(touch.read_chip_id(id));
    EXPECT_EQ(id, 0xB7u);

    // 1 finger at (300 = 0x12C, 500 = 0x1F4 -> clamped to 465)
    i2c.regs[{kAddr, 0x01}] = 0x05; // gesture
    i2c.regs[{kAddr, 0x02}] = 0x01; // finger_count = 1
    i2c.regs[{kAddr, 0x03}] = 0x81; // event bits + X[11:8]=1
    i2c.regs[{kAddr, 0x04}] = 0x2C; // X[7:0]=0x2C -> 300
    i2c.regs[{kAddr, 0x05}] = 0x01; // Y[11:8]=1
    i2c.regs[{kAddr, 0x06}] = 0xF4; // Y[7:0]=0xF4 -> 500 (clamp to 465)

    auroraos::input::Cst820Point pt{};
    ASSERT_TRUE(touch.read_touch(pt));
    EXPECT_TRUE(pt.pressed);
    EXPECT_EQ(pt.gesture, 0x05u);
    EXPECT_EQ(pt.x, 300u);
    EXPECT_EQ(pt.y, 465u);

    // Release
    i2c.regs[{kAddr, 0x02}] = 0x00;
    ASSERT_TRUE(touch.read_touch(pt));
    EXPECT_FALSE(pt.pressed);
    EXPECT_EQ(pt.x, 0u);
    EXPECT_EQ(pt.y, 0u);
}

TEST(MagieDriversTest, Co5300InitAndTwoPixelWindowAlignment) {
    MockSpiHal spi;
    MockGpioHal gpio;

    auroraos::display::Co5300Driver lcd;
    lcd.configure(&spi, &gpio, 11, 15);
    ASSERT_TRUE(lcd.init(0xA5));
    EXPECT_TRUE(lcd.initialized());
    EXPECT_EQ(lcd.brightness(), 0xA5u);

    spi.tx_chunks.clear();
    const auto win = lcd.set_window(3, 5, 100, 200);
    // 2-pixel alignment: start rounded down to even, end rounded up to odd
    EXPECT_EQ(win.x0, 2u);
    EXPECT_EQ(win.y0, 4u);
    EXPECT_EQ(win.x1, 101u);
    EXPECT_EQ(win.y1, 201u);

    // CASET (0x2A) header + 4-byte params, RASET (0x2B) header + 4-byte params
    ASSERT_EQ(spi.tx_chunks.size(), 4u);
    EXPECT_EQ(spi.tx_chunks[0], (std::vector<uint8_t>{0x02, 0x00, 0x2A, 0x00}));
    EXPECT_EQ(spi.tx_chunks[1], (std::vector<uint8_t>{0x00, 0x02, 0x00, 0x65}));
    EXPECT_EQ(spi.tx_chunks[2], (std::vector<uint8_t>{0x02, 0x00, 0x2B, 0x00}));
    EXPECT_EQ(spi.tx_chunks[3], (std::vector<uint8_t>{0x00, 0x04, 0x00, 0xC9}));
}

} // namespace
