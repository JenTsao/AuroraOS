// =============================================================================
// test_quickjs_vm.cpp — Unit tests for QuickJS MiniProgramEngine & JsHeap
//
// Strategy: Initialize the KernelHeap with a static buffer, instantiate
// JsMiniProgramEngine, and measure the difference in KernelHeap free memory
// to verify 100% memory isolation. Test evaluation, native API bindings,
// lifecycle hooks, instruction budget interrupts, and circuit breaker.
// =============================================================================

#include <gtest/gtest.h>
#include <iostream>
#include <cstdint>
#include <array>

#include "memory.hpp"
#include "../../apps/js_mini_program_engine.hpp"
#include "../../runtime/js_app.hpp"
#include "../../drivers/display/framebuffer.hpp"
#include "../../drivers/sensor/sensor_framework.hpp"
#include "../../ui/ui_config.hpp"

// Global dependencies provided with external linkage in test_lua_vm.cpp
extern AuroraFrameBuffer g_fb;
extern HeartRateSensor g_health_sensor;
extern void aurora_get_time(uint32_t& h, uint32_t& m);

class QuickJsVmTest : public ::testing::Test {
protected:
    static constexpr std::size_t kHeapSize = 128 * 1024;
    alignas(8) std::array<uint8_t, kHeapSize> heap_storage_{};

    void SetUp() override {
        KernelHeap::instance().init(heap_storage_.data(), heap_storage_.data() + kHeapSize);
    }
};

TEST_F(QuickJsVmTest, InitializationMemoryIsolation) {
    const std::size_t kernel_free_before = KernelHeap::instance().get_free_memory();

    JsMiniProgramEngine<131072> engine;
    bool init_ok = engine.init();
    ASSERT_TRUE(init_ok);

    const std::size_t mem_used = engine.get_used_memory();
    const std::size_t kernel_free_after = KernelHeap::instance().get_free_memory();

    std::cout << "\n[QuickJS Memory] VM Initialization took: " << mem_used
              << " bytes (" << (mem_used / 1024) << " KB)\n";

    EXPECT_GT(mem_used, 1000);
    EXPECT_LT(mem_used, 120000);

    // 验证内核堆完全未被触碰（0 污染、0 碎片）
    EXPECT_EQ(kernel_free_before, kernel_free_after);
}

TEST_F(QuickJsVmTest, BasicJavaScriptEvaluation) {
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());

    const char* script = R"(
        const arr = [1, 2, 3, 4, 5];
        const doubled = arr.map(x => x * 2);
        const sum = doubled.reduce((acc, v) => acc + v, 0);
        if (sum !== 30) {
            throw new Error("Math verification failed: " + sum);
        }
    )";

    EXPECT_TRUE(engine.load_app(script));
    EXPECT_GT(engine.get_used_memory(), 0);
}

TEST_F(QuickJsVmTest, NativeApiBindings) {
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());

    const char* script = R"(
        // 1. aurora.print and console.log
        aurora.print("QuickJS engine initialized in AuroraOS");
        console.log("Console logging works seamlessly");

        // 2. aurora.getHeartRate
        const hr = aurora.getHeartRate();

        // 3. aurora.fillRect
        aurora.fillRect(0, 0, 10, 10, 0xF800);

        // 4. aurora.getTime
        const t = aurora.getTime();
        if (typeof t.hour !== 'number' || typeof t.minute !== 'number') {
            throw new Error("Invalid time object returned");
        }
    )";

    EXPECT_TRUE(engine.load_app(script));
}

TEST_F(QuickJsVmTest, LifecycleHooksTopLevel) {
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());

    const char* script = R"(
        var state = "init";
        function onLoad() {
            state = "loaded";
        }
        function onShow() {
            state = "visible";
        }
        function onHide() {
            state = "hidden";
        }
        function onUnload() {
            state = "destroyed";
        }
    )";

    ASSERT_TRUE(engine.load_app(script));

    EXPECT_TRUE(engine.call_hook("onLoad"));
    EXPECT_TRUE(engine.call_hook("onShow"));
    EXPECT_TRUE(engine.call_hook("onHide"));
    EXPECT_TRUE(engine.call_hook("onUnload"));
}

