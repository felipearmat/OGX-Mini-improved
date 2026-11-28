// Host tests: the computer's mode request and "who are you" over USB (USBDevice/HostCommand.h).
#include <cstring>
#include <vector>

#include "test.h"
#include "USBDevice/HostCommand.h"

namespace {
std::vector<uint8_t> g_sent;
int g_status = 0;
uint8_t g_mode = 17;  // KBM
}  // namespace

bool tud_control_xfer(uint8_t, tusb_control_request_t const*, void* buffer, uint16_t len) {
    g_sent.assign(static_cast<uint8_t*>(buffer), static_cast<uint8_t*>(buffer) + len);
    return true;
}
bool tud_control_status(uint8_t, tusb_control_request_t const*) {
    ++g_status;
    return true;
}
uint8_t host_command::current_mode() { return g_mode; }

static tusb_control_request_t request(uint8_t bm, uint8_t b, uint16_t value, uint16_t index, uint16_t length) {
    tusb_control_request_t r{};
    r.bmRequestType = bm;
    r.bRequest = b;
    r.wValue = value;
    r.wIndex = index;
    r.wLength = length;
    return r;
}

TEST(who_are_you_answers_the_identity_mode_and_version) {
    g_sent.clear();
    auto r = request(0xC0, host_command::kRequest, host_command::kMagic, 0, 64);
    CHECK(host_command::control_xfer_cb(0, CONTROL_STAGE_SETUP, &r));
    CHECK(g_sent.size() == 5 + std::strlen(OGXM_VERSION));
    CHECK(std::memcmp(g_sent.data(), "OGXM", 4) == 0);
    CHECK(g_sent[4] == 17);
    CHECK(std::memcmp(g_sent.data() + 5, OGXM_VERSION, std::strlen(OGXM_VERSION)) == 0);
    // Cut to what the host asked for; too short to hold the identity: refused (stall).
    auto shorter = request(0xC0, host_command::kRequest, host_command::kMagic, 0, 5);
    CHECK(host_command::control_xfer_cb(0, CONTROL_STAGE_SETUP, &shorter));
    CHECK(g_sent.size() == 5);
    auto tiny = request(0xC0, host_command::kRequest, host_command::kMagic, 0, 3);
    CHECK(!host_command::control_xfer_cb(0, CONTROL_STAGE_SETUP, &tiny));
}

TEST(a_mode_request_is_left_once_for_the_mode_check) {
    uint8_t mode = 0;
    CHECK(!host_command::take_mode(mode));
    const int before = g_status;
    auto r = request(0x40, host_command::kRequest, host_command::kMagic, 6, 0);  // D-Input/Debug
    CHECK(host_command::control_xfer_cb(0, CONTROL_STAGE_SETUP, &r));
    CHECK(g_status == before + 1);
    // The later stages of a request taken here are ours too, and change nothing.
    CHECK(host_command::control_xfer_cb(0, CONTROL_STAGE_ACK, &r));
    CHECK(host_command::take_mode(mode));
    CHECK(mode == 6);
    CHECK(!host_command::take_mode(mode));  // once
    // With data, or the "none" value: refused, nothing left.
    auto with_data = request(0x40, host_command::kRequest, host_command::kMagic, 6, 2);
    CHECK(!host_command::control_xfer_cb(0, CONTROL_STAGE_SETUP, &with_data));
    auto none = request(0x40, host_command::kRequest, host_command::kMagic, 0xFF, 0);
    CHECK(!host_command::control_xfer_cb(0, CONTROL_STAGE_SETUP, &none));
    CHECK(!host_command::take_mode(mode));
}

TEST(other_requests_go_to_the_output_driver) {
    uint8_t mode = 0;
    const tusb_control_request_t others[] = {
        request(0x40, host_command::kRequest, 0x1234, 6, 0),           // wrong magic
        request(0x40, 0x01, host_command::kMagic, 6, 0),               // another request
        request(0x41, host_command::kRequest, host_command::kMagic, 6, 0),  // to an interface
        request(0xC1, 0x01, 0x0100, 0, 20),                            // an Xbox / XInput one
        request(0x21, host_command::kRequest, host_command::kMagic, 6, 0),  // class, not vendor
    };
    for (const auto& r : others) CHECK(!host_command::control_xfer_cb(0, CONTROL_STAGE_SETUP, &r));
    CHECK(!host_command::take_mode(mode));
}

TEST_MAIN()
