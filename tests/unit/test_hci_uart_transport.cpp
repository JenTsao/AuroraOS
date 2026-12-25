#include <gtest/gtest.h>
#include "net/ble/hci/hci_uart_transport.hpp"
#include "net/ble/hci/hci_packet.hpp"
#include "net/ble/hal_ble_impl.hpp"
#include "net/link_layer.hpp"
#include "kernel/core/device.hpp"
#include <string>
#include <vector>

using namespace auroraos::ble::hci;

// ---------------------------------------------------------------------------
// Mock CharDevice for HCI UART Transport
// ---------------------------------------------------------------------------
class MockUartDevice : public CharDevice {
public:
    std::vector<uint8_t> tx_data;

    MockUartDevice() : CharDevice("mock_uart") {}

    int open() override { return 0; }
    int close() override { return 0; }

    int write(const char* buf, int len, int /*flags*/, void* /*user*/) override {
        if (!buf || len <= 0) return 0;
        for (int i = 0; i < len; ++i) {
            tx_data.push_back(static_cast<uint8_t>(buf[i]));
        }
        return len;
    }

    void clear_tx() {
        tx_data.clear();
    }
};

// ---------------------------------------------------------------------------
// LinkLayer 旁路嗅探器：捕获 HciTransport::on_hardware_rx 投递到 BleHci 链路的帧。
// on_hardware_rx 传入 LinkLayer 的 data/len 不含 H4 类型字节（见 hci_uart_transport.cpp），
// H4 包类型通过 channel_or_ethtype 传递；tap 在协议处理器分发前必定被调用。
// ---------------------------------------------------------------------------
class HciRxCaptureTap : public auroraos::net::ILinkTap {
public:
    std::vector<std::vector<uint8_t>> frames;

    void on_frame(const uint8_t* frame, int len, auroraos::net::PacketDirection dir,
                  auroraos::net::LinkType link_type, const char* ifname) noexcept override {
        if (dir != auroraos::net::PacketDirection::Rx || link_type != auroraos::net::LinkType::BleHci ||
            !frame || len <= 0) {
            return;
        }
        if (ifname) {
            last_ifname.assign(ifname);
        }
        frames.emplace_back(frame, frame + len);
    }

    std::string last_ifname;
};

// ---------------------------------------------------------------------------
// Test Fixture
// ---------------------------------------------------------------------------
class HciUartTransportTest : public ::testing::Test {
protected:
    MockUartDevice mock_dev;
    HciUartTransport* transport = nullptr;
    HciRxCaptureTap rx_tap;

    void SetUp() override {
        transport = new HciUartTransport(&mock_dev);
        transport->init();
        g_hci_transport = transport;
        ASSERT_TRUE(auroraos::net::LinkLayer::instance().register_tap(&rx_tap));
    }

    void TearDown() override {
        auroraos::net::LinkLayer::instance().unregister_tap(&rx_tap);
        g_hci_transport = nullptr;
        delete transport;
    }
};

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------

TEST_F(HciUartTransportTest, SendCommandH4Framing) {
    uint8_t cmd[4] = {0x03, 0x0C, 0x00, 0x00}; // Reset command
    int rc = transport->send_cmd(cmd, 3);
    EXPECT_EQ(rc, 0);

    // Should prepend H4 packet type 0x01 (Command)
    ASSERT_EQ(mock_dev.tx_data.size(), 4u);
    EXPECT_EQ(mock_dev.tx_data[0], 0x01);
    EXPECT_EQ(mock_dev.tx_data[1], 0x03);
    EXPECT_EQ(mock_dev.tx_data[2], 0x0C);
    EXPECT_EQ(mock_dev.tx_data[3], 0x00);
}

TEST_F(HciUartTransportTest, SendAclDataH4Framing) {
    uint8_t acl[8] = {0x40, 0x00, 0x04, 0x00, 0xAA, 0xBB, 0xCC, 0xDD};
    int rc = transport->send_acl(acl, 8);
    EXPECT_EQ(rc, 0);

    // Should prepend H4 packet type 0x02 (ACL)
    ASSERT_EQ(mock_dev.tx_data.size(), 9u);
    EXPECT_EQ(mock_dev.tx_data[0], 0x02);
    for (size_t i = 0; i < 8; ++i) {
        EXPECT_EQ(mock_dev.tx_data[1 + i], acl[i]);
    }
}