TEST_F(QuickJsVmTest, LifecycleHooksInAppObject) {
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());

    const char* script = R"(
        var app = {
            loaded: false,
            onLoad: function() {
                this.loaded = true;
                aurora.print("app.onLoad called");
            },
            onShow: function() {
                aurora.print("app.onShow called");
            }
        };
    )";

    ASSERT_TRUE(engine.load_app(script));
    EXPECT_TRUE(engine.call_hook("onLoad"));
    EXPECT_TRUE(engine.call_hook("onShow"));
}

TEST_F(QuickJsVmTest, InstructionBudgetInterruptsInfiniteLoop) {
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());

    // 设置极低指令预算
    engine.set_instruction_budget(5000);

    const char* infinite_loop = R"(
        let count = 0;
        while (true) {
            count++;
        }
    )";

    // 预算耗尽后应当迅速中断并返回 false，绝对不可死锁宿主线程
    bool result = engine.load_app(infinite_loop);
    EXPECT_FALSE(result);
}

TEST_F(QuickJsVmTest, CircuitBreakerTripsOnConsecutiveErrors) {
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());

    const char* buggy_script = R"(
        function onLoad() {
            throw new Error("Fatal script defect");
        }
    )";

    ASSERT_TRUE(engine.load_app(buggy_script));
    EXPECT_FALSE(engine.is_script_faulted());

    // 连续调用 3 次抛错钩子
    EXPECT_FALSE(engine.call_hook("onLoad"));
    EXPECT_FALSE(engine.call_hook("onLoad"));
    EXPECT_FALSE(engine.call_hook("onLoad"));

    // 熔断器应当触发
    EXPECT_TRUE(engine.is_script_faulted());

    // 熔断期间后续调用直接拒绝
    EXPECT_FALSE(engine.call_hook("onLoad"));

    // 手动重置后恢复
    engine.reset_script_fault();
    EXPECT_FALSE(engine.is_script_faulted());
}

TEST_F(QuickJsVmTest, JsAppLifecycleIntegration) {
    auroraos::runtime::AppManifest manifest;
    strncpy(manifest.name, "quickjs_demo", sizeof(manifest.name) - 1);
    strncpy(manifest.version, "1.0.0", sizeof(manifest.version) - 1);

    auroraos::runtime::JsApp<131072> app(manifest, "/apps/test.js");
    EXPECT_STREQ(app.get_name(), "quickjs_demo");
    EXPECT_EQ(app.get_state(), auroraos::runtime::AppState::Created);
}

// =============================================================================
// 回归用例：QuickJS 私有堆必须驱动 QuickJS 自身的内存记账与自动 GC
//
// JS_NewRuntime2 把 JSMallocState* 交给宿主分配器，约定由分配器维护
// malloc_size 并拦截 malloc_limit；QuickJS 只在 JS_NewObject 里依据
// malloc_size 与 malloc_gc_threshold 决定是否 JS_RunGC。若宿主回调不记账，
// 自动 GC 永不触发，128KB 池会在短循环里直接 OOM，而不是回收垃圾。
// =============================================================================
TEST_F(QuickJsVmTest, AutomaticGarbageCollectionReclaimsCyclicGarbage) {
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());

    // 0 = 不限制指令预算，避免本用例测的是超时而不是内存
    engine.set_instruction_budget(0);

    // 循环引用是 QuickJS 引用计数回收不了、只能靠 JS_RunGC 的形态。
    // 若宿主分配器不向 JSMallocState 记账，或 GC 阈值高于私有池容量，
    // 自动 GC 永不触发，这些垃圾会一直堆积到 OOM。
    const char* cyclic_garbage = R"(
        for (let i = 0; i < 10000; i++) {
            const a = {};
            const b = {};
            a.self = a;
            a.other = b;
            b.back = a;
        }
    )";

    EXPECT_TRUE(engine.load_app(cyclic_garbage));
    // GC 生效时池不会被吃干：仍有可观余量
    EXPECT_GT(engine.get_free_memory(), 0u);
    EXPECT_LT(engine.get_used_memory(), engine.get_total_memory());
}

