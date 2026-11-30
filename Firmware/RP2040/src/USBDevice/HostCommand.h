#ifndef _OGXM_HOST_COMMAND_H_
#define _OGXM_HOST_COMMAND_H_

#include <cstdint>

#include "tusb.h"

/* Custom: a mode change asked by the computer over USB, in every output mode and on every board,
 * with no controller and no probe (Tools/hybrid/ogxm_hybrid.py mode / debug).
 *
 * Two vendor requests to the device itself (recipient: device), taken before the output driver's
 * own vendor requests:
 *   - IN  (bmRequestType 0xC0), bRequest kRequest, wValue kMagic, wIndex 0, wLength 4..64:
 *     "who are you": answers kIdentity, then the current mode, then the firmware version text.
 *     The tool finds the adapter by this, whatever VID / PID the mode shows.
 *   - OUT (bmRequestType 0x40), bRequest kRequest, wValue kMagic, wIndex = the mode
 *     (DeviceDriverType), wLength 0: the adapter stores that mode and restarts in it.
 * Anything else goes to the driver as before. A console never sends these (the request and the
 * magic are this project's own), and a real controller asked "who are you" refuses it (a stall).
 *
 * The OUT request only leaves the mode here; the boards' mode check takes it
 * (UserSettings::take_probe_command), as it takes the probe's mode command. */
namespace host_command {

constexpr uint8_t kRequest = 0xD7;
constexpr uint16_t kMagic = 0x4F47;  // "OG"
constexpr uint8_t kIdentity[4] = {'O', 'G', 'X', 'M'};

/* From tud_vendor_control_xfer_cb: true when the request was one of these two. */
bool control_xfer_cb(uint8_t rhport, uint8_t stage, tusb_control_request_t const* request);

/* The same mode request inside a HID report, for computers where the mode's own driver holds the
 * adapter and a vendor request cannot reach it (Windows, macOS): the web app writes it with WebHID
 * into an output or feature report the mode already has. kHidSignatureLength bytes anywhere in the
 * report: 'O' 'G' 'X' 'M', kRequest, the mode, the mode's complement (mode ^ 0xFF), 'G'; the rest
 * of the report is ignored. From tud_hid_set_report_cb, before the output driver: true when the
 * report carried it (then the driver never sees that report). */
constexpr uint8_t kHidSignatureLength = 8;
bool hid_report_cb(uint8_t const* buffer, uint16_t length);

/* The mode the computer asked for, once (raw DeviceDriverType value). */
bool take_mode(uint8_t& mode);

/* The current mode for "who are you" (defined with UserSettings; the host tests define their own). */
uint8_t current_mode();

}  // namespace host_command

#endif  // _OGXM_HOST_COMMAND_H_
