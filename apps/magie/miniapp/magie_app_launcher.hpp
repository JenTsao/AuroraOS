// =============================================================================
// apps/magie/miniapp/magie_app_launcher.hpp
//
// `/storage/*.lua` Mini-App Launcher for Magie S31 V2 AppHub
//
// Loads Lua scripts from VFS (`/storage/<app>.lua`, or an injected script loader
// for host unit tests) into a sandboxed Lua 5.4 VM with:
//   - `magie.*` hardware API bindings (register_magie_lua_api)
//   - LUA_MASKCOUNT instruction-budget hook to terminate runaway/infinite scripts
//   - Zero dynamic allocation for script staging (4 KiB static buffer)
// =============================================================================

#ifndef AURORA_MAGIE_MINIAPP_MAGIE_APP_LAUNCHER_HPP
#define AURORA_MAGIE_MINIAPP_MAGIE_APP_LAUNCHER_HPP

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../../../vfs/vfs.hpp"
#include "magie_app_bridge.hpp"

namespace auroraos {
namespace magie {
namespace miniapp {

enum class LaunchResult : uint8_t {
    kOk = 0,
    kNotFound,
    kTooLarge,
    kLuaDisabled,
    kBudgetExceeded,
    kScriptError,
};

class MagieMiniAppLauncher {
public:
    static constexpr size_t kMaxScriptBytes = 4096u;
    static constexpr uint8_t kTileCount = 4u;
    static constexpr uint32_t kDefaultInstructionBudget = 200000u;
    static constexpr int kBudgetQuantum = 512;

    // Optional custom script loader (for host tests or LittleFS overrides).
    // Must return byte count > 0 on success, or 0 if not found.
    using ScriptLoaderFn = size_t (*)(const char* path, char* out_buf, size_t max_bytes, void* ctx);

    void reset() noexcept {
        tile_scripts_[0] = "/storage/ornament.lua";
        tile_scripts_[1] = "/storage/watch.lua";
        tile_scripts_[2] = "/storage/imu_demo.lua";
        tile_scripts_[3] = "/storage/settings.lua";
        custom_loader_ = nullptr;
        custom_loader_ctx_ = nullptr;
        instruction_budget_ = kDefaultInstructionBudget;
        launch_count_ = 0u;
        last_result_ = LaunchResult::kNotFound;
        last_error_[0] = '\0';
    }

    void set_tile_script(uint8_t tile_idx, const char* path) noexcept {
        if (tile_idx < kTileCount) {
            tile_scripts_[tile_idx] = path;
        }
    }

    const char* tile_script(uint8_t tile_idx) const noexcept {
        return (tile_idx < kTileCount) ? tile_scripts_[tile_idx] : nullptr;
    }

    void set_script_loader(ScriptLoaderFn fn, void* ctx = nullptr) noexcept {
        custom_loader_ = fn;
        custom_loader_ctx_ = ctx;
    }

    void set_instruction_budget(uint32_t instructions) noexcept {
        instruction_budget_ = instructions;
    }

    uint32_t launch_count() const noexcept {
        return launch_count_;
    }

    LaunchResult last_result() const noexcept {
        return last_result_;
    }

    const char* last_error() const noexcept {
        return last_error_;
    }

    LaunchResult launch_tile(uint8_t tile_idx) noexcept {
        if (tile_idx >= kTileCount || !tile_scripts_[tile_idx]) {
            last_result_ = LaunchResult::kNotFound;
            return last_result_;
        }
        return launch_path(tile_scripts_[tile_idx]);
    }

    LaunchResult launch_path(const char* path) noexcept {
        last_error_[0] = '\0';
        if (!path || path[0] == '\0') {
            last_result_ = LaunchResult::kNotFound;
            return last_result_;
        }

        size_t script_len = 0u;
        if (custom_loader_) {
            script_len = custom_loader_(path, script_buf_, kMaxScriptBytes - 1u, custom_loader_ctx_);
        } else {
            script_len = load_from_vfs(path, script_buf_, kMaxScriptBytes - 1u);
        }

        if (script_len == 0u) {
            last_result_ = LaunchResult::kNotFound;
            return last_result_;
        }
        if (script_len >= kMaxScriptBytes) {
            last_result_ = LaunchResult::kTooLarge;
            return last_result_;
        }
        script_buf_[script_len] = '\0';

        return run_script_buffer(path, script_buf_, script_len);
    }

