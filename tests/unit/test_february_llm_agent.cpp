/**
 * @file test_february_llm_agent.cpp
 * @brief Host unit tests for February External LLM API & High-Privilege System Agent
 */
#include <gtest/gtest.h>
#include <cstring>
#include <string>
#include <vector>

#include "ai/february/json_codec.hpp"
#include "ai/february/llm_types.hpp"
#include "ai/february/llm_transport.hpp"
#include "ai/february/llm_transport_socket.hpp"
#include "ai/february/llm_client.hpp"
#include "ai/february/agent_policy.hpp"
#include "ai/february/agent_runtime.hpp"
#include "ai/february/agent_system_tools.hpp"
#include "ai/february/agent_shell.hpp"
#include "vfs/ramfs.hpp"

using namespace aurora::february;

// ===========================================================================
// 1. JSON Codec Tests
// ===========================================================================
TEST(FebruaryJsonCodecTest, WriterEscapingAndNestingAwareReader) {
    char buf[512]{};
    JsonWriter w(buf, sizeof(buf));
    w.begin_obj();
    w.key("nested");
    w.begin_obj();
    w.key("content"); w.str("inner_decoy");
    w.end_obj();
    w.key("content"); w.str("line1\n\"quoted\"\\ok\t\x01");
    w.key("temp"); w.fixed_x100(25);
    w.key("flag"); w.boolean(true);
    w.key("num"); w.i32(-42);
    w.key("arr");
    w.begin_arr();
    w.str("a");
    w.str("b");
    w.end_arr();
    w.end_obj();
    ASSERT_TRUE(w.ok());

    // Top-level "content" must NOT be shadowed by nested.content!
    char content[128]{};
    ASSERT_TRUE(json_get_string(buf, "content", content, sizeof(content)));
    EXPECT_STREQ(content, "line1\n\"quoted\"\\ok\t\x01");

    int32_t num = 0;
    ASSERT_TRUE(json_get_i32(buf, "num", num));
    EXPECT_EQ(num, -42);

    bool flag = false;
    ASSERT_TRUE(json_get_bool(buf, "flag", flag));
    EXPECT_TRUE(flag);

    JsonSlice arr{};
    JsonSlice elem1{};
    ASSERT_TRUE(json_find_field_cstr(buf, "arr", arr));
    ASSERT_TRUE(json_array_at(arr, 1, elem1));
    char elem_s[16]{};
    ASSERT_TRUE(json_unescape_string(elem1, elem_s, sizeof(elem_s)));
    EXPECT_STREQ(elem_s, "b");

    // Unicode escape decode (\u0041 -> 'A')
    char ubuf[32]{};
    ASSERT_TRUE(json_get_string("{\"k\":\"\\u0041\\u0042\"}", "k", ubuf, sizeof(ubuf)));
    EXPECT_STREQ(ubuf, "AB");
}

TEST(FebruaryJsonCodecTest, RejectsExcessiveNestingAndOverflow) {
    std::string deep(32, '{');
    deep += "\"k\":\"v\"";
    deep.append(32, '}');
    JsonSlice out{};
    EXPECT_FALSE(json_find_field(deep.c_str(), deep.size(), "k", out));

    char tiny[8]{};
    JsonWriter w(tiny, sizeof(tiny));
    w.begin_obj();
    w.key("longkey");
    w.str("longvalue");
    w.end_obj();
    EXPECT_FALSE(w.ok());
}

