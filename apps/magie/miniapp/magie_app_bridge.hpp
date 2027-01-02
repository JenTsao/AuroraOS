// =============================================================================
// apps/magie/miniapp/magie_app_bridge.hpp
//
// Magie S31 V2 Mini-App Hardware API Host & Lua VM Binding (`magie.*` module)
//
// Exposes round display, asset/GIF playback, touch, QMI8658A IMU, ES8311 audio,
// GPIO45 haptic, and AXP2101 battery telemetry through a single zero-heap C++
// facade (MagieMiniAppHost) that can be bound into Lua VM (and QuickJS).
// =============================================================================

#ifndef AURORA_MAGIE_MINIAPP_MAGIE_APP_BRIDGE_HPP
#define AURORA_MAGIE_MINIAPP_MAGIE_APP_BRIDGE_HPP

#include <stdint.h>

#include "../../../drivers/audio/es8311_driver.hpp"
#include "../../../drivers/input/cst820_driver.hpp"
#include "../../../drivers/sensor/qmi8658_driver.hpp"
#include "../media/magie_asset_player.hpp"
#include "../media/magie_haptic.hpp"
#include "../power/magie_power_controller.hpp"
#include "../ui/magie_ui_app.hpp"

#if defined(CONFIG_LUA_VM) || defined(AURORA_HOST_TEST)
extern "C" {
#include "../../../3rdparty/lua/lauxlib.h"
#include "../../../3rdparty/lua/lua.h"
#include "../../../3rdparty/lua/lualib.h"
}
#endif

namespace auroraos {
namespace magie {
namespace miniapp {

class MagieMiniAppHost {
public:
    static MagieMiniAppHost& instance() noexcept {
        static MagieMiniAppHost host;
        return host;
    }

    void bind(ui::MagieUiApp* ui,
              power::MagiePowerController* pwr,
              media::MagieAssetManager* assets,
              auroraos::audio::Es8311Driver* audio,
              media::MagieHapticService* haptic,
              const auroraos::input::Cst820Point* touch_state,
              const auroraos::sensor::Qmi8658Sample* imu_state,
              const uint16_t* vbat_mv) noexcept {
        ui_ = ui;
        pwr_ = pwr;
        assets_ = assets;
        audio_ = audio;
        haptic_ = haptic;
        touch_state_ = touch_state;
        imu_state_ = imu_state;
        vbat_mv_ = vbat_mv;
    }

    uint16_t screen_width() const noexcept {
        return DISPLAY_WIDTH;
    }

    uint16_t screen_height() const noexcept {
        return DISPLAY_HEIGHT;
    }

    bool set_brightness(uint8_t level) noexcept {
        if (pwr_) {
            pwr_->set_user_brightness(level);
        }
        return ui_ ? ui_->set_brightness(level) : false;
    }

    bool switch_page(uint8_t idx) noexcept {
        if (!ui_ || idx >= static_cast<uint8_t>(ui::MagiePage::kCount)) {
            return false;
        }
        ui_->switch_page(static_cast<ui::MagiePage>(idx));
        return true;
    }

    bool next_asset() noexcept {
        const bool ok = assets_ ? assets_->next_asset() : false;
        if (ui_) {
            ui_->ornament_screen().next_preset();
        }
        return ok;
    }

    bool toggle_mode() noexcept {
        const bool ok = assets_ ? assets_->toggle_mode() : false;
        if (ui_) {
            ui_->ornament_screen().toggle_mode();
        }
        return ok;
    }

    auroraos::input::Cst820Point touch_snapshot() const noexcept {
        return touch_state_ ? *touch_state_ : auroraos::input::Cst820Point{};
    }

    auroraos::sensor::Qmi8658Sample imu_snapshot() const noexcept {
        return imu_state_ ? *imu_state_ : auroraos::sensor::Qmi8658Sample{};
    }

    uint8_t battery_percent() const noexcept {
        return pwr_ ? pwr_->battery_percent() : 0u;
    }

    uint16_t vbat_mv() const noexcept {
        return vbat_mv_ ? *vbat_mv_ : 0u;
    }

    bool vbus_connected() const noexcept {
        return pwr_ ? pwr_->vbus_connected() : false;
    }

    bool beep(uint16_t freq_hz, uint16_t duration_ms) noexcept {
        return audio_ ? audio_->play_beep(freq_hz, duration_ms) : false;
    }

    bool set_volume(uint8_t pct) noexcept {
        return audio_ ? audio_->set_volume(pct) : false;
    }

