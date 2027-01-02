#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "apps/magie/input/magie_input_router.hpp"
#include "apps/magie/media/magie_asset_player.hpp"
#include "apps/magie/media/magie_haptic.hpp"
#include "apps/magie/miniapp/magie_app_bridge.hpp"
#include "apps/magie/miniapp/magie_app_launcher.hpp"
#include "drivers/audio/es8311_driver.hpp"

namespace {

struct AudioEvent {
    std::string kind;
    uint8_t reg;
    uint8_t val;
};

class MockAudioBus {
public:
    std::map<std::pair<uint8_t, uint8_t>, uint8_t> regs;
    std::vector<AudioEvent> trace;
    size_t pcm_written = 0;
    bool pa_level = false;
    bool haptic_level = false;
};

class MockAudioI2cHal final : public auroraos::hal::II2cHal {
public:
    explicit MockAudioI2cHal(MockAudioBus& bus) : bus_(bus) {}
    bool write(uint8_t, const uint8_t*, size_t) override {
        return true;
    }
    bool write_reg(uint8_t dev, uint8_t reg, const uint8_t* data, size_t len) override {
        for (size_t i = 0; i < len; ++i) {
            const uint8_t r = static_cast<uint8_t>(reg + i);
            bus_.regs[{dev, r}] = data[i];
            bus_.trace.push_back({"I2C_W", r, data[i]});
        }
        return true;
    }
    bool read(uint8_t, uint8_t*, size_t) override {
        return true;
    }
    bool read_reg(uint8_t dev, uint8_t reg, uint8_t* data, size_t len) override {
        for (size_t i = 0; i < len; ++i) {
            auto it = bus_.regs.find({dev, static_cast<uint8_t>(reg + i)});
            if (it == bus_.regs.end()) {
                return false;
            }
            data[i] = it->second;
        }
        return true;
    }

private:
    MockAudioBus& bus_;
};

class MockAudioI2sHal final : public auroraos::hal::II2sHal {
public:
    explicit MockAudioI2sHal(MockAudioBus& bus) : bus_(bus) {}
    bool configure(uint32_t, uint8_t, uint8_t) override {
        return true;
    }
    size_t write_pcm(const int16_t* samples, size_t count) override {
        if (!samples || count == 0u) {
            return 0u;
        }
        bus_.pcm_written += count;
        return count;
    }
    size_t read_pcm(int16_t* samples, size_t count) override {
        if (samples) {
            std::memset(samples, 0, count * sizeof(int16_t));
        }
        return count;
    }

private:
    MockAudioBus& bus_;
};

class MockAudioGpioHal final : public auroraos::hal::IGpioHal {
public:
    explicit MockAudioGpioHal(MockAudioBus& bus) : bus_(bus) {}
    void init_pin(uint32_t, auroraos::hal::GpioMode, auroraos::hal::GpioPull) override {}
    void set_pin(uint32_t pin, bool high) override {
        if (pin == 44u) {
            bus_.pa_level = high;
            bus_.trace.push_back({"PA", 44u, high ? 1u : 0u});
        } else if (pin == 45u) {
            bus_.haptic_level = high;
        }
    }
    bool read_pin(uint32_t pin) override {
        if (pin == 44u) {
            return bus_.pa_level;
        }
        if (pin == 45u) {
            return bus_.haptic_level;
        }
        return false;
    }
    void toggle_pin(uint32_t pin) override {
        set_pin(pin, !read_pin(pin));
    }

private:
    MockAudioBus& bus_;
};

class MockMiniAppSpiHal final : public auroraos::hal::ISpiHal {
public:
    void transmit_byte(uint8_t) override {}
    void transmit(const uint8_t*, size_t) override {}
    void receive(uint8_t* d, size_t l) override {
        if (d) {
            std::memset(d, 0, l);
        }
    }
    void transmit_dma(const uint8_t*, size_t) override {}
    void wait_transmit_complete() override {}
};

TEST(MagieMediaMiniAppTest, Rle565DecodeAndGifAssetPlaylist) {
    using namespace auroraos::magie::media;

    // Valid RLE565: 3x 0xF800 (red) + 2x 0x07E0 (green) = 5 pixels
    const uint8_t rle_ok[] = {3, 0x00, 0xF8, 2, 0xE0, 0x07};
    uint16_t pixels[8] = {};
    ASSERT_EQ(decode_rle565(rle_ok, sizeof(rle_ok), pixels, 8), 5u);
    EXPECT_EQ(pixels[0], 0xF800u);
    EXPECT_EQ(pixels[2], 0xF800u);
    EXPECT_EQ(pixels[3], 0x07E0u);
    EXPECT_EQ(pixels[4], 0x07E0u);

    // Overflow & truncated packets rejected cleanly
    EXPECT_EQ(decode_rle565(rle_ok, sizeof(rle_ok), pixels, 4), 0u);
    EXPECT_EQ(decode_rle565(rle_ok, sizeof(rle_ok) - 1u, pixels, 8), 0u);

    // Asset playlist with 1 IMG and 2-frame GIF
    static const MagieFrameDesc kImgFrames[1] = {{2, 2, 0, true, rle_ok, sizeof(rle_ok)}};
    static const MagieFrameDesc kGifFrames[2] = {
        {2, 2, 100, true, rle_ok, sizeof(rle_ok)},
        {2, 2, 150, true, rle_ok, sizeof(rle_ok)},
    };
    MagieAssetManager mgr;
    mgr.reset();
    ASSERT_TRUE(mgr.register_asset({"pendant_a", MagieAssetKind::kImage, kImgFrames, 1}));
    ASSERT_TRUE(mgr.register_asset({"pendant_b", MagieAssetKind::kImage, kImgFrames, 1}));
    ASSERT_TRUE(mgr.register_asset({"sparkle", MagieAssetKind::kGif, kGifFrames, 2}));

    EXPECT_STREQ(mgr.current_asset()->name, "pendant_a");
    ASSERT_TRUE(mgr.next_asset());
    EXPECT_STREQ(mgr.current_asset()->name, "pendant_b");

    // Toggle to GIF mode and verify frame timing wrap-around
    ASSERT_TRUE(mgr.toggle_mode());
    EXPECT_EQ(mgr.mode(), MagieAssetKind::kGif);
    EXPECT_STREQ(mgr.current_asset()->name, "sparkle");
    EXPECT_EQ(mgr.current_frame_index(), 0u);

    EXPECT_FALSE(mgr.advance_time(80));
    EXPECT_TRUE(mgr.advance_time(30)); // 110ms >= 100ms -> frame 1 (10ms carry)
    EXPECT_EQ(mgr.current_frame_index(), 1u);
    EXPECT_TRUE(mgr.advance_time(140)); // 150ms >= 150ms -> wraps to frame 0
    EXPECT_EQ(mgr.current_frame_index(), 0u);
}

TEST(MagieMediaMiniAppTest, Es8311AntiPopOrderVolumeAndBeep) {
    MockAudioBus bus;
    constexpr uint8_t kAddr = auroraos::audio::Es8311Driver::kDefaultAddr;
    bus.regs[{kAddr, 0xFD}] = 0x83;
    bus.regs[{kAddr, 0xFE}] = 0x11;

    MockAudioI2cHal i2c(bus);
    MockAudioI2sHal i2s(bus);
    MockAudioGpioHal gpio(bus);

    auroraos::audio::Es8311Driver codec;
    codec.configure(&i2c, &i2s, &gpio, 44u, kAddr);
    ASSERT_TRUE(codec.init(16000u));
    EXPECT_FALSE(bus.pa_level);

    // Volume 50% -> 127
    ASSERT_TRUE(codec.set_volume(50u));
    EXPECT_EQ(bus.regs.at({kAddr, 0x32}), 127u);

    // Verify anti-pop ordering on start_playback(): DAC unmute (0x31=0x00) BEFORE PA=1
    bus.trace.clear();
    ASSERT_TRUE(codec.start_playback());
    ASSERT_GE(bus.trace.size(), 2u);
    EXPECT_EQ(bus.trace[0].kind, "I2C_W");
    EXPECT_EQ(bus.trace[0].reg, 0x31u);
    EXPECT_EQ(bus.trace[0].val, 0x00u);
    EXPECT_EQ(bus.trace[1].kind, "PA");
    EXPECT_EQ(bus.trace[1].val, 1u);

    // Verify anti-pop ordering on stop_playback(): PA=0 BEFORE DAC mute (0x31=0x60)
    bus.trace.clear();
    ASSERT_TRUE(codec.stop_playback());
    ASSERT_GE(bus.trace.size(), 2u);
    EXPECT_EQ(bus.trace[0].kind, "PA");
    EXPECT_EQ(bus.trace[0].val, 0u);
    EXPECT_EQ(bus.trace[1].kind, "I2C_W");
    EXPECT_EQ(bus.trace[1].reg, 0x31u);
    EXPECT_EQ(bus.trace[1].val, 0x60u);

    // Beep writes PCM samples and leaves PA disabled afterward
    bus.pcm_written = 0;
    ASSERT_TRUE(codec.play_beep(880u, 20u));
    EXPECT_EQ(bus.pcm_written, 320u); // 16000 Hz * 20 ms
    EXPECT_FALSE(bus.pa_level);
}

TEST(MagieMediaMiniAppTest, HapticWaveformCompletesAndTurnsMotorOff) {
    using namespace auroraos::magie::media;
    MockAudioBus bus;
    MockAudioGpioHal gpio(bus);

    MagieHapticService haptic;
    haptic.init(&gpio, 45u);
    EXPECT_FALSE(bus.haptic_level);

    // DoubleClick: 25ms ON -> 40ms OFF -> 25ms ON -> OFF
    ASSERT_TRUE(haptic.trigger(HapticPattern::kDoubleClick));
    EXPECT_TRUE(haptic.is_active());
    EXPECT_TRUE(bus.haptic_level);

    haptic.on_tick(25u);
    EXPECT_TRUE(haptic.is_active());
    EXPECT_FALSE(bus.haptic_level);

    haptic.on_tick(40u);
    EXPECT_TRUE(haptic.is_active());
    EXPECT_TRUE(bus.haptic_level);

    haptic.on_tick(25u);
    EXPECT_FALSE(haptic.is_active());
    EXPECT_FALSE(bus.haptic_level);
}

TEST(MagieMediaMiniAppTest, LuaMiniAppBridgeDrivesMagieHardware) {
    using namespace auroraos::magie;
    MockAudioBus bus;
    constexpr uint8_t kAddr = auroraos::audio::Es8311Driver::kDefaultAddr;
    bus.regs[{kAddr, 0xFD}] = 0x83;
    bus.regs[{kAddr, 0xFE}] = 0x11;

    MockAudioI2cHal i2c(bus);
    MockAudioI2sHal i2s(bus);
    MockAudioGpioHal gpio(bus);
    MockMiniAppSpiHal spi;

    auroraos::display::Co5300Driver lcd;
    lcd.configure(&spi, &gpio, 11u, 15u);
    ASSERT_TRUE(lcd.init(0xC0));

    auroraos::audio::Es8311Driver codec;
    codec.configure(&i2c, &i2s, &gpio, 44u, kAddr);
    ASSERT_TRUE(codec.init(16000u));

    media::MagieHapticService haptic;
    haptic.init(&gpio, 45u);

    media::MagieAssetManager assets;
    assets.reset();

    auto& app = ui::MagieUiApp::instance();
    ASSERT_TRUE(app.init(&lcd, &gpio, 8u));
    auto& pwr = power::MagiePowerController::instance();
    pwr.init(&lcd, nullptr, 0xC0);

    auroraos::power::Axp2101Status pmic_st{};
    pmic_st.vbus_good = true;
    pwr.on_pmic_update(pmic_st, 85u);

    auroraos::input::Cst820Point touch{};
    touch.pressed = true;
    touch.x = 123u;
    touch.y = 234u;
    touch.gesture = 2u;

    auroraos::sensor::Qmi8658Sample imu{};
    imu.accel_mg_z = 995;
    imu.gyro_mdps_x = -12000;
    uint16_t vbat = 4120u;

    miniapp::MagieMiniAppHost::instance().bind(&app, &pwr, &assets, &codec, &haptic, &touch, &imu, &vbat);

    lua_State* L = luaL_newstate();
    ASSERT_NE(L, nullptr);
    miniapp::register_magie_lua_api(L);

    const char* script = R"(
        local w, h = magie.screen_size()
        assert(w > 0 and h > 0)
        assert(magie.switch_page(1))
        assert(magie.set_brightness(160))
        assert(magie.set_volume(60))
        assert(magie.beep(1000, 10))
        assert(magie.haptic(0))
        local pressed, tx, ty, g = magie.touch()
        assert(pressed == true and tx == 123 and ty == 234 and g == 2)
        local ax, ay, az, gx = magie.imu()
        assert(az == 995 and gx == -12000)
        local pct, mv, vbus = magie.battery()
        assert(pct == 85 and mv == 4120 and vbus == true)
    )";

