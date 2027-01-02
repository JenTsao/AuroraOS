#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <vector>

#include "apps/magie/ui/magie_ui_app.hpp"
#include "apps/magie/ui/round_layout.hpp"

namespace {

class MockUiGpioHal final : public auroraos::hal::IGpioHal {
public:
    std::map<uint32_t, bool> levels;
    uint32_t te_reads = 0;

    void init_pin(uint32_t pin, auroraos::hal::GpioMode, auroraos::hal::GpioPull) override {
        if (levels.find(pin) == levels.end()) {
            levels[pin] = false;
        }
    }

    void set_pin(uint32_t pin, bool high) override {
        levels[pin] = high;
    }

    bool read_pin(uint32_t pin) override {
        ++te_reads;
        auto it = levels.find(pin);
        return it != levels.end() ? it->second : false;
    }

    void toggle_pin(uint32_t pin) override {
        set_pin(pin, !read_pin(pin));
    }
};

class MockUiSpiHal final : public auroraos::hal::ISpiHal {
public:
    std::vector<std::vector<uint8_t>> tx_chunks;
    size_t pixel_bytes = 0;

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
        if (data && len > 0) {
            pixel_bytes += len;
        }
    }

    void wait_transmit_complete() override {}
};

TEST(MagieUiTest, RoundLayout466GeometryAndHitTest) {
    using L = auroraos::magie::ui::RoundLayout<466, 466>;
    EXPECT_EQ(L::kCenterX, 233);
    EXPECT_EQ(L::kCenterY, 233);
    EXPECT_EQ(L::kRadius, 233u);

    // Inscribed square side for D=466: floor(466 / sqrt(2)) rounded down to even = 328
    EXPECT_EQ(L::kSafeSquareSide, 328u);
    EXPECT_EQ(L::kSafeLeft, 69);
    EXPECT_EQ(L::kSafeTop, 69);
    EXPECT_EQ(L::kSafeRight, 396);
    EXPECT_EQ(L::kSafeBottom, 396);

    // Chord half-width at center equals radius, at top/bottom edge is 0
    EXPECT_EQ(L::chord_half_width(233), 233u);
    EXPECT_EQ(L::chord_half_width(0), 0u);
    EXPECT_EQ(L::chord_half_width(466), 0u);
    EXPECT_GT(L::chord_half_width(100), 180u);

    // Corners of the 466x466 bounding box are outside the circle; safe square corners are inside
    EXPECT_FALSE(L::point_in_circle(0, 0));
    EXPECT_FALSE(L::point_in_circle(465, 465));
    EXPECT_TRUE(L::point_in_circle(233, 233));
    EXPECT_TRUE(L::point_in_circle(L::kSafeLeft, L::kSafeTop));
    EXPECT_TRUE(L::point_in_circle(L::kSafeRight, L::kSafeBottom));
}