    LaunchResult run_script_buffer(const char* chunk_name, const char* source, size_t len) noexcept {
        last_error_[0] = '\0';
        if (!source || len == 0u) {
            last_result_ = LaunchResult::kNotFound;
            return last_result_;
        }

#if defined(CONFIG_LUA_VM) || defined(AURORA_HOST_TEST)
        lua_State* L = luaL_newstate();
        if (!L) {
            set_error("luaL_newstate failed");
            last_result_ = LaunchResult::kScriptError;
            return last_result_;
        }

        // Minimal safe base library + Magie hardware bindings
        luaL_requiref(L, "_G", luaopen_base, 1);
        lua_pop(L, 1);
        register_magie_lua_api(L);

        // Install instruction-budget hook to stop infinite loops
        budget_remaining_() = instruction_budget_;
        budget_hit_() = false;
        if (instruction_budget_ > 0u) {
            lua_sethook(L, &budget_hook, LUA_MASKCOUNT, kBudgetQuantum);
        }

        int rc = luaL_loadbuffer(L, source, len, chunk_name ? chunk_name : "magie_app");
        if (rc == LUA_OK) {
            rc = lua_pcall(L, 0, 0, 0);
        }

        if (rc == LUA_OK) {
            ++launch_count_;
            last_result_ = LaunchResult::kOk;
        } else {
            const char* err = lua_tostring(L, -1);
            set_error(err ? err : "lua runtime error");
            last_result_ = budget_hit_() ? LaunchResult::kBudgetExceeded : LaunchResult::kScriptError;
        }

        lua_close(L);
        return last_result_;
#else
        (void)chunk_name;
        set_error("CONFIG_LUA_VM disabled");
        last_result_ = LaunchResult::kLuaDisabled;
        return last_result_;
#endif
    }

private:
#if defined(CONFIG_LUA_VM) || defined(AURORA_HOST_TEST)
    static uint32_t& budget_remaining_() noexcept {
        static uint32_t rem = kDefaultInstructionBudget;
        return rem;
    }

    static bool& budget_hit_() noexcept {
        static bool hit = false;
        return hit;
    }

    static void budget_hook(lua_State* L, lua_Debug* /*ar*/) {
        uint32_t& rem = budget_remaining_();
        if (rem <= static_cast<uint32_t>(kBudgetQuantum)) {
            rem = 0u;
            budget_hit_() = true;
            luaL_error(L, "instruction budget exceeded");
            return;
        }
        rem -= static_cast<uint32_t>(kBudgetQuantum);
    }
#endif

    static size_t load_from_vfs(const char* path, char* out_buf, size_t max_bytes) noexcept {
        const int fd = VfsManager::instance().open(path, 0);
        if (fd < 0) {
            return 0u;
        }
        const int n = VfsManager::instance().read(fd, out_buf, static_cast<int>(max_bytes));
        VfsManager::instance().close(fd);
        return (n > 0) ? static_cast<size_t>(n) : 0u;
    }

    void set_error(const char* msg) noexcept {
        size_t i = 0u;
        while (msg && msg[i] != '\0' && i + 1u < sizeof(last_error_)) {
            last_error_[i] = msg[i];
            ++i;
        }
        last_error_[i] = '\0';
    }

    const char* tile_scripts_[kTileCount] = {
        "/storage/ornament.lua",
        "/storage/watch.lua",
        "/storage/imu_demo.lua",
        "/storage/settings.lua",
    };
    char script_buf_[kMaxScriptBytes]{};
    char last_error_[96]{};
    ScriptLoaderFn custom_loader_ = nullptr;
    void* custom_loader_ctx_ = nullptr;
    uint32_t instruction_budget_ = kDefaultInstructionBudget;
    uint32_t launch_count_ = 0u;
    LaunchResult last_result_ = LaunchResult::kNotFound;
};

} // namespace miniapp
} // namespace magie
} // namespace auroraos

#endif // AURORA_MAGIE_MINIAPP_MAGIE_APP_LAUNCHER_HPP
