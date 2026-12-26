#ifndef AURORA_JS_MINI_PROGRAM_ENGINE_HPP
#define AURORA_JS_MINI_PROGRAM_ENGINE_HPP

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#include "posix.hpp"
#if defined(AURORA_HOST_TEST)
#include "../vfs/vfs.hpp"
#endif
#include "../drivers/sensor/sensor_framework.hpp"
#include "../drivers/display/framebuffer.hpp"
#include "../kernel/mm/memory.hpp"
#include "board.h"
#include "../ui/ui_config.hpp"
#include "../runtime/js_heap.hpp"
#include "js_ui_binding.hpp"

extern "C" {
#include "../3rdparty/quickjs/quickjs.h"
}

// 声明外部全局图形缓冲引擎（用于供 JS 脚本画图）。
// 类型与定义方统一走 AuroraFrameBuffer，避免链接期无法发现的模板实参漂移。
extern AuroraFrameBuffer g_fb;
extern void aurora_get_time(uint32_t& h, uint32_t& m);

// VM 内建 intrinsic 档位（KI-016 / P1-1）：
//   - FULL：完整 ES 内建（含 BigInt/Proxy/TypedArray/Promise/String.normalize 等）。
//   - WEARABLE_LEAN：Base + Eval + JSON + RegExp + Date + MapSet，省略上述重型内建。
// 实测裸 VM 初始化内存：FULL 67.5KB → LEAN 50.5KB（每实例省约 17KB RAM）。
enum class JsIntrinsicProfile : uint8_t {
    FULL = 0,
    WEARABLE_LEAN = 1
};