    bool trigger_haptic(uint8_t pattern_id) noexcept {
        if (!haptic_ || pattern_id > static_cast<uint8_t>(media::HapticPattern::kAlert)) {
            return false;
        }
        return haptic_->trigger(static_cast<media::HapticPattern>(pattern_id));
    }

private:
    ui::MagieUiApp* ui_ = nullptr;
    power::MagiePowerController* pwr_ = nullptr;
    media::MagieAssetManager* assets_ = nullptr;
    auroraos::audio::Es8311Driver* audio_ = nullptr;
    media::MagieHapticService* haptic_ = nullptr;
    const auroraos::input::Cst820Point* touch_state_ = nullptr;
    const auroraos::sensor::Qmi8658Sample* imu_state_ = nullptr;
    const uint16_t* vbat_mv_ = nullptr;
};

#if defined(CONFIG_LUA_VM) || defined(AURORA_HOST_TEST)

namespace lua_detail {

inline int l_screen_size(lua_State* L) {
    auto& h = MagieMiniAppHost::instance();
    lua_pushinteger(L, h.screen_width());
    lua_pushinteger(L, h.screen_height());
    return 2;
}

inline int l_set_brightness(lua_State* L) {
    const int v = static_cast<int>(luaL_checkinteger(L, 1));
    const uint8_t clamped = (v < 0) ? 0u : (v > 255 ? 255u : static_cast<uint8_t>(v));
    lua_pushboolean(L, MagieMiniAppHost::instance().set_brightness(clamped) ? 1 : 0);
    return 1;
}

inline int l_switch_page(lua_State* L) {
    const int idx = static_cast<int>(luaL_checkinteger(L, 1));
    const bool ok = (idx >= 0 && idx < 255) ? MagieMiniAppHost::instance().switch_page(static_cast<uint8_t>(idx)) : false;
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

inline int l_next_asset(lua_State* L) {
    lua_pushboolean(L, MagieMiniAppHost::instance().next_asset() ? 1 : 0);
    return 1;
}

inline int l_toggle_mode(lua_State* L) {
    lua_pushboolean(L, MagieMiniAppHost::instance().toggle_mode() ? 1 : 0);
    return 1;
}

inline int l_touch(lua_State* L) {
    const auto t = MagieMiniAppHost::instance().touch_snapshot();
    lua_pushboolean(L, t.pressed ? 1 : 0);
    lua_pushinteger(L, t.x);
    lua_pushinteger(L, t.y);
    lua_pushinteger(L, t.gesture);
    return 4;
}

inline int l_imu(lua_State* L) {
    const auto s = MagieMiniAppHost::instance().imu_snapshot();
    lua_pushinteger(L, s.accel_mg_x);
    lua_pushinteger(L, s.accel_mg_y);
    lua_pushinteger(L, s.accel_mg_z);
    lua_pushinteger(L, s.gyro_mdps_x);
    lua_pushinteger(L, s.gyro_mdps_y);
    lua_pushinteger(L, s.gyro_mdps_z);
    return 6;
}

inline int l_battery(lua_State* L) {
    auto& h = MagieMiniAppHost::instance();
    lua_pushinteger(L, h.battery_percent());
    lua_pushinteger(L, h.vbat_mv());
    lua_pushboolean(L, h.vbus_connected() ? 1 : 0);
    return 3;
}

inline int l_beep(lua_State* L) {
    const int freq = static_cast<int>(luaL_checkinteger(L, 1));
    const int ms = static_cast<int>(luaL_checkinteger(L, 2));
    const bool ok = (freq > 0 && freq <= 20000 && ms > 0 && ms <= 5000)
                        ? MagieMiniAppHost::instance().beep(static_cast<uint16_t>(freq), static_cast<uint16_t>(ms))
                        : false;
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

inline int l_set_volume(lua_State* L) {
    const int pct = static_cast<int>(luaL_checkinteger(L, 1));
    const uint8_t clamped = (pct < 0) ? 0u : (pct > 100 ? 100u : static_cast<uint8_t>(pct));
    lua_pushboolean(L, MagieMiniAppHost::instance().set_volume(clamped) ? 1 : 0);
    return 1;
}

inline int l_haptic(lua_State* L) {
    const int pat = static_cast<int>(luaL_checkinteger(L, 1));
    const bool ok = (pat >= 0 && pat <= 255) ? MagieMiniAppHost::instance().trigger_haptic(static_cast<uint8_t>(pat))
                                             : false;
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

} // namespace lua_detail

inline void register_magie_lua_api(lua_State* L) noexcept {
    if (!L) {
        return;
    }
    static constexpr luaL_Reg kMagieFuncs[] = {
        {"screen_size", lua_detail::l_screen_size},
        {"set_brightness", lua_detail::l_set_brightness},
        {"switch_page", lua_detail::l_switch_page},
        {"next_asset", lua_detail::l_next_asset},
        {"toggle_mode", lua_detail::l_toggle_mode},
        {"touch", lua_detail::l_touch},
        {"imu", lua_detail::l_imu},
        {"battery", lua_detail::l_battery},
        {"beep", lua_detail::l_beep},
        {"set_volume", lua_detail::l_set_volume},
        {"haptic", lua_detail::l_haptic},
        {nullptr, nullptr},
    };
    lua_newtable(L);
    luaL_setfuncs(L, kMagieFuncs, 0);
    lua_setglobal(L, "magie");
}

#endif // defined(CONFIG_LUA_VM) || defined(AURORA_HOST_TEST)

} // namespace miniapp
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_MINIAPP_MAGIE_APP_BRIDGE_HPP