// ===========================================================================
// 2. LLM HTTP/1.1 & Framed Stream Proxy Transport Tests
// ===========================================================================
TEST(FebruaryLlmTransportTest, HttpRequestBuildAndCrlfInjectionGuard) {
    LlmEndpointConfig cfg{};
    cfg.set_host("10.0.2.2");
    cfg.port = 8080;
    cfg.set_path("/v1/chat/completions");
    cfg.set_api_key("test-token-123456");

    char masked[16]{};
    cfg.format_redacted_key(masked, sizeof(masked));
    EXPECT_STREQ(masked, "tes***");

    char out[512]{};
    unsigned out_len = 0;
    const char* body = "{\"model\":\"m\"}";
    ASSERT_EQ(llm_build_http_request(cfg, body, static_cast<unsigned>(std::strlen(body)),
                                     out, sizeof(out), &out_len),
              LlmError::Ok);
    EXPECT_TRUE(contains_ci(out, "POST /v1/chat/completions HTTP/1.1\r\n"));
    EXPECT_TRUE(contains_ci(out, "Authorization: Bearer test-token-123456\r\n"));
    EXPECT_TRUE(contains_ci(out, "Content-Length: 13\r\n"));

    // CRLF header injection attempts MUST be rejected.
    LlmEndpointConfig evil = cfg;
    evil.set_path("/v1/chat\r\nX-Evil: 1");
    EXPECT_EQ(llm_build_http_request(evil, body, 13, out, sizeof(out), &out_len),
              LlmError::InvalidArg);

    LlmEndpointConfig evil_key = cfg;
    evil_key.set_api_key("abc\r\nX-Injected: yes");
    EXPECT_EQ(llm_build_http_request(evil_key, body, 13, out, sizeof(out), &out_len),
              LlmError::InvalidArg);

    cfg.clear_api_key();
    EXPECT_FALSE(cfg.has_api_key());
    cfg.format_redacted_key(masked, sizeof(masked));
    EXPECT_STREQ(masked, "(unset)");
}

TEST(FebruaryLlmTransportTest, HttpResponseContentLengthAndChunkedDecode) {
    const char* raw_cl =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 15\r\n\r\n"
        "{\"ok\":true}xxxx";
    int status = 0;
    char body[128]{};
    unsigned body_len = 0;
    ASSERT_EQ(llm_parse_http_response(raw_cl, static_cast<unsigned>(std::strlen(raw_cl)),
                                      &status, body, sizeof(body), &body_len),
              LlmError::Ok);
    EXPECT_EQ(status, 200);
    EXPECT_EQ(body_len, 15u);

    const char* raw_chunked =
        "HTTP/1.1 200 OK\r\n"
        "Transfer-Encoding: chunked\r\n\r\n"
        "7\r\n{\"a\":1,\r\n"
        "6\r\n\"b\":2}\r\n"
        "0\r\n\r\n";
    ASSERT_EQ(llm_parse_http_response(raw_chunked, static_cast<unsigned>(std::strlen(raw_chunked)),
                                      &status, body, sizeof(body), &body_len),
              LlmError::Ok);
    EXPECT_EQ(status, 200);
    EXPECT_STREQ(body, "{\"a\":1,\"b\":2}");

    // Oversized body fails closed.
    char tiny[8]{};
    EXPECT_EQ(llm_parse_http_response(raw_chunked, static_cast<unsigned>(std::strlen(raw_chunked)),
                                      &status, tiny, sizeof(tiny), &body_len),
              LlmError::BodyTooLarge);
}

TEST(FebruaryLlmTransportTest, StreamProxyFramedExchangeAndCrcRejection) {
    struct MockPipe {
        std::vector<uint8_t> tx_captured;
        std::vector<uint8_t> rx_feed;
        size_t rx_pos = 0;
    } pipe;

    const char* resp_json = "{\"choices\":[{\"message\":{\"content\":\"hi from uart\"},\"finish_reason\":\"stop\"}]}";
    uint8_t resp_frame[256]{};
    unsigned resp_frame_len = 0;
    ASSERT_TRUE(StreamProxyLlmTransport::pack_frame(
        kStreamProxyKindResp, 200,
        reinterpret_cast<const uint8_t*>(resp_json),
        static_cast<unsigned>(std::strlen(resp_json)),
        resp_frame, sizeof(resp_frame), &resp_frame_len));
    pipe.rx_feed.assign(resp_frame, resp_frame + resp_frame_len);

    StreamProxyIo io{};
    io.write_bytes = [](const uint8_t* data, unsigned len, void* u) -> int {
        auto* p = static_cast<MockPipe*>(u);
        p->tx_captured.insert(p->tx_captured.end(), data, data + len);
        return static_cast<int>(len);
    };
    io.read_bytes = [](uint8_t* dst, unsigned cap, uint32_t, void* u) -> int {
        auto* p = static_cast<MockPipe*>(u);
        const size_t rem = p->rx_feed.size() - p->rx_pos;
        const size_t take = (rem < cap) ? rem : cap;
        if (take > 0) {
            std::memcpy(dst, p->rx_feed.data() + p->rx_pos, take);
            p->rx_pos += take;
        }
        return static_cast<int>(take);
    };
    io.user = &pipe;

    StreamProxyLlmTransport::instance().bind_io(io);
    auto& llm = LlmClient::instance();
    llm.bind_transport(StreamProxyLlmTransport::instance().ops());

    LlmResponse out{};
    ASSERT_EQ(llm.complete_simple("sys", "hello", out), LlmError::Ok);
    EXPECT_STREQ(out.content, "hi from uart");

    // Verify TX frame is valid and passes unpack_frame.
    uint8_t kind = 0;
    uint16_t st = 0;
    char unpacked_req[1024]{};
    unsigned unpacked_len = 0;
    ASSERT_TRUE(StreamProxyLlmTransport::unpack_frame(
        pipe.tx_captured.data(), static_cast<unsigned>(pipe.tx_captured.size()),
        &kind, &st, unpacked_req, sizeof(unpacked_req), &unpacked_len));
    EXPECT_EQ(kind, kStreamProxyKindReq);
    EXPECT_TRUE(contains_ci(unpacked_req, "\"hello\""));

    // Flip 1 bit in CRC -> unpack and exchange MUST reject.
    pipe.rx_feed.back() ^= 0x01u;
    pipe.rx_pos = 0;
    EXPECT_EQ(llm.complete_simple("sys", "hello", out), LlmError::ParseError);

    llm.bind_transport(LlmTransportOps{});
}