TEST_F(QuickJsVmTest, HeapExhaustionIsGracefulAndRecoverable) {
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());
    engine.set_instruction_budget(0);

    // 构造必然吃满私有池的字符串拼接链
    const char* hog = R"(
        let s = "x";
        for (let i = 0; i < 100000; i++) {
            s = s + s;
        }
    )";

    // 内存耗尽必须表现为可捕获的执行失败，而不是宿主崩溃/挂死
    EXPECT_FALSE(engine.load_app(hog));

    // 池被耗尽后引擎仍需可用：释放后小脚本可以正常执行
    EXPECT_TRUE(engine.load_app("var ping = 1 + 1;"));
}

TEST_F(QuickJsVmTest, EngineRecoversAfterBudgetInterruption) {
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());

    engine.set_instruction_budget(5000);
    EXPECT_FALSE(engine.load_app("while (true) {}"));

    // 恢复预算后，同一 Runtime/Context 必须能继续正常求值
    engine.set_instruction_budget(500000);
    EXPECT_TRUE(engine.load_app("var recovered = 42;"));
}

TEST_F(QuickJsVmTest, SmallPoolBelowMinimumRefusesInitSafely) {
    // KI-015：64KB 池无法完成 JS_NewContext 及 aurora.ui 原生绑定初始化。
    // 引擎层必须在创建 JSContext 前安全拒绝，而不是在初始化期 OOM 崩溃。
    JsMiniProgramEngine<65536> engine;
    EXPECT_FALSE(engine.init());
    EXPECT_EQ(engine.get_context(), nullptr);
    EXPECT_FALSE(engine.load_app("var x = 1;"));
    engine.teardown();

    // 默认 JsHeap 模板参数必须与推荐安全容量（128KB）一致
    JsHeap<> default_pool;
    EXPECT_EQ(default_pool.get_total_memory(), 131072u);
}

TEST_F(QuickJsVmTest, BareRuntimeSmallPoolContextCreationDoesNotRecurseOnOom) {
    // KI-015 根因回归：绕过 JsMiniProgramEngine 的池容量保护，直接用
    // JsHeap<65536> + JS_NewRuntime2 创建 JSContext。
    // 修复前初始化期 OOM 时 JS_ThrowError2 回退 obj=JS_NULL 后仍执行
    // build_backtrace，对非对象 error_obj 定义属性抛 TypeError，重新进入
    // build_backtrace 形成 6 帧无限递归，最终触发宿主原生栈溢出崩溃。
    // 修复后必须存活并干净返回/释放（实测修复后 64KB 裸池可完成上下文创建），
    // 且分配器记账不越界。
    JsHeap<65536> heap;
    JSMallocFunctions mf = JsHeap<65536>::get_malloc_functions();
    JSRuntime* rt = JS_NewRuntime2(&mf, &heap);
    ASSERT_NE(rt, nullptr);
    JS_SetMemoryLimit(rt, 65536);
    JS_SetGCThreshold(rt, 32768);

    JSContext* ctx = JS_NewContext(rt);
    if (ctx) {
        // 64KB 属于欠容量池，QuickJS 的 void intrinsic 初始化失败后 JS_NewContext
        // 可能仍返回带未决异常的部分上下文；此处只要求求值调用本身不引发宿主崩溃。
        JSValue v = JS_Eval(ctx, "1 + 1", 5, "<p>", JS_EVAL_TYPE_GLOBAL);
        JS_FreeValue(ctx, v);
        JS_FreeContext(ctx);
    }
    JS_FreeRuntime(rt);
    EXPECT_LE(heap.get_used_memory(), heap.get_total_memory());
    EXPECT_LE(heap.get_free_memory(), heap.get_total_memory());
}

TEST_F(QuickJsVmTest, OomPropertyChurnStressIsRecoverable) {
    // KI-015 补充覆盖：在默认 128KB 池上制造对象 shape / 属性定义 / 异常回溯的
    // 高频内存压力（覆盖属性分配失败与 TypeError 路径），要求不触发栈溢出且可恢复。
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());
    engine.set_instruction_budget(0);

    const char* churn = R"(
        for (let round = 0; round < 20; round++) {
            let objs = [];
            try {
                for (let i = 0; i < 2000; i++) {
                    objs.push({a: i, b: "key_" + i, c: [i, i + 1, i + 2]});
                    objs[i]["dyn" + i] = i;
                }
            } catch (e) {
                // 触发带 backtrace 的属性访问/类型异常路径
                try { Object.defineProperty(e, "extra_" + round, { value: 1 }); } catch (e2) {}
            }
            objs = null;
        }
        var survived_churn = true;
    )";
    engine.load_app(churn);

    // 清除可能触发的熔断计数后，引擎仍可正常求值
    engine.reset_script_fault();
    EXPECT_TRUE(engine.load_app("var ping_after_churn = 40 + 2;"));
}