    // Load minimal base lib so assert() is available
    luaL_requiref(L, "_G", luaopen_base, 1);
    lua_pop(L, 1);

    const int rc = luaL_dostring(L, script);
    if (rc != LUA_OK) {
        ADD_FAILURE() << "Lua error: " << lua_tostring(L, -1);
    }
    EXPECT_EQ(rc, LUA_OK);
    EXPECT_EQ(app.current_page(), ui::MagiePage::kWatchFace);
    EXPECT_EQ(lcd.brightness(), 160u);
    EXPECT_EQ(codec.volume_percent(), 60u);
    EXPECT_GT(bus.pcm_written, 0u);
    EXPECT_TRUE(haptic.is_active());

    lua_close(L);
}

TEST(MagieMediaMiniAppTest, AppHubTapLaunchesStorageLuaAndEnforcesBudget) {
    using namespace auroraos::magie;
    MockAudioBus bus;
    MockAudioGpioHal gpio(bus);
    MockMiniAppSpiHal spi;

    auroraos::display::Co5300Driver lcd;
    lcd.configure(&spi, &gpio, 11u, 15u);
    ASSERT_TRUE(lcd.init(0xC0));

    media::MagieHapticService haptic;
    haptic.init(&gpio, 45u);
    media::MagieAssetManager assets;
    assets.reset();

    auto& app = ui::MagieUiApp::instance();
    ASSERT_TRUE(app.init(&lcd, &gpio, 8u));
    auto& pwr = power::MagiePowerController::instance();
    pwr.init(&lcd, nullptr, 0xC0);

    miniapp::MagieMiniAppHost::instance().bind(&app, &pwr, &assets, nullptr, &haptic, nullptr, nullptr, nullptr);

    // Inject mock /storage/*.lua files
    auto mock_loader = [](const char* path, char* out, size_t max_b, void*) -> size_t {
        if (std::strcmp(path, "/storage/imu_demo.lua") == 0) {
            const char* src = "magie.haptic(1); magie.set_brightness(200)";
            const size_t n = std::strlen(src);
            if (n < max_b) {
                std::memcpy(out, src, n);
                return n;
            }
        }
        return 0u;
    };

    miniapp::MagieMiniAppLauncher launcher;
    launcher.reset();
    launcher.set_script_loader(mock_loader, nullptr);

    auto& router = input::MagieInputRouter::instance();
    router.reset();
    router.bind_launcher(&launcher);

    // Switch to AppHub and tap tile 2 (bottom-left: /storage/imu_demo.lua)
    app.switch_page(ui::MagiePage::kAppHub);
    using L = ui::MagieLayout;
    const uint16_t tx = static_cast<uint16_t>(L::kSafeLeft + 10);
    const uint16_t ty = static_cast<uint16_t>(L::kSafeBottom - 10);

    auroraos::input::Cst820Point pt{};
    pt.pressed = true;
    pt.finger_count = 1;
    pt.x = tx;
    pt.y = ty;
    router.feed_touch(pt, 100, app, pwr);
    pt.pressed = false;
    pt.finger_count = 0;
    router.feed_touch(pt, 140, app, pwr);

    EXPECT_EQ(launcher.last_result(), miniapp::LaunchResult::kOk);
    EXPECT_EQ(launcher.launch_count(), 1u);
    EXPECT_TRUE(haptic.is_active());
    EXPECT_EQ(lcd.brightness(), 200u);

    // Infinite loop script must be stopped cleanly by instruction-budget hook
    launcher.set_instruction_budget(4096u);
    const char* inf_loop = "while true do end";
    EXPECT_EQ(launcher.run_script_buffer("inf.lua", inf_loop, std::strlen(inf_loop)),
              miniapp::LaunchResult::kBudgetExceeded);

    router.bind_launcher(nullptr);
}

} // namespace