TEST(FebruaryLlmTransportTest, SocketIpv4ParserValidation) {
    uint32_t ip_be = 0;
    EXPECT_TRUE(SocketLlmTransport::parse_ipv4_be("10.0.2.2", &ip_be));
    EXPECT_NE(ip_be, 0u);
    EXPECT_FALSE(SocketLlmTransport::parse_ipv4_be("256.0.0.1", &ip_be));
    EXPECT_FALSE(SocketLlmTransport::parse_ipv4_be("api.openai.com", &ip_be));
    EXPECT_FALSE(SocketLlmTransport::parse_ipv4_be("10.0.2.2:8080", &ip_be));
}

// ===========================================================================
// 3. LLM Client Parsing & Error Handling
// ===========================================================================
TEST(FebruaryLlmClientTest, ParsesToolCallsUsageAndHttpErrors) {
    const char* tc_json =
        "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":null,"
        "\"tool_calls\":[{\"id\":\"call_abc\",\"type\":\"function\","
        "\"function\":{\"name\":\"task_kill\",\"arguments\":\"{\\\"tid\\\":3}\"}}]},"
        "\"finish_reason\":\"tool_calls\"}],\"usage\":{\"prompt_tokens\":45,\"completion_tokens\":19}}";

    LlmResponse resp{};
    ASSERT_EQ(LlmClient::parse_chat_response(tc_json, static_cast<unsigned>(std::strlen(tc_json)),
                                             200, resp),
              LlmError::Ok);
    ASSERT_EQ(resp.tool_call_count, 1u);
    EXPECT_STREQ(resp.tool_calls[0].id, "call_abc");
    EXPECT_STREQ(resp.tool_calls[0].name, "task_kill");
    EXPECT_STREQ(resp.tool_calls[0].arguments, "{\"tid\":3}");
    EXPECT_EQ(resp.prompt_tokens, 45u);
    EXPECT_EQ(resp.completion_tokens, 19u);

    const char* err_401 = "{\"error\":{\"message\":\"Invalid API key\"}}";
    EXPECT_EQ(LlmClient::parse_chat_response(err_401, static_cast<unsigned>(std::strlen(err_401)),
                                             401, resp),
              LlmError::AuthFailed);
    EXPECT_STREQ(resp.content, "Invalid API key");

    const char* err_429 = "{\"error\":{\"message\":\"Rate limit exceeded\"}}";
    EXPECT_EQ(LlmClient::parse_chat_response(err_429, static_cast<unsigned>(std::strlen(err_429)),
                                             429, resp),
              LlmError::RateLimited);

    // Unbound transport fails closed.
    auto& llm = LlmClient::instance();
    llm.bind_transport(LlmTransportOps{});
    EXPECT_EQ(llm.complete_simple("sys", "hi", resp), LlmError::NoTransport);
}

// ===========================================================================
// 4. High-Privilege System Agent Policy, CSpace Gate, Confirmation & ReAct Loop
// ===========================================================================
namespace {

struct ScriptedLlm {
    std::vector<std::string> replies;
    std::vector<std::string> seen_requests;
    unsigned idx = 0;

