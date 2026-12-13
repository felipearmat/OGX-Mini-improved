// The input-source combo (UserSettings/InputSourceCombo.h): Start + Back alone moves the input
// between USB and the GPIO ports; the original Xbox's dashboard combo must not
// (MegaCadeDev/OGX-Mini-2026#108).
#include <cstdint>

#include "UserSettings/InputSourceCombo.h"
#include "test.h"

namespace {

using B = GamepadBits;
constexpr uint16_t kStartBack = B::BUTTON_START | B::BUTTON_BACK;
constexpr unsigned kChecks = 2500 / 600;  // UserSettings.cpp: one check per 600 ms

}

TEST(start_and_back_alone_match) {
    CHECK(input_source_combo::matches(kStartBack, 0, 0, 0));
    CHECK(input_source_combo::matches(kStartBack, 0, 31, 31));  // resting triggers
}

TEST(dashboard_combo_with_both_triggers_does_not_match) {
    CHECK(!input_source_combo::matches(kStartBack, 0, 255, 255));
    CHECK(!input_source_combo::matches(kStartBack, 0, 255, 0));
    CHECK(!input_source_combo::matches(kStartBack, 0, 0, 200));
}

TEST(any_other_button_or_dpad_does_not_match) {
    CHECK(!input_source_combo::matches(kStartBack | B::BUTTON_LB | B::BUTTON_RB, 0, 0, 0));
    CHECK(!input_source_combo::matches(kStartBack | B::BUTTON_A, 0, 0, 0));
    CHECK(!input_source_combo::matches(kStartBack, B::DPAD_UP, 0, 0));
    CHECK(!input_source_combo::matches(B::BUTTON_START, 0, 0, 0));
    CHECK(!input_source_combo::matches(B::BUTTON_BACK, 0, 0, 0));
}

TEST(hold_fires_once_after_the_hold_time_and_needs_a_release) {
    input_source_combo::Hold hold;
    for (unsigned i = 1; i < kChecks; ++i)
        CHECK(!hold.update(true, kChecks));
    CHECK(hold.update(true, kChecks));  // 2.4 s
    for (int i = 0; i < 20; ++i)
        CHECK(!hold.update(true, kChecks));  // still held: no second step
    CHECK(!hold.update(false, kChecks));
    for (unsigned i = 1; i < kChecks; ++i)
        CHECK(!hold.update(true, kChecks));
    CHECK(hold.update(true, kChecks));
}

TEST(a_release_restarts_the_hold) {
    input_source_combo::Hold hold;
    CHECK(!hold.update(true, kChecks));
    CHECK(!hold.update(true, kChecks));
    CHECK(!hold.update(false, kChecks));
    for (unsigned i = 1; i < kChecks; ++i)
        CHECK(!hold.update(true, kChecks));
    CHECK(hold.update(true, kChecks));
}

TEST(usb_controller_state_is_kept_until_its_next_report_or_unplug) {
    input_source_combo::clear_usb();
    CHECK(!input_source_combo::usb_held());
    input_source_combo::note_usb(kStartBack, 0, 0, 0);
    CHECK(input_source_combo::usb_held());
    input_source_combo::note_usb(kStartBack, 0, 255, 255);  // dashboard combo
    CHECK(!input_source_combo::usb_held());
    input_source_combo::note_usb(kStartBack, 0, 0, 0);
    input_source_combo::clear_usb();  // unplugged
    CHECK(!input_source_combo::usb_held());
}

TEST(blinks_per_source) {
    CHECK_EQ(input_source_combo::blinks_for(0), 1);  // USB
    CHECK_EQ(input_source_combo::blinks_for(1), 2);  // PS1 / PS2
    CHECK_EQ(input_source_combo::blinks_for(4), 5);  // N64
}

TEST_MAIN()
