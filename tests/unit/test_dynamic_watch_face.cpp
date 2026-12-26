#include <gtest/gtest.h>
#include "../../apps/watch/screens/dynamic_watch_face_screen.hpp"
#include "../../kernel/mm/memory.hpp"
#include "../../vfs/vfs.hpp"
#include "../../vfs/ramfs.hpp"
#include <cstdio>
#include <cstring>

using namespace aurora;
using namespace aurora::watch;

// aurora_get_time is provided by test_lua_vm.cpp

// Test fixture for Lua dynamic watch faces
class DynamicWatchFaceTest : public ::testing::Test {
protected:
    void SetUp() override {
        // Init memory
        KernelHeap::instance().init(&mock_heap_[0], &mock_heap_[sizeof(mock_heap_)]);
        VfsManager::instance().init();

        // Mount a RAMFS to simulate LittleFS
        ramfs_ = new RamFile(4096);
        VfsManager::instance().mount("/lfs", ramfs_);

        // Write a valid Lua watch face script to VFS
        const char* lua_script = "function create_ui()\n"
                                 "    local vg = aurora.ui.ViewGroup(0, 0, 192, 490)\n"
                                 "    local tv = aurora.ui.TextView(20, 100, \"Lua Time\", 65535, 0, 4)\n"
                                 "    vg:add_child(tv)\n"
                                 "    return vg\n"
                                 "end\n"
                                 "function on_create()\n"
                                 "    aurora.print(\"WF created\")\n"
                                 "end\n";

        int fd = VfsManager::instance().open("/lfs/test_wf.lua", O_CREAT | O_WRONLY);
        if (fd >= 0) {
            VfsManager::instance().write(fd, lua_script, strlen(lua_script));
            VfsManager::instance().close(fd);
        }
    }

    void TearDown() override {
        delete ramfs_;
    }

    RamFile* ramfs_;
    alignas(8) uint8_t mock_heap_[256 * 1024];
};

TEST_F(DynamicWatchFaceTest, LoadsAndCreatesLuaUI) {
    // Host 构建下 MiniProgramEngine::load_app_from_file 走 CRT open（kernel/core/posix.cpp 的
    // VFS open 被 #ifndef AURORA_HOST_TEST 排除），不读 VFS RAMFS，因此写入真实临时宿主文件以触达成功路径。
    const char* const host_script_path = "./dynamic_wf_loads_test.lua";
    struct TempFileGuard {
        const char* path;
        ~TempFileGuard() { std::remove(path); }
    } cleanup{host_script_path};

    const char* const script =
        "function create_ui()\n"
        "    local vg = aurora.ui.ViewGroup(0, 0, 192, 490)\n"
        "    local tv = aurora.ui.TextView(20, 100, \"Lua Time\", 65535, 0, 4)\n"
        "    vg:add_child(tv)\n"
        "    return vg\n"
        "end\n";
    FILE* f = std::fopen(host_script_path, "wb");
    ASSERT_NE(f, nullptr);
    const size_t script_len = std::strlen(script);
    ASSERT_EQ(std::fwrite(script, 1, script_len, f), script_len);
    ASSERT_EQ(std::fclose(f), 0);

    {
        DynamicWatchFaceScreen screen(host_script_path);
        ASSERT_EQ(screen.get_child_count(), 0);
        screen.on_create();

        // create_ui() 返回的 ViewGroup(0, 0, 192, 490) 被挂载为 Screen 的唯一子视图。
        ASSERT_EQ(screen.get_child_count(), 1);
        UI::View* const root = screen.get_child(0);
        ASSERT_NE(root, nullptr);
        EXPECT_EQ(root->get_x(), 0);
        EXPECT_EQ(root->get_y(), 0);
        EXPECT_EQ(root->get_width(), 192u);
        EXPECT_EQ(root->get_height(), 490u);

        // Lua 脚本内部 vg:add_child(tv) 的子视图也必须真实存在于挂载的 ViewGroup 中。
        auto* const root_vg = static_cast<UI::ViewGroup*>(root);
        ASSERT_EQ(root_vg->get_child_count(), 1);
        EXPECT_NE(root_vg->get_child(0), nullptr);

        // on_show() 安全执行，不重复挂载或丢失子视图。
        screen.on_show();
        EXPECT_EQ(screen.get_child_count(), 1);
        EXPECT_EQ(screen.get_child(0), root);
    }
}