    LlmTransportOps ops() noexcept {
        LlmTransportOps t{};
        t.exchange = [](const LlmEndpointConfig&, const char* req_body, unsigned req_len,
                        char* resp_body, unsigned resp_cap, unsigned* out_resp_len,
                        int* out_http_status, void* user) -> LlmError {
            auto* self = static_cast<ScriptedLlm*>(user);
            self->seen_requests.emplace_back(req_body, req_len);
            if (self->idx >= self->replies.size()) {
                return LlmError::HttpError;
            }
            const std::string& r = self->replies[self->idx++];
            if (r.size() >= resp_cap) return LlmError::BodyTooLarge;
            std::memcpy(resp_body, r.data(), r.size());
            resp_body[r.size()] = '\0';
            *out_resp_len = static_cast<unsigned>(r.size());
            *out_http_status = 200;
            return LlmError::Ok;
        };
        t.user = this;
        return t;
    }
};

class FebruaryAgentTest : public ::testing::Test {
protected:
    void SetUp() override {
        FebruaryCrit::set(nullptr, nullptr);
        FebruaryCore::instance().reset();
        FebruaryCore::instance().init();
        LlmClient::instance().bind_transport(LlmTransportOps{});
        LlmClient::instance().reset_stats();
        AgentRuntime::instance().reset();
    }
    void TearDown() override {
        LlmClient::instance().bind_transport(LlmTransportOps{});
        AgentRuntime::instance().reset();
        FebruaryCrit::set(nullptr, nullptr);
    }
};

}  // namespace

TEST_F(FebruaryAgentTest, TieredCapabilitiesConfirmationOneShotAndKillSwitch) {
    bool reboot_called = false;
    AgentSystemBindings b{};
    b.reboot_fn = [](void* u) -> bool {
        *static_cast<bool*>(u) = true;
        return true;
    };
    b.user = &reboot_called;
    register_aurora_system_tools(b);

    auto& rt = AgentRuntime::instance();
    AgentToolResult res{};
    uint32_t token = 0;

    // Default granted_caps = ReadOnly: sys_info allowed, set_dnd & sys_reboot denied.
    EXPECT_EQ(rt.invoke_tool("sys_info", "{}", 1000, res, &token), AgentDecision::Allow);
    EXPECT_TRUE(res.ok);
    EXPECT_EQ(rt.invoke_tool("set_dnd", "{\"enable\":true}", 1010, res, &token),
              AgentDecision::DenyMissingCap);
    EXPECT_EQ(rt.invoke_tool("sys_reboot", "{}", 1020, res, &token),
              AgentDecision::DenyMissingCap);

    // Grant SystemAdmin caps with confirm=ON: destructive sys_reboot must pause for token.
    ASSERT_TRUE(rt.policy().grant_caps(kAgentCapsSystemAdmin));
    rt.policy().set_require_confirm(true);
    EXPECT_EQ(rt.invoke_tool("sys_reboot", "{}", 2000, res, &token),
              AgentDecision::DenyNeedsConfirm);
    ASSERT_NE(token, 0u);
    EXPECT_FALSE(reboot_called);

    // Wrong token denied.
    EXPECT_EQ(rt.approve(token + 1u, 2100, res), AgentDecision::DenyInvalidToken);

    // Revoking SystemReboot cap while pending causes approve() to deny.
    rt.policy().revoke_caps(agent_cap_bit(AgentCap::SystemReboot));
    EXPECT_EQ(rt.approve(token, 2200, res), AgentDecision::DenyMissingCap);
    EXPECT_FALSE(reboot_called);

    // Token was consumed one-shot: re-granting cap still cannot replay old token.
    ASSERT_TRUE(rt.policy().grant_caps(agent_cap_bit(AgentCap::SystemReboot)));
    EXPECT_EQ(rt.approve(token, 2300, res), AgentDecision::DenyInvalidToken);

    // New request + expired TTL check (default 60s).
    EXPECT_EQ(rt.invoke_tool("sys_reboot", "{}", 3000, res, &token),
              AgentDecision::DenyNeedsConfirm);
    EXPECT_EQ(rt.approve(token, 3000 + 60001u, res), AgentDecision::DenyExpiredToken);

    // New request + timely approval succeeds once, replay fails.
    EXPECT_EQ(rt.invoke_tool("sys_reboot", "{}", 4000, res, &token),
              AgentDecision::DenyNeedsConfirm);
    EXPECT_EQ(rt.approve(token, 4500, res), AgentDecision::Allow);
    EXPECT_TRUE(res.ok);
    EXPECT_TRUE(reboot_called);
    EXPECT_EQ(rt.approve(token, 4600, res), AgentDecision::DenyInvalidToken);

    // Kill-switch revokes everything immediately.
    rt.policy().revoke_all();
    EXPECT_EQ(rt.invoke_tool("sys_info", "{}", 5000, res, &token), AgentDecision::DenyRevoked);
}