TEST(MagieUiTest, BandedRenderPushesAlignedWindowsAndCyclesPages) {
    MockUiSpiHal spi;
    MockUiGpioHal gpio;
    gpio.levels[8] = true; // TE signal ready

    auroraos::display::Co5300Driver lcd;
    lcd.configure(&spi, &gpio, 11, 15);
    ASSERT_TRUE(lcd.init(0xC0));
    spi.tx_chunks.clear();
    spi.pixel_bytes = 0;

    auto& app = auroraos::magie::ui::MagieUiApp::instance();
    ASSERT_TRUE(app.init(&lcd, &gpio, 8));
    EXPECT_EQ(app.current_page(), auroraos::magie::ui::MagiePage::kOrnament);

    // First full-screen banded render
    app.on_frame_render();
    EXPECT_GT(app.bands_flushed(), 0u);
    EXPECT_GT(spi.pixel_bytes, 0u);
    EXPECT_GT(gpio.te_reads, 0u);

    // Verify every CASET (0x2A) / RASET (0x2B) command emitted is 2-pixel aligned
    uint32_t raset_count = 0;
    for (size_t i = 0; i + 1 < spi.tx_chunks.size(); ++i) {
        const auto& hdr = spi.tx_chunks[i];
        const auto& params = spi.tx_chunks[i + 1];
        if (hdr.size() == 4 && hdr[0] == 0x02 && hdr[2] == 0x2B && params.size() == 4) {
            const uint16_t y0 = static_cast<uint16_t>((params[0] << 8) | params[1]);
            const uint16_t y1 = static_cast<uint16_t>((params[2] << 8) | params[3]);
            EXPECT_EQ(y0 % 2u, 0u);
            EXPECT_EQ(y1 % 2u, 1u);
            ++raset_count;
        }
    }
    EXPECT_EQ(raset_count, app.bands_flushed());

    // Cycle across all 4 circular screens and verify rendering succeeds for each
    const uint32_t before_cycle = app.bands_flushed();
    app.next_page();
    EXPECT_EQ(app.current_page(), auroraos::magie::ui::MagiePage::kWatchFace);
    auroraos::magie::ui::MagieUiTelemetry t{};
    t.hour = 15;
    t.minute = 42;
    t.second = 10;
    t.battery_pct = 78;
    t.vbat_mv = 4020;
    t.storage_mounted = true;
    app.sync_telemetry(t);
    app.on_frame_render();

    app.next_page();
    EXPECT_EQ(app.current_page(), auroraos::magie::ui::MagiePage::kAppHub);
    app.on_frame_render();

    app.next_page();
    EXPECT_EQ(app.current_page(), auroraos::magie::ui::MagiePage::kPowerSettings);
    app.on_frame_render();

    EXPECT_GT(app.bands_flushed(), before_cycle);

    // Wrap around back to ornament screen
    app.next_page();
    EXPECT_EQ(app.current_page(), auroraos::magie::ui::MagiePage::kOrnament);
    app.prev_page();
    EXPECT_EQ(app.current_page(), auroraos::magie::ui::MagiePage::kPowerSettings);

    // Brightness forwarding to CO5300
    EXPECT_TRUE(app.set_brightness(0x80));
    EXPECT_EQ(lcd.brightness(), 0x80u);
}

TEST(MagieUiTest, AppHubTileHitTestInsideSafeSquare) {
    using Hub = auroraos::magie::ui::MagieAppHubScreen;
    using L = auroraos::magie::ui::MagieLayout;

    // Corner outside circular screen returns -1
    EXPECT_EQ(Hub::hit_test_tile(0, 0), -1);

    // Top-left tile inside safe square returns 0
    EXPECT_EQ(Hub::hit_test_tile(static_cast<int16_t>(L::kSafeLeft + 10), static_cast<int16_t>(L::kSafeTop + 10)), 0);

    // Bottom-right tile inside safe square returns 3
    EXPECT_EQ(Hub::hit_test_tile(static_cast<int16_t>(L::kSafeRight - 10), static_cast<int16_t>(L::kSafeBottom - 10)),
              3);
}

TEST(MagieUiTest, OrnamentScreenStreamRendersRle565Asset) {
    using namespace auroraos::magie::media;
    // 4x4 bright cyan (0x07FF) RLE565 asset
    static constexpr uint8_t kCyanRle[] = {16, 0xFF, 0x07};
    static constexpr MagieFrameDesc kFrames[1] = {{4, 4, 0, true, kCyanRle, sizeof(kCyanRle)}};

    MagieAssetManager mgr;
    mgr.reset();
    ASSERT_TRUE(mgr.register_asset({"cyan_box", MagieAssetKind::kImage, kFrames, 1}));

    MockUiSpiHal spi;
    MockUiGpioHal gpio;
    auroraos::display::Co5300Driver lcd;
    lcd.configure(&spi, &gpio, 11, 15);
    ASSERT_TRUE(lcd.init(0xC0));

    auto& app = auroraos::magie::ui::MagieUiApp::instance();
    ASSERT_TRUE(app.init(&lcd, &gpio, 8));
    app.ornament_screen().set_asset_manager(&mgr);
    spi.pixel_bytes = 0;
    app.on_frame_render();
    EXPECT_GT(spi.pixel_bytes, 0u);
    app.ornament_screen().set_asset_manager(nullptr);
}

} // namespace
