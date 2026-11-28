#include "USBDevice/HostCommand.h"

#include <algorithm>
#include <cstring>


namespace host_command {
namespace {

constexpr uint8_t kNoMode = 0xFF;
/* Written by the USB task (tud_task, Core0), read by the boards' mode check (Core0, or Core1 on
 * the Pico W in Wii mode). One byte: its loads and stores are whole. */
volatile uint8_t s_mode = kNoMode;
uint8_t s_reply[64];

bool ours(tusb_control_request_t const* request) {
    return request->bmRequestType_bit.type == TUSB_REQ_TYPE_VENDOR &&
           request->bmRequestType_bit.recipient == TUSB_REQ_RCPT_DEVICE &&
           request->bRequest == kRequest && request->wValue == kMagic;
}

}  // namespace

bool control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const* request) {
    if (!ours(request)) return false;
    if (stage != CONTROL_STAGE_SETUP) return true;  // data / status stages of a request taken here

    if (request->bmRequestType_bit.direction == TUSB_DIR_IN) {
        if (request->wLength < sizeof(kIdentity)) return false;  // stall: too short to answer
        std::memcpy(s_reply, kIdentity, sizeof(kIdentity));
        uint16_t len = sizeof(kIdentity);
        s_reply[len++] = current_mode();
        const char* version = OGXM_VERSION;
        const size_t room = sizeof(s_reply) - len;
        const size_t vlen = std::min(std::strlen(version), room);
        std::memcpy(s_reply + len, version, vlen);
        len += static_cast<uint16_t>(vlen);
        return tud_control_xfer(rhport, request, s_reply, std::min<uint16_t>(len, request->wLength));
    }

    if (request->wLength != 0 || request->wIndex > 0xFE) return false;  // stall
    s_mode = static_cast<uint8_t>(request->wIndex);
    return tud_control_status(rhport, request);
}

bool take_mode(uint8_t& mode) {
    const uint8_t m = s_mode;
    if (m == kNoMode) return false;
    s_mode = kNoMode;
    mode = m;
    return true;
}

}  // namespace host_command