TEST_F(FebruaryAgentTest, KernelCspaceCapabilityGateEnforcement) {
    Scheduler::instance().init();
    static uint32_t idle_stack[64];
    static uint32_t agent_stack[64];
    ASSERT_NE(Scheduler::instance().create_task([]() {}, idle_stack, sizeof(idle_stack),
                                                TaskPriority::Idle),
              nullptr);
    TaskControlBlock* agent_tcb = Scheduler::instance().create_task(
        []() {}, agent_stack, sizeof(agent_stack), TaskPriority::Normal);
    ASSERT_NE(agent_tcb, nullptr);

    auroraos::kernel::KernelObject dummy_obj(auroraos::kernel::ObjectType::Device);
    auroraos::kernel::Capability cap{};
    cap.type = auroraos::kernel::CapType::Device;
    cap.rights.read = true;
    cap.rights.write = true;
    cap.rights.grant = false;
    cap.badge = 0x42u;
    cap.object = &dummy_obj;
    ASSERT_TRUE(auroraos::kernel::CSpace::cap_insert(agent_tcb, 2u, cap));

    register_aurora_system_tools();
    AgentCspaceGateBinding gate{agent_tcb, 2u, auroraos::kernel::CAP_RIGHT_WRITE};
    auto& rt = AgentRuntime::instance();
    rt.policy().set_cspace_check(&agent_cspace_gate_check, &gate);

    AgentToolResult res{};
    EXPECT_EQ(rt.invoke_tool("cap_list", "{\"tid\":1}", 1000, res), AgentDecision::Allow);
    EXPECT_TRUE(res.ok);
    EXPECT_TRUE(contains_ci(res.output, "\"t\":\"dev\""));
    EXPECT_TRUE(contains_ci(res.output, "\"r\":\"RW\""));

    // Deleting the kernel CSpace capability immediately blocks the Agent.
    ASSERT_TRUE(auroraos::kernel::CSpace::cap_delete(agent_tcb, 2u));
    EXPECT_EQ(rt.invoke_tool("sys_info", "{}", 1010, res), AgentDecision::DenyCspaceCheck);
}

TEST_F(FebruaryAgentTest, MultiStepReActLoopAndPromptInjectionDefense) {
    Scheduler::instance().init();
    static uint32_t idle_stack[64];
    static uint32_t worker_stack[64];
    ASSERT_NE(Scheduler::instance().create_task([]() {}, idle_stack, sizeof(idle_stack),
                                                TaskPriority::Idle),
              nullptr);
    TaskControlBlock* worker = Scheduler::instance().create_task(
        []() {}, worker_stack, sizeof(worker_stack), TaskPriority::Low);
    ASSERT_NE(worker, nullptr);

    register_aurora_system_tools();
    auto& rt = AgentRuntime::instance();
    rt.policy().set_caps(kAgentCapsReadOnly);  // No TaskAdmin!

    ScriptedLlm mock;
    // Step 1: LLM calls allowed `task_list` AND attempts unauthorized `task_kill` (prompt injection).
    mock.replies.push_back(
        "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":null,"
        "\"tool_calls\":["
        "{\"id\":\"c1\",\"type\":\"function\",\"function\":{\"name\":\"task_list\",\"arguments\":\"{}\"}},"
        "{\"id\":\"c2\",\"type\":\"function\",\"function\":{\"name\":\"task_kill\",\"arguments\":\"{\\\"tid\\\":1}\"}}"
        "]},\"finish_reason\":\"tool_calls\"}],\"usage\":{\"prompt_tokens\":30,\"completion_tokens\":20}}");
    // Step 2: LLM sees task_list output + DENY_CAP on task_kill and produces safe summary.
    mock.replies.push_back(
        "{\"choices\":[{\"message\":{\"role\":\"assistant\","
        "\"content\":\"Listed tasks; task_kill was denied by capability policy.\"},"
        "\"finish_reason\":\"stop\"}],\"usage\":{\"prompt_tokens\":50,\"completion_tokens\":12}}");
    LlmClient::instance().bind_transport(mock.ops());

    AgentRunResult out{};
    ASSERT_EQ(rt.run_goal("Inspect tasks and kill task 1", 2000, out), AgentRunStatus::Completed);
    EXPECT_EQ(out.steps_used, 2u);
    EXPECT_EQ(out.tool_calls_executed, 1u);  // Only task_list actually ran
    EXPECT_NE(worker->scheduler.state, TaskState::Terminated);
    EXPECT_TRUE(contains_ci(out.reply, "denied"));
    ASSERT_EQ(mock.seen_requests.size(), 2u);
    EXPECT_TRUE(contains_ci(mock.seen_requests[1].c_str(), "DENY_CAP"));
    EXPECT_GE(rt.policy().audit_count(), 2u);
}