TEST_F(DynamicWatchFaceTest, FailsGracefullyOnInvalidFile) {
    const size_t free_before = KernelHeap::instance().get_free_memory();
    {
        DynamicWatchFaceScreen screen("/lfs/non_existent.lua");

        screen.on_create();
        // 文件不存在时 load_app_from_file 返回 false：不得挂载任何子视图或伪造成功状态。
        EXPECT_EQ(screen.get_child_count(), 0);
        EXPECT_EQ(screen.get_child(0), nullptr);

        screen.on_show();
        EXPECT_EQ(screen.get_child_count(), 0);
    }
    // 失败路径的 Lua VM 资源随 Screen 析构释放，不得泄漏内核堆。
    EXPECT_EQ(KernelHeap::instance().get_free_memory(), free_before);

    // 文件存在但 Lua 语法损坏：load_app_from_file 的 luaL_loadbuffer 失败同样不得挂载视图。
    const char* const bad_syntax_path = "./dynamic_wf_bad_syntax_test.lua";
    struct TempFileGuard {
        const char* path;
        ~TempFileGuard() { std::remove(path); }
    } cleanup{bad_syntax_path};
    const char* const bad_script = "function create_ui( return aurora.ui.ViewGroup(";
    FILE* f = std::fopen(bad_syntax_path, "wb");
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(std::fwrite(bad_script, 1, std::strlen(bad_script), f), std::strlen(bad_script));
    ASSERT_EQ(std::fclose(f), 0);

    {
        DynamicWatchFaceScreen screen(bad_syntax_path);
        screen.on_create();
        EXPECT_EQ(screen.get_child_count(), 0);
        screen.on_show();
        EXPECT_EQ(screen.get_child_count(), 0);
    }
    EXPECT_EQ(KernelHeap::instance().get_free_memory(), free_before);
}

// ========================================================
// 生命周期/泄漏验证：挂载到 Screen 的 Lua 视图树必须随 Screen
// 析构完整归还内核堆。析构顺序由 C++ 保证：成员 engine_ (lua_close，
// __gc 终结器在此运行并跳过 attached 视图) 先于基类 ViewGroup 销毁子视图。
// ========================================================
TEST_F(DynamicWatchFaceTest, ScreenDestructionReclaimsAttachedViews) {
    const size_t free_before = KernelHeap::instance().get_free_memory();
    {
        DynamicWatchFaceScreen screen("/lfs/test_wf.lua");
        screen.on_create();
        screen.on_show();
    }
    // 挂载的 ViewGroup/TextView 全部随 Screen 释放，内核堆归还
    EXPECT_EQ(KernelHeap::instance().get_free_memory(), free_before);
}

// 脚本创建但未挂载（未被 create_ui 返回）的孤儿视图，由 lua_close 时的
// __gc 终结器回收，不得随 Screen 一起泄漏。
TEST_F(DynamicWatchFaceTest, OrphanLuaViewsReclaimedByGC) {
    const char* orphan_script = "function create_ui()\n"
                                "    local vg = aurora.ui.ViewGroup(0, 0, 192, 490)\n"
                                "    local ghost = aurora.ui.TextView(0, 0, \"never attached\", 65535)\n"
                                "    return vg\n"
                                "end\n";

    int fd = VfsManager::instance().open("/lfs/orphan_wf.lua", O_CREAT | O_WRONLY);
    if (fd >= 0) {
        VfsManager::instance().write(fd, orphan_script, strlen(orphan_script));
        VfsManager::instance().close(fd);
    }

    const size_t free_before = KernelHeap::instance().get_free_memory();
    {
        DynamicWatchFaceScreen screen("/lfs/orphan_wf.lua");
        screen.on_create();
    }
    // vg 随 Screen 释放；ghost (孤儿) 由 engine_ 析构时 lua_close 触发的
    // __gc 终结器 delete——若无终结器，此处内核堆将少归还一份 TextView。
    EXPECT_EQ(KernelHeap::instance().get_free_memory(), free_before);
}

TEST_F(DynamicWatchFaceTest, DynamicLuaWatchFaceSlotTryCreateBypassesKernelHeap) {
    // P1-3 (KI-016)：内嵌 32KB LuaHeap 的表盘 Screen 在真机上若用 `new` 分配进
    // 16KB 内核堆必触发 OOM PANIC。静态槽位 try_create 必须 0 内核堆占用，
    // 占用期间拒绝重复创建，经基类虚析构 delete 后完整归还槽位。
    const size_t kernel_free_before = KernelHeap::instance().get_free_memory();

    UI::Screen* base = DynamicWatchFaceScreen::try_create("/lfs/nonexistent.lua");
    ASSERT_NE(base, nullptr);
    EXPECT_EQ(DynamicWatchFaceScreen::active_instances(), 1u);
    EXPECT_EQ(KernelHeap::instance().get_free_memory(), kernel_free_before);

    EXPECT_EQ(DynamicWatchFaceScreen::try_create("/lfs/other.lua"), nullptr);
    EXPECT_EQ(KernelHeap::instance().get_free_memory(), kernel_free_before);

    delete base;
    EXPECT_EQ(DynamicWatchFaceScreen::active_instances(), 0u);
    EXPECT_EQ(KernelHeap::instance().get_free_memory(), kernel_free_before);
}