TEST_F(QuickJsVmTest, LeanIntrinsicProfileReducesRamAndKeepsCoreBuiltins) {
    // P1-1 (KI-016)：精简穿戴内建档位必须显著减少 VM 初始化 RAM，
    // 同时保留 JSON / RegExp / Date / MapSet 等核心能力，并支持切回 FULL。
    size_t full_used = 0;
    {
        JsMiniProgramEngine<131072> full_engine;
        full_engine.set_intrinsic_profile(JsIntrinsicProfile::FULL);
        ASSERT_TRUE(full_engine.init());
        full_used = full_engine.get_used_memory();
        EXPECT_TRUE(full_engine.load_app(
            "if (typeof Promise === 'undefined' || typeof BigInt === 'undefined') { throw new Error('FULL incomplete'); }"));
    }

    JsMiniProgramEngine<131072> lean_engine;
    lean_engine.set_intrinsic_profile(JsIntrinsicProfile::WEARABLE_LEAN);
    ASSERT_TRUE(lean_engine.init());
    const size_t lean_used = lean_engine.get_used_memory();
    // 64 位宿主 JSValue=16B / 指针=8B，精简档可省 ~17KB；32 位宿主 (-m32) 采用
    // NaN-boxing (JSValue=8B / 指针=4B)，内建对象体积减半，省下约 8~11KB。
    const size_t min_expected_savings = (sizeof(void*) >= 8u) ? 12000u : 6000u;
    EXPECT_LT(lean_used + min_expected_savings, full_used) << "full_used=" << full_used << ", lean_used=" << lean_used;

    const char* lean_script = R"(
        var m = new Map();
        m.set("k", 7);
        var s = new Set([1, 2, 3]);
        var okRe = /hello/.test("say hello");
        var okJson = JSON.stringify({a: 1}) === '{"a":1}';
        var d = new Date(0);
        if (!okRe || !okJson || m.get("k") !== 7 || !s.has(3) || d.getTime() !== 0) {
            throw new Error("lean core builtin broken");
        }
        if (typeof BigInt !== "undefined") {
            throw new Error("BigInt should not be installed in lean profile");
        }
    )";
    EXPECT_TRUE(lean_engine.load_app(lean_script));

    // 重新以 FULL 初始化后重型内建恢复可用
    lean_engine.set_intrinsic_profile(JsIntrinsicProfile::FULL);
    ASSERT_TRUE(lean_engine.init());
    EXPECT_TRUE(lean_engine.load_app("if (typeof BigInt === 'undefined') { throw new Error('no BigInt'); }"));
}

TEST_F(QuickJsVmTest, ConfigurableMaxStackSizeContainsDeepRecursion) {
    // P1-2 (KI-016)：收紧 C 栈预算后，无限递归必须由 QuickJS 以可捕获异常终止，
    // 绝不能撑破宿主物理栈，且单次栈溢出不应直接触发熔断。
    JsMiniProgramEngine<131072> engine;
    ASSERT_TRUE(engine.init());
    EXPECT_EQ(engine.get_max_stack_size(), 32768u); // host 默认兼容值

    // 16KB 在 host x86-64 下足够容纳 JS_Eval 解析调用链 + 正常执行，
    // 而无限递归会迅速触顶被拦截（生产 4KB 任务栈配置见 Kconfig）。
    engine.set_max_stack_size(16384u);
    EXPECT_EQ(engine.get_max_stack_size(), 16384u);
    EXPECT_TRUE(engine.load_app("var normal_under_cap = 2 + 2;"));

    EXPECT_FALSE(engine.load_app("function rec(n) { return 1 + rec(n + 1); } rec(0);"));
    EXPECT_FALSE(engine.is_script_faulted());
    EXPECT_TRUE(engine.load_app("var stack_recovered = 6 * 7;"));
}