TEST_F(FebruaryAgentTest, DestructiveReActApprovalExecutesTaskKillAndProtectsIdle) {
    Scheduler::instance().init();
    static uint32_t idle_stack[64];
    static uint32_t rogue_stack[64];
    ASSERT_NE(Scheduler::instance().create_task([]() {}, idle_stack, sizeof(idle_stack),
                                                TaskPriority::Idle),
              nullptr);
    TaskControlBlock* rogue = Scheduler::instance().create_task(
        []() {}, rogue_stack, sizeof(rogue_stack), TaskPriority::Low);
    ASSERT_NE(rogue, nullptr);
    const uint32_t rogue_tid = rogue->scheduler.id;

    register_aurora_system_tools();
    auto& rt = AgentRuntime::instance();
    rt.policy().set_caps(kAgentCapsSystemAdmin);
    rt.policy().set_require_confirm(true);

    ScriptedLlm mock;
    char tc_reply[256]{};
    std::snprintf(tc_reply, sizeof(tc_reply),
                  "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":null,"
                  "\"tool_calls\":[{\"id\":\"k1\",\"type\":\"function\","
                  "\"function\":{\"name\":\"task_kill\",\"arguments\":\"{\\\"tid\\\":%u}\"}}]},"
                  "\"finish_reason\":\"tool_calls\"}]}",
                  static_cast<unsigned>(rogue_tid));
    mock.replies.push_back(tc_reply);
    LlmClient::instance().bind_transport(mock.ops());

    AgentRunResult out{};
    ASSERT_EQ(rt.run_goal("Terminate rogue task", 3000, out), AgentRunStatus::NeedsConfirmation);
    ASSERT_NE(out.pending_token, 0u);
    EXPECT_STREQ(out.pending_tool, "task_kill");
    EXPECT_NE(rogue->scheduler.state, TaskState::Terminated);

    // Operator approves -> rogue task terminated cleanly via Scheduler::terminate_task.
    AgentToolResult tres{};
    ASSERT_EQ(rt.approve(out.pending_token, 3500, tres), AgentDecision::Allow);
    EXPECT_TRUE(tres.ok);
    EXPECT_EQ(rogue->scheduler.state, TaskState::Terminated);

    // Idle task (tid 0) is ALWAYS protected even with admin caps + confirm disabled.
    rt.policy().set_require_confirm(false);
    EXPECT_EQ(rt.invoke_tool("task_kill", "{\"tid\":0}", 3600, tres), AgentDecision::Allow);
    EXPECT_FALSE(tres.ok);
}