TEST_F(HciUartTransportTest, FeedRxHciEventComplete) {
    // HCI Command Complete Event for Reset:
    // H4 Type: 0x04
    // Event Code: 0x0E (Command Complete)
    // Param Len: 0x04
    // Num HCI Cmd Pkts: 0x01
    // Opcode: 0x0C03 (Reset, LE)
    // Status: 0x00 (Success)
    const uint8_t raw_event[] = {0x04, 0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00};

    for (uint8_t byte : raw_event) {
        transport->feed_rx_byte(byte);
    }

    EXPECT_EQ(transport->get_rx_packets(), 1u);
    EXPECT_EQ(transport->get_rx_bytes(), sizeof(raw_event));
    EXPECT_EQ(transport->get_rx_errors(), 0u);
    ASSERT_EQ(rx_tap.frames.size(), 1u);
    const std::vector<uint8_t> expected_body1(raw_event + 1, raw_event + sizeof(raw_event));
    EXPECT_EQ(rx_tap.frames[0], expected_body1);
    EXPECT_EQ(rx_tap.last_ifname, "ble0");

    // After valid event feed, transport returns to WaitPacketType —— 第二个完整事件须被独立解析上报。
    const uint8_t raw_disconn_event[] = {0x04, 0x05, 0x04, 0x00, 0x40, 0x00, 0x13};
    for (uint8_t byte : raw_disconn_event) {
        transport->feed_rx_byte(byte);
    }

    EXPECT_EQ(transport->get_rx_packets(), 2u);
    EXPECT_EQ(transport->get_rx_bytes(), sizeof(raw_event) + sizeof(raw_disconn_event));
    EXPECT_EQ(transport->get_rx_errors(), 0u);
    ASSERT_EQ(rx_tap.frames.size(), 2u);
    const std::vector<uint8_t> expected_body2(raw_disconn_event + 1,
                                               raw_disconn_event + sizeof(raw_disconn_event));
    EXPECT_EQ(rx_tap.frames[1], expected_body2);
}

TEST_F(HciUartTransportTest, FeedRxHciAclComplete) {
    // HCI ACL Packet:
    // H4 Type: 0x02
    // Handle (12b) + PB (2b) + BC (2b): 0x0040 (Handle 0x0040)
    // Data Length (2B, LE): 0x0004
    // Payload: 4 bytes
    const uint8_t raw_acl[] = {0x02, 0x40, 0x00, 0x04, 0x00, 0x11, 0x22, 0x33, 0x44};

    // 在收齐最后一个 payload 字节之前不得提前上报不完整包。
    for (size_t i = 0; i + 1 < sizeof(raw_acl); ++i) {
        transport->feed_rx_byte(raw_acl[i]);
        EXPECT_EQ(transport->get_rx_packets(), 0u) << "Premature dispatch after " << (i + 1) << " bytes";
    }
    EXPECT_TRUE(rx_tap.frames.empty());

    transport->feed_rx_byte(raw_acl[sizeof(raw_acl) - 1]);

    EXPECT_EQ(transport->get_rx_packets(), 1u);
    EXPECT_EQ(transport->get_rx_bytes(), sizeof(raw_acl));
    EXPECT_EQ(transport->get_rx_errors(), 0u);
    ASSERT_EQ(rx_tap.frames.size(), 1u);
    const std::vector<uint8_t> expected_body(raw_acl + 1, raw_acl + sizeof(raw_acl));
    EXPECT_EQ(rx_tap.frames[0], expected_body);
}

TEST_F(HciUartTransportTest, FeedRxIgnoresGarbageAndRecovers) {
    // Garbage bytes before valid event (0xFF / 0xAA / 0x55 均非合法 H4 类型)
    transport->feed_rx_byte(0xFF);
    transport->feed_rx_byte(0xAA);
    transport->feed_rx_byte(0x55);

    EXPECT_EQ(transport->get_rx_packets(), 0u);
    EXPECT_EQ(transport->get_rx_errors(), 3u);
    EXPECT_EQ(transport->get_rx_bytes(), 3u);
    EXPECT_TRUE(rx_tap.frames.empty());

    // Now send valid event —— 状态机须仍处于 WaitPacketType，且垃圾字节不混入 payload。
    const uint8_t valid_event[] = {0x04, 0x0E, 0x04, 0x01, 0x03, 0x0C, 0x00};
    for (uint8_t byte : valid_event) {
        transport->feed_rx_byte(byte);
    }

    EXPECT_EQ(transport->get_rx_packets(), 1u);
    EXPECT_EQ(transport->get_rx_errors(), 3u);
    EXPECT_EQ(transport->get_rx_bytes(), 3u + sizeof(valid_event));
    ASSERT_EQ(rx_tap.frames.size(), 1u);
    const std::vector<uint8_t> expected_body(valid_event + 1, valid_event + sizeof(valid_event));
    EXPECT_EQ(rx_tap.frames[0], expected_body);
}
