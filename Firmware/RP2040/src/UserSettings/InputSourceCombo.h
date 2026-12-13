#ifndef _OGXM_INPUT_SOURCE_COMBO_H_
#define _OGXM_INPUT_SOURCE_COMBO_H_

#include <atomic>
#include <cstdint>

#include "Gamepad/GamepadBits.h"

/* Custom fix: the input-source combo (Start + Back held about 2.5 s, UserSettings::
 * check_for_input_source_change, boards without Bluetooth) moves the controller input from USB to a
 * wired PS1/PS2, GameCube, Dreamcast or N64 port. The original Xbox's dashboard combo
 * (Back + Start + both triggers) used to match it, since only buttons and D-pad were compared: the
 * input went to the PS1/PS2 port, the USB controller still connected but was ignored, and the
 * choice stayed in the flash (MegaCadeDev/OGX-Mini-2026#108). Now:
 *  - only Start + Back counts: no other button, no D-pad, both triggers released;
 *  - with a GPIO source, the GPIO poll overwrites gamepad 0, so the USB controller's own input is
 *    kept here (HostManager::process_report) and its Start + Back goes straight back to USB;
 *  - the status LED blinks once per step of the new source (USB 1, PS1/PS2 2, GameCube 3,
 *    Dreamcast 4, N64 5), and the combo must be released before it cycles again. */
namespace input_source_combo {

    constexpr uint8_t kTriggerReleasedMax = 32;  // a trigger below this counts as released

    inline bool matches(uint16_t buttons, uint8_t dpad, uint8_t trigger_l, uint8_t trigger_r)
    {
        return buttons == (GamepadBits::BUTTON_START | GamepadBits::BUTTON_BACK) && dpad == 0 &&
               trigger_l < kTriggerReleasedMax && trigger_r < kTriggerReleasedMax;
    }

    /* The USB controller on gamepad 0: whether its latest report holds the combo. Kept until its
     * next report (a pad held still sends no new one) or until it is unplugged. */
    inline std::atomic<bool>& usb_held_flag()
    {
        static std::atomic<bool> held{false};
        return held;
    }
    inline void note_usb(uint16_t buttons, uint8_t dpad, uint8_t trigger_l, uint8_t trigger_r)
    {
        usb_held_flag().store(matches(buttons, dpad, trigger_l, trigger_r), std::memory_order_relaxed);
    }
    inline void clear_usb() { usb_held_flag().store(false, std::memory_order_relaxed); }
    inline bool usb_held() { return usb_held_flag().load(std::memory_order_relaxed); }

    /* Hold time, counted in combo checks (one per UserSettings::GP_CHECK_DELAY_MS, 600 ms). */
    class Hold
    {
    public:
        /* Returns true once per hold, after `checks` checks in a row with the combo held. */
        bool update(bool held, unsigned checks)
        {
            if (!held) {
                count_ = 0;
                fired_ = false;
                return false;
            }
            if (fired_)
                return false;  // released first before the next step
            if (++count_ < checks)
                return false;
            count_ = 0;
            fired_ = true;
            return true;
        }

    private:
        unsigned count_{0};
        bool fired_{false};
    };

    /* LED blinks that show a source (HostInputSource value + 1). */
    constexpr uint8_t blinks_for(uint8_t source) { return static_cast<uint8_t>(source + 1); }

} // namespace input_source_combo

#endif // _OGXM_INPUT_SOURCE_COMBO_H_