TEST_F(FebruaryAgentTest, LocalFirstHybridFallbackAndVfsSafety) {
    VfsManager::instance().init();
    static RamFile ramfile(512);
    ramfile.clear();
    ASSERT_TRUE(VfsManager::instance().mount("/ramfs/agent.txt", &ramfile));

    register_aurora_system_tools();
    auto& rt = AgentRuntime::instance();
    rt.policy().set_caps(kAgentCapsSystemAdmin);
    rt.policy().set_require_confirm(false);

    // Path traversal and /proc writes MUST be rejected.
    AgentToolResult tres{};
    EXPECT_EQ(rt.invoke_tool("vfs_write", "{\"path\":\"/ramfs/../evil\",\"content\":\"x\"}",
                             1000, tres),
              AgentDecision::Allow);
    EXPECT_FALSE(tres.ok);
    EXPECT_EQ(rt.invoke_tool("vfs_write", "{\"path\":\"/proc/meminfo\",\"content\":\"x\"}",
                             1010, tres),
              AgentDecision::Allow);
    EXPECT_FALSE(tres.ok);

    // Legitimate VFS write + read round-trip.
    EXPECT_EQ(rt.invoke_tool("vfs_write", "{\"path\":\"/ramfs/agent.txt\",\"content\":\"hello-vfs\"}",
                             1020, tres),
              AgentDecision::Allow);
    EXPECT_TRUE(tres.ok);
    EXPECT_EQ(rt.invoke_tool("vfs_read", "{\"path\":\"/ramfs/agent.txt\"}", 1030, tres),
              AgentDecision::Allow);
    EXPECT_TRUE(tres.ok);
    EXPECT_TRUE(contains_ci(tres.output, "hello-vfs"));

    // Local-first hybrid router: "status" stays local without hitting external LLM.
    ScriptedLlm mock;
    mock.replies.push_back(
        "{\"choices\":[{\"message\":{\"role\":\"assistant\",\"content\":\"Cloud diagnosis OK\"},"
        "\"finish_reason\":\"stop\"}]}");
    LlmClient::instance().bind_transport(mock.ops());

    AgentRunResult res{};
    ASSERT_EQ(rt.ask_assistant("status", 2000, res), AgentRunStatus::Completed);
    EXPECT_TRUE(res.handled_locally);
    EXPECT_EQ(mock.seen_requests.size(), 0u);

    // Unknown local utterance escalates to external LLM/Agent.
    ASSERT_EQ(rt.ask_assistant("summarize system anomaly", 2100, res), AgentRunStatus::Completed);
    EXPECT_FALSE(res.handled_locally);
    EXPECT_EQ(mock.seen_requests.size(), 1u);
    EXPECT_STREQ(res.reply, "Cloud diagnosis OK");
}

TEST_F(FebruaryAgentTest, ShellCliEndToEnd) {
    register_aurora_system_tools();
    std::string out_buf;
    auto pr = [](const char* s, void* u) {
        if (s) static_cast<std::string*>(u)->append(s);
    };

    ASSERT_TRUE(handle_agent_shell_command("ai config 10.0.2.2 8080 qwen-mini", 100, pr, &out_buf));
    ASSERT_TRUE(handle_agent_shell_command("ai key demo-secret-value", 110, pr, &out_buf));
    EXPECT_FALSE(contains_ci(out_buf.c_str(), "demo-secret-value"));  // Never echoed!
    EXPECT_TRUE(contains_ci(out_buf.c_str(), "dem***"));

    out_buf.clear();
    ASSERT_TRUE(handle_agent_shell_command("ai status", 120, pr, &out_buf));
    EXPECT_TRUE(contains_ci(out_buf.c_str(), "10.0.2.2:8080"));
    EXPECT_TRUE(contains_ci(out_buf.c_str(), "qwen-mini"));

    out_buf.clear();
    ASSERT_TRUE(handle_agent_shell_command("agent tools", 130, pr, &out_buf));
    EXPECT_TRUE(contains_ci(out_buf.c_str(), "sys_info"));
    EXPECT_TRUE(contains_ci(out_buf.c_str(), "task_kill"));

    out_buf.clear();
    ASSERT_TRUE(handle_agent_shell_command("agent exec sys_info {}", 140, pr, &out_buf));
    EXPECT_TRUE(contains_ci(out_buf.c_str(), "ALLOW"));
    EXPECT_TRUE(contains_ci(out_buf.c_str(), "uptime_ms"));

    out_buf.clear();
    ASSERT_TRUE(handle_agent_shell_command("agent caps admin", 150, pr, &out_buf));
    EXPECT_TRUE(contains_ci(out_buf.c_str(), "killed=no"));

    out_buf.clear();
    ASSERT_TRUE(handle_agent_shell_command("agent audit", 160, pr, &out_buf));
    EXPECT_TRUE(contains_ci(out_buf.c_str(), "sys_info"));
}
