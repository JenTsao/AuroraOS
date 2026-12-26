#ifndef AURORA_APPS_DYNAMIC_WATCH_FACE_SCREEN_HPP
#define AURORA_APPS_DYNAMIC_WATCH_FACE_SCREEN_HPP

#include "../../../ui/screen.hpp"
#include "../../../apps/mini_program_engine.hpp"
#include "../../../apps/lua_ui_binding.hpp" // ViewUserData (所有权契约)
#include "heart_rate_screen.hpp"
#include "../../../ui/screen_navigator.hpp"
#include "../../../runtime/static_slot_pool.hpp"

namespace aurora {
namespace watch {

class DynamicWatchFaceScreen : public UI::Screen {
private:
    MiniProgramEngine engine_;
    char filepath_[128];

    using SlotPool = StaticSlotPool<DynamicWatchFaceScreen, 1>;

public:
    // 动态创建必须使用 try_create：内嵌 32KB LuaHeap，普通 `new` 会压垮 16KB 内核堆。
    // 返回 nullptr 表示已有实例在役（静态槽位仅 1 个），由调用方安全跳过。
    static DynamicWatchFaceScreen* try_create(const char* filepath) noexcept {
        return SlotPool::try_create(filepath);
    }

    static size_t active_instances() noexcept {
        return SlotPool::active_count();
    }

    // 配合基类 UI::Screen 的虚析构：经 ScreenNavigator `delete (Screen*)ptr` 释放时
    // 走这里归还静态槽位；非池内指针（若有）回退全局 delete，绝不 free 静态内存。
    static void operator delete(void* ptr) noexcept {
        if (!ptr)
            return;
        if (!SlotPool::release_pointer(ptr)) {
            ::operator delete(ptr);
        }
    }

    static void operator delete(void* ptr, size_t /*size*/) noexcept {
        operator delete(ptr);
    }

    DynamicWatchFaceScreen(const char* filepath) {
        int i = 0;
        while (filepath[i] && i < 127) {
            filepath_[i] = filepath[i];
            i++;
        }
        filepath_[i] = '\0';
    }

    void on_create() override {
        engine_.init();
        if (engine_.load_app_from_file(filepath_)) {
            lua_State* L = engine_.get_lua_state();
            lua_getglobal(L, "create_ui");
            if (lua_isfunction(L, -1)) {
                if (lua_pcall(L, 0, 1, 0) == LUA_OK) {
                    if (lua_isuserdata(L, -1)) {
                        ViewUserData* ud = static_cast<ViewUserData*>(lua_touserdata(L, -1));
                        if (ud && ud->view) {
                            // 所有权移交本 Screen 的视图树：析构顺序由 C++ 保证 ——
                            // 成员 engine_ (lua_close) 先于基类 ViewGroup 销毁子视图，
                            // 因此 GC 终结器运行时视图仍存活，attached=true 使其跳过删除。
                            ud->attached = true;
                            this->add_child(ud->view);
                        }
                    }
                    lua_pop(L, 1);
                } else {
                    lua_pop(L, 1); // pop error
                }
            } else {
                lua_pop(L, 1); // pop nil
            }
            engine_.call_hook("on_create");
        }
    }

    void on_show() override {
        engine_.call_hook("on_show");
    }

    void on_hide() override {
        engine_.call_hook("on_hide");
    }

    bool handle_gesture(const GestureEvent& event) override {
        if (event.type == GestureType::SWIPE_LEFT) {
            UI::ScreenNavigator::instance().push(new HeartRateScreen(), UI::ScreenNavigator::TransitionType::NONE);
            return true;
        } else if (event.type == GestureType::SWIPE_DOWN) {
            // Can be used for quick panel
            return true;
        }

        // Pass to Lua if needed
        engine_.call_hook("on_gesture");

        return UI::ViewGroup::handle_gesture(event);
    }

    // Exposed via WatchApp's on_background_tick potentially, or using a local on_tick
    void on_tick(uint32_t delta_ticks) {
        engine_.call_hook("on_tick");
    }
};

} // namespace watch
} // namespace aurora

#endif // AURORA_APPS_DYNAMIC_WATCH_FACE_SCREEN_HPP
