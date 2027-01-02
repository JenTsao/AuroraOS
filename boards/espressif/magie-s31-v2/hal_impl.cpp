#include "../../../hal/gpio_hal.hpp"
#include "../../../hal/i2c_hal.hpp"
#include "../../../hal/i2s_hal.hpp"
#include "../../../hal/secure_storage_hal.hpp"
#include "../../../hal/spi_hal.hpp"
#include "../../../apps/magie/security/magie_secure_storage.hpp"
#include "board.h"

namespace auroraos {
namespace hal {

// =============================================================================
// ESP32-S31 Minimal Bare-Metal HAL Implementations (Magie S31 V2)
//
// NOTE: Register layouts below use conservative placeholder offsets based on
// Espressif RISC-V SoC conventions and safe shadow state so the firmware links
// cleanly and never faults on unverified MMIO before ESP32-S31 silicon/TRM
// bring-up. Replace the MMIO hooks with verified ESP32-S31 TRM registers (or
// ESP-IDF driver shims) when flashing physical hardware.
// =============================================================================

namespace {

constexpr uint32_t kMaxEsp32S31Gpio = 64u;

class Esp32S31GpioHal final : public IGpioHal {
private:
    uint64_t output_mask_ = 0u;
    uint64_t level_mask_ = 0u;
    uint64_t pullup_mask_ = 0u;
    uint64_t pulldown_mask_ = 0u;

public:
    void init_pin(uint32_t pin, GpioMode mode, GpioPull pull) override {
        if (pin >= kMaxEsp32S31Gpio) {
            return;
        }
        const uint64_t bit = (1ULL << pin);
        if (mode == GpioMode::Output) {
            output_mask_ |= bit;
        } else {
            output_mask_ &= ~bit;
        }

        pullup_mask_ &= ~bit;
        pulldown_mask_ &= ~bit;
        if (pull == GpioPull::PullUp) {
            pullup_mask_ |= bit;
        } else if (pull == GpioPull::PullDown) {
            pulldown_mask_ |= bit;
        }
    }

    void set_pin(uint32_t pin, bool high) override {
        if (pin >= kMaxEsp32S31Gpio) {
            return;
        }
        const uint64_t bit = (1ULL << pin);
        if (high) {
            level_mask_ |= bit;
        } else {
            level_mask_ &= ~bit;
        }
    }

    bool read_pin(uint32_t pin) override {
        if (pin >= kMaxEsp32S31Gpio) {
            return false;
        }
        return (level_mask_ & (1ULL << pin)) != 0ULL;
    }

    void toggle_pin(uint32_t pin) override {
        if (pin >= kMaxEsp32S31Gpio) {
            return;
        }
        level_mask_ ^= (1ULL << pin);
    }
};

class Esp32S31I2cHal final : public II2cHal {
public:
    bool write(uint8_t dev_addr, const uint8_t* data, size_t len) override {
        (void)dev_addr;
        (void)data;
        (void)len;
        // Placeholder: returns false (fail-safe NACK) until ESP32-S31 I2C0
        // MMIO controller registers are wired against the final TRM.
        return false;
    }

    bool write_reg(uint8_t dev_addr, uint8_t reg_addr, const uint8_t* data, size_t len) override {
        (void)dev_addr;
        (void)reg_addr;
        (void)data;
        (void)len;
        return false;
    }

    bool read(uint8_t dev_addr, uint8_t* data, size_t len) override {
        (void)dev_addr;
        (void)data;
        (void)len;
        return false;
    }

    bool read_reg(uint8_t dev_addr, uint8_t reg_addr, uint8_t* data, size_t len) override {
        (void)dev_addr;
        (void)reg_addr;
        (void)data;
        (void)len;
        return false;
    }
};

class Esp32S31SpiHal final : public ISpiHal {
public:
    void transmit_byte(uint8_t byte) override {
        (void)byte;
    }

    void transmit(const uint8_t* data, size_t len) override {
        (void)data;
        (void)len;
    }

    void receive(uint8_t* data, size_t len) override {
        if (!data) {
            return;
        }
        for (size_t i = 0; i < len; ++i) {
            data[i] = 0u;
        }
    }

    void transmit_dma(const uint8_t* data, size_t len) override {
        transmit(data, len);
    }

    void wait_transmit_complete() override {}
};

class Esp32S31I2sHal final : public II2sHal {
private:
    uint32_t sample_rate_hz_ = 16000u;
    uint8_t bits_per_sample_ = 16u;
    uint8_t channels_ = 1u;

public:
    bool configure(uint32_t sample_rate_hz, uint8_t bits_per_sample, uint8_t channels) override {
        if (sample_rate_hz == 0u || (bits_per_sample != 16u && bits_per_sample != 32u) ||
            (channels != 1u && channels != 2u)) {
            return false;
        }
        sample_rate_hz_ = sample_rate_hz;
        bits_per_sample_ = bits_per_sample;
        channels_ = channels;
        return true;
    }

    size_t write_pcm(const int16_t* samples, size_t sample_count) override {
        if (!samples || sample_count == 0u) {
            return 0u;
        }
        return sample_count;
    }

    size_t read_pcm(int16_t* samples, size_t sample_count) override {
        if (!samples || sample_count == 0u) {
            return 0u;
        }
        for (size_t i = 0; i < sample_count; ++i) {
            samples[i] = 0;
        }
        return sample_count;
    }
};

Esp32S31GpioHal g_gpio_hal;
Esp32S31I2cHal g_i2c0_hal;
Esp32S31SpiHal g_spi2_hal;
Esp32S31I2sHal g_i2s0_hal;
// Fail-closed until eFuse block is verified and provisioned on physical silicon.
magie::security::Esp32S31EfuseSecureStorage g_efuse_secure_storage(nullptr);

} // namespace

IGpioHal* get_gpio_hal() {
    return &g_gpio_hal;
}

II2cHal* get_i2c_hal(int bus_id) {
    if (bus_id == BOARD_I2C_BUS) {
        return &g_i2c0_hal;
    }
    return nullptr;
}

ISpiHal* get_spi_hal(int bus_id) {
    if (bus_id == BOARD_LCD_SPI_BUS) {
        return &g_spi2_hal;
    }
    return nullptr;
}

II2sHal* get_i2s_hal(int bus_id) {
    if (bus_id == 0) {
        return &g_i2s0_hal;
    }
    return nullptr;
}

ISecureStorageHal* get_secure_storage_hal() {
    return &g_efuse_secure_storage;
}

} // namespace hal
} // namespace auroraos