template <size_t HeapSize = 131072> class JsMiniProgramEngine : public IJsExecutionHost {
private:
    JSRuntime* rt_{nullptr};
    JSContext* ctx_{nullptr};
    bool is_loaded_{false};
    JsHeap<HeapSize> js_heap_; // 专属隔离堆：彻底消除 QuickJS GC 与对象分配对内核堆的碎片化污染

    // ========================================================
    // 指令预算（Execution Budget）
    //
    // RTOS 宿主任务不可被死循环不可信脚本饿死。通过 QuickJS
    // JS_SetInterruptHandler 回调，以 kInstructionQuantum 为粒度
    // 扣减预算；预算耗尽时触发中断并中止脚本执行。
    // ========================================================
    static constexpr uint32_t kDefaultInstructionBudget = 500000u;
    static constexpr uint32_t kInstructionQuantum = 1024u;

    uint32_t instruction_budget_{kDefaultInstructionBudget};
    uint32_t budget_remaining_{0};

    // C 栈预算（P1-2）：RTOS 任务栈有限，硬编码 32KB 上限在穿戴任务上形同虚设。
    // Host 保持 32KB 兼容既有测试；固件取 Kconfig 配置，未配置时默认 4096B
    // （需宿主任务栈 >= 8KB，例如已扩至 8KB 的 miband8 ui_stack；JS 解析阶段
    // 的递归下降调用链本身就需要约 2~3KB，过小的预算会误杀普通脚本）。
#if defined(AURORA_HOST_TEST)
    uint32_t max_stack_size_{32768u};
#elif defined(CONFIG_QUICKJS_MAX_STACK_SIZE)
    uint32_t max_stack_size_{static_cast<uint32_t>(CONFIG_QUICKJS_MAX_STACK_SIZE)};
#else
    uint32_t max_stack_size_{4096u};
#endif

#if !defined(AURORA_HOST_TEST) && defined(CONFIG_QUICKJS_LEAN_INTRINSICS) && CONFIG_QUICKJS_LEAN_INTRINSICS
    JsIntrinsicProfile intrinsic_profile_{JsIntrinsicProfile::WEARABLE_LEAN};
#else
    JsIntrinsicProfile intrinsic_profile_{JsIntrinsicProfile::FULL};
#endif

    // ========================================================
    // 钩子错误熔断器（Circuit Breaker）
    //
    // 防御劣质/恶意脚本以每帧抛错的方式刷爆 UART 或拖垮调度：
    // 连续 kMaxConsecutiveHookFailures 次执行失败后，
    // 脚本被标记为 faulted，后续所有钩子调用快速失败。
    // ========================================================
    static constexpr uint32_t kMaxConsecutiveHookFailures = 3u;

    uint32_t consecutive_hook_failures_{0};
    bool script_faulted_{false};

    static void uart_log(const char* msg) {
        if (!msg)
            return;
        const int fd = open("/dev/uart0", 0);
        if (fd >= 0) {
            int len = 0;
            while (msg[len])
                len++;
            write(fd, msg, len);
            write(fd, "\r\n", 2);
            close(fd);
        }
    }

    static int js_interrupt_handler(JSRuntime* /*rt*/, void* opaque) {
        auto* self = static_cast<JsMiniProgramEngine*>(opaque);
        if (!self)
            return 1;
        if (self->instruction_budget_ == 0)
            return 0; // 不限制

        if (self->budget_remaining_ <= kInstructionQuantum) {
            return 1; // 预算耗尽，触发 QuickJS 内部中断
        }
        self->budget_remaining_ -= kInstructionQuantum;
        return 0;
    }

    void begin_execution_budget() noexcept {
        budget_remaining_ = instruction_budget_;
        // 每次执行入口重新锚定 C 栈顶：避免 init() 与 load_app/回调不在同一调用
        // 栈深度（或切换了任务上下文）时 JS_SetMaxStackSize 的栈检查基准漂移。
        if (rt_) {
            JS_UpdateStackTop(rt_);
        }
    }

    void handle_execution_failure() noexcept {
        consecutive_hook_failures_++;
        if (consecutive_hook_failures_ >= kMaxConsecutiveHookFailures) {
            script_faulted_ = true;
            uart_log("[JS Engine] Circuit breaker tripped: script faulted due to consecutive failures");
        }
    }

    // ========================================================
    // Native API 绑定 1：UART 打印 (aurora.print & console.log)
    // ========================================================
    static JSValue api_print(JSContext* ctx, JSValueConst /*this_val*/, int argc, JSValueConst* argv) {
        if (argc < 1)
            return JS_UNDEFINED;

        const char* str = JS_ToCString(ctx, argv[0]);
        if (!str)
            return JS_UNDEFINED;

        int len = 0;
        while (str[len])
            len++;

        const int fd = open("/dev/uart0", 0);
        if (fd >= 0) {
            write(fd, "[JS App] ", 9);
            write(fd, str, len);
            write(fd, "\r\n", 2);
            close(fd);
        }
        JS_FreeCString(ctx, str);
        return JS_UNDEFINED;
    }

    // ========================================================
    // Native API 绑定 2：读取心率 (aurora.getHeartRate / get_heart_rate)
    // ========================================================
    static JSValue api_get_heart_rate(JSContext* ctx, JSValueConst /*this_val*/, int /*argc*/, JSValueConst* /*argv*/) {
        extern HeartRateSensor g_health_sensor;
        SensorDriver* hr_sensor = &g_health_sensor;
        if (hr_sensor) {
            SensorData val = {};
            if (hr_sensor->read(&val)) {
                return JS_NewInt32(ctx, val.payload.bpm);
            }
        }
        return JS_NewInt32(ctx, 0);
    }

    // ========================================================
    // Native API 绑定 3：绘制矩形 (aurora.fillRect / fill_rect)
    // ========================================================
    static JSValue api_fill_rect(JSContext* ctx, JSValueConst /*this_val*/, int argc, JSValueConst* argv) {
        if (argc < 5)
            return JS_UNDEFINED;

        int32_t x = 0, y = 0, w = 0, h = 0, color = 0;
        JS_ToInt32(ctx, &x, argv[0]);
        JS_ToInt32(ctx, &y, argv[1]);
        JS_ToInt32(ctx, &w, argv[2]);
        JS_ToInt32(ctx, &h, argv[3]);
        JS_ToInt32(ctx, &color, argv[4]);

        g_fb.fill_rect(x, y, w, h, static_cast<ColorRGB565>(color));
        return JS_UNDEFINED;
    }

    // ========================================================
    // Native API 绑定 4：获取系统时间 (aurora.getTime / get_time)
    // ========================================================
    static JSValue api_get_time(JSContext* ctx, JSValueConst /*this_val*/, int /*argc*/, JSValueConst* /*argv*/) {
        uint32_t h = 0, m = 0;
        aurora_get_time(h, m);

        JSValue obj = JS_NewObject(ctx);
        JS_SetPropertyStr(ctx, obj, "hour", JS_NewInt32(ctx, static_cast<int32_t>(h)));
        JS_SetPropertyStr(ctx, obj, "minute", JS_NewInt32(ctx, static_cast<int32_t>(m)));
        return obj;
    }

    void register_aurora_api() {
        if (!ctx_)
            return;

        JSValue global_obj = JS_GetGlobalObject(ctx_);

        // 1. aurora 命名空间（同时暴露 camelCase 与 snake_case 保持与 Lua 一致）
        JSValue aurora_obj = JS_NewObject(ctx_);
        JS_SetPropertyStr(ctx_, aurora_obj, "print", JS_NewCFunction(ctx_, api_print, "print", 1));
        JS_SetPropertyStr(ctx_, aurora_obj, "getHeartRate",
                          JS_NewCFunction(ctx_, api_get_heart_rate, "getHeartRate", 0));
        JS_SetPropertyStr(ctx_, aurora_obj, "get_heart_rate",
                          JS_NewCFunction(ctx_, api_get_heart_rate, "get_heart_rate", 0));
        JS_SetPropertyStr(ctx_, aurora_obj, "fillRect", JS_NewCFunction(ctx_, api_fill_rect, "fillRect", 5));
        JS_SetPropertyStr(ctx_, aurora_obj, "fill_rect", JS_NewCFunction(ctx_, api_fill_rect, "fill_rect", 5));
        JS_SetPropertyStr(ctx_, aurora_obj, "getTime", JS_NewCFunction(ctx_, api_get_time, "getTime", 0));
        JS_SetPropertyStr(ctx_, aurora_obj, "get_time", JS_NewCFunction(ctx_, api_get_time, "get_time", 0));

        JS_SetPropertyStr(ctx_, global_obj, "aurora", aurora_obj);

        // 2. 惯用 console 命名空间
        JSValue console_obj = JS_NewObject(ctx_);
        JS_SetPropertyStr(ctx_, console_obj, "log", JS_NewCFunction(ctx_, api_print, "log", 1));
        JS_SetPropertyStr(ctx_, console_obj, "warn", JS_NewCFunction(ctx_, api_print, "warn", 1));
        JS_SetPropertyStr(ctx_, console_obj, "error", JS_NewCFunction(ctx_, api_print, "error", 1));

        JS_SetPropertyStr(ctx_, global_obj, "console", console_obj);

        JS_FreeValue(ctx_, global_obj);

        // 3. 注册 aurora.ui 组件化控件树与导航栈绑定
        js_open_aurora_ui(ctx_);
    }

public:
    JsMiniProgramEngine() = default;

    // JSRuntime 同时持有 &js_heap_（分配器 opaque）与 this（中断回调 opaque），
    // 拷贝/移动会让这两个裸指针指向已失效的对象，析构时还会二次 JS_FreeRuntime。
    JsMiniProgramEngine(const JsMiniProgramEngine&) = delete;
    JsMiniProgramEngine& operator=(const JsMiniProgramEngine&) = delete;
    JsMiniProgramEngine(JsMiniProgramEngine&&) = delete;
    JsMiniProgramEngine& operator=(JsMiniProgramEngine&&) = delete;

    ~JsMiniProgramEngine() override {
        teardown();
    }

    // IJsExecutionHost 接口实现：使 UI 点击/滑动等回调同样受指令预算与熔断器保护
    bool can_execute_callback() const noexcept override {
        return !script_faulted_ && ctx_ != nullptr;
    }

    void on_before_callback() noexcept override {
        begin_execution_budget();
    }

    void on_callback_result(bool success) noexcept override {
        if (success) {
            consecutive_hook_failures_ = 0;
        } else {
            handle_execution_failure();
        }
    }

    void teardown() {
        if (ctx_) {
            js_cleanup_aurora_ui_callbacks(ctx_);
            JS_SetContextOpaque(ctx_, nullptr);
            JS_FreeContext(ctx_);
            ctx_ = nullptr;
        }
        if (rt_) {
            JS_FreeRuntime(rt_);
            rt_ = nullptr;
        }
        js_heap_.reset();
        is_loaded_ = false;
        script_faulted_ = false;
        consecutive_hook_failures_ = 0;
    }

    JSContext* get_context() const noexcept {
        return ctx_;
    }

    JSRuntime* get_runtime() const noexcept {
        return rt_;
    }

    [[nodiscard]] size_t get_used_memory() const noexcept {
        return js_heap_.get_used_memory();
    }

    [[nodiscard]] size_t get_free_memory() const noexcept {
        return js_heap_.get_free_memory();
    }

    [[nodiscard]] size_t get_total_memory() const noexcept {
        return js_heap_.get_total_memory();
    }

    [[nodiscard]] size_t get_peak_memory() const noexcept {
        return js_heap_.get_peak_memory();
    }

    void set_instruction_budget(uint32_t budget) noexcept {
        instruction_budget_ = budget;
    }

    [[nodiscard]] uint32_t get_instruction_budget() const noexcept {
        return instruction_budget_;
    }

    // 设置 C 栈预算（字节数），必须小于宿主调用任务的实际可用栈减去原生开销。
    // init() 前设置作为初始值；运行中调用若 Runtime 已存在则立即生效。
    void set_max_stack_size(uint32_t bytes) noexcept {
        max_stack_size_ = bytes;
        if (rt_) {
            JS_SetMaxStackSize(rt_, bytes);
        }
    }

    [[nodiscard]] uint32_t get_max_stack_size() const noexcept {
        return max_stack_size_;
    }

    // 在 init() 前选择 intrinsic 档位（重配 VM 需重新 init() 生效）。
    void set_intrinsic_profile(JsIntrinsicProfile profile) noexcept {
        intrinsic_profile_ = profile;
    }

    [[nodiscard]] JsIntrinsicProfile get_intrinsic_profile() const noexcept {
        return intrinsic_profile_;
    }

    [[nodiscard]] bool is_script_faulted() const noexcept {
        return script_faulted_;
    }

    void reset_script_fault() noexcept {
        script_faulted_ = false;
        consecutive_hook_failures_ = 0;
    }

    bool init() {
        teardown();
        js_heap_.reset();

        // KI-015：小池（如 64KB）会在 JS_NewContext 阶段耗尽内存并 OOM。
        // 在触碰 QuickJS 之前安全拒绝，init() 返回 false 且不留下半初始化状态。
        if constexpr (HeapSize < JsHeap<HeapSize>::kMinPoolSize) {
            uart_log("[JS Engine] JsHeap pool below 96KB minimum, refusing unsafe init");
            return false;
        }

        JSMallocFunctions mf = JsHeap<HeapSize>::get_malloc_functions();
        rt_ = JS_NewRuntime2(&mf, &js_heap_);
        if (!rt_) {
            return false;
        }

        // JS_SetMemoryLimit 只是「软上限」，实际拦截由 JsHeap 的
        // JSMallocFunctions 回调完成（QuickJS 不替宿主记账）。
        JS_SetMemoryLimit(rt_, HeapSize);

        // QuickJS 只在 JS_NewObjectFromShape() 里用
        // (malloc_state.malloc_size + size) > malloc_gc_threshold 决定是否
        // JS_RunGC，而 JS_NewRuntime2 把阈值硬编码为 256KB。对于 64~128KB 的
        // 私有池这个阈值永远达不到 —— 引用计数回收不了的循环引用垃圾会一直
        // 堆积到 OOM。必须把阈值压到池容量量级，GC 才有机会先于耗尽发生。
        JS_SetGCThreshold(rt_, HeapSize / 2);

        JS_SetMaxStackSize(rt_, max_stack_size_);
        JS_SetInterruptHandler(rt_, js_interrupt_handler, this);

        if (intrinsic_profile_ == JsIntrinsicProfile::WEARABLE_LEAN) {
            ctx_ = JS_NewContextRaw(rt_);
            if (ctx_) {
                JS_AddIntrinsicBaseObjects(ctx_);
                JS_AddIntrinsicEval(ctx_);
                JS_AddIntrinsicJSON(ctx_);
                JS_AddIntrinsicRegExp(ctx_);
                JS_AddIntrinsicDate(ctx_);
                JS_AddIntrinsicMapSet(ctx_);
            }
        } else {
            ctx_ = JS_NewContext(rt_);
        }
        if (!ctx_) {
            JS_FreeRuntime(rt_);
            rt_ = nullptr;
            return false;
        }

        JS_SetContextOpaque(ctx_, static_cast<IJsExecutionHost*>(this));
        register_aurora_api();
        // JS_NewContext 过程中若触发过 GC，QuickJS 会将 malloc_gc_threshold 重写为
        // malloc_size * 1.5；在原生 API 注册完毕后再次锚定阈值，确保 64~128KB 池内
        // 循环引用垃圾能在触及硬上限前触发标记清除。
        JS_SetGCThreshold(rt_, HeapSize / 2);
        return true;
    }

    bool load_app(const char* code, size_t len = 0) {
        if (script_faulted_ || !ctx_) {
            return false;
        }
        if (len == 0 && code) {
            len = strlen(code);
        }

        begin_execution_budget();
        JSValue ret = JS_Eval(ctx_, code, len, "<app>", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(ret)) {
            JSValue ex = JS_GetException(ctx_);
            const char* msg = JS_ToCString(ctx_, ex);
            uart_log(msg ? msg : "JS load_app exception");
            JS_FreeCString(ctx_, msg);
            JS_FreeValue(ctx_, ex);
            JS_FreeValue(ctx_, ret);
            handle_execution_failure();
            return false;
        }

        JS_FreeValue(ctx_, ret);
        consecutive_hook_failures_ = 0;
        is_loaded_ = true;
        return true;
    }

    bool load_app_from_file(const char* path) {
        if (!path)
            return false;

        static constexpr size_t kMaxScriptSize = 16384;
#if defined(AURORA_HOST_TEST)
        int vfs_fd = VfsManager::instance().open(path, 0);
        if (vfs_fd >= 0) {
            char* buf = static_cast<char*>(js_heap_.allocate(kMaxScriptSize + 1));
            if (!buf) {
                VfsManager::instance().close(vfs_fd);
                return false;
            }
            int bytes_read = VfsManager::instance().read(vfs_fd, buf, static_cast<int>(kMaxScriptSize));
            VfsManager::instance().close(vfs_fd);
            if (bytes_read < 0) {
                js_heap_.deallocate(buf);
                return false;
            }
            buf[bytes_read] = '\0';
            bool ok = load_app(buf, static_cast<size_t>(bytes_read));
            js_heap_.deallocate(buf);
            return ok;
        }
#endif
        int fd = open(path, 0);
        if (fd < 0)
            return false;

        char* buf = static_cast<char*>(js_heap_.allocate(kMaxScriptSize + 1));
        if (!buf) {
            close(fd);
            return false;
        }

        int bytes_read = read(fd, buf, kMaxScriptSize);
        close(fd);

        if (bytes_read < 0) {
            js_heap_.deallocate(buf);
            return false;
        }

        buf[bytes_read] = '\0';
        bool ok = load_app(buf, static_cast<size_t>(bytes_read));
        js_heap_.deallocate(buf);
        return ok;
    }

    // 调用脚本的 create_ui() / createUi() 工厂钩子并移交根视图所有权给宿主。
    // 若脚本未定义该钩子或返回的不是未挂载的 View，则返回 nullptr。
    UI::View* call_create_ui() {
        if (script_faulted_ || !ctx_ || !is_loaded_) {
            return nullptr;
        }

        JSValue global_obj = JS_GetGlobalObject(ctx_);
        JSValue fn = JS_GetPropertyStr(ctx_, global_obj, "create_ui");
        if (!JS_IsFunction(ctx_, fn)) {
            JS_FreeValue(ctx_, fn);
            fn = JS_GetPropertyStr(ctx_, global_obj, "createUi");
        }
        JSValue this_target = global_obj;
        bool need_free_this = false;

        if (!JS_IsFunction(ctx_, fn)) {
            JS_FreeValue(ctx_, fn);
            JSValue app_obj = JS_GetPropertyStr(ctx_, global_obj, "app");
            if (JS_IsObject(app_obj)) {
                fn = JS_GetPropertyStr(ctx_, app_obj, "create_ui");
                if (!JS_IsFunction(ctx_, fn)) {
                    JS_FreeValue(ctx_, fn);
                    fn = JS_GetPropertyStr(ctx_, app_obj, "createUi");
                }
                this_target = app_obj;
                need_free_this = true;
            } else {
                JS_FreeValue(ctx_, app_obj);
                JS_FreeValue(ctx_, global_obj);
                return nullptr;
            }
        }

        UI::View* result_view = nullptr;
        if (JS_IsFunction(ctx_, fn)) {
            begin_execution_budget();
            JSValue ret = JS_Call(ctx_, fn, this_target, 0, nullptr);
            if (JS_IsException(ret)) {
                JSValue ex = JS_GetException(ctx_);
                const char* msg = JS_ToCString(ctx_, ex);
                uart_log(msg ? msg : "JS create_ui exception");
                JS_FreeCString(ctx_, msg);
                JS_FreeValue(ctx_, ex);
                handle_execution_failure();
            } else {
                consecutive_hook_failures_ = 0;
                JsViewUserData* ud = js_to_view_ud(ctx_, ret);
                if (ud && ud->view && !ud->attached) {
                    ud->attached = true;
                    result_view = ud->view;
                }
            }
            JS_FreeValue(ctx_, ret);
        }

        JS_FreeValue(ctx_, fn);
        if (need_free_this) {
            JS_FreeValue(ctx_, this_target);
        }
        JS_FreeValue(ctx_, global_obj);
        return result_view;
    }

    bool call_hook(const char* hook_name) {
        if (script_faulted_ || !ctx_ || !is_loaded_ || !hook_name) {
            return false;
        }

        JSValue global_obj = JS_GetGlobalObject(ctx_);
        JSValue hook_func = JS_GetPropertyStr(ctx_, global_obj, hook_name);
        JSValue this_target = global_obj;
        bool need_free_this = false;

        // 若顶级未声明，尝试在 global.app 或 global.AppInstance 对象上查找
        if (!JS_IsFunction(ctx_, hook_func)) {
            JS_FreeValue(ctx_, hook_func);
            JSValue app_obj = JS_GetPropertyStr(ctx_, global_obj, "app");
            if (JS_IsObject(app_obj)) {
                hook_func = JS_GetPropertyStr(ctx_, app_obj, hook_name);
                this_target = app_obj;
                need_free_this = true;
            } else {
                JS_FreeValue(ctx_, app_obj);
                JS_FreeValue(ctx_, global_obj);
                return true; // 钩子未定义为正常空操作，非错误
            }
        }

        bool ok = true;
        if (JS_IsFunction(ctx_, hook_func)) {
            begin_execution_budget();
            JSValue ret = JS_Call(ctx_, hook_func, this_target, 0, nullptr);
            if (JS_IsException(ret)) {
                JSValue ex = JS_GetException(ctx_);
                const char* msg = JS_ToCString(ctx_, ex);
                uart_log(msg ? msg : "JS hook exception");
                JS_FreeCString(ctx_, msg);
                JS_FreeValue(ctx_, ex);
                handle_execution_failure();
                ok = false;
            } else {
                consecutive_hook_failures_ = 0;
            }
            JS_FreeValue(ctx_, ret);
        }

        JS_FreeValue(ctx_, hook_func);
        if (need_free_this) {
            JS_FreeValue(ctx_, this_target);
        }
        JS_FreeValue(ctx_, global_obj);
        return ok;
    }
};

#endif // AURORA_JS_MINI_PROGRAM_ENGINE_HPP
