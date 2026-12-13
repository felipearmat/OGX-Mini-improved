#include <cstring>
#include <string>
#include <array>
#include <memory>
#include <pico/multicore.h>
#include <pico/time.h>
#include <hardware/watchdog.h>

#include "tusb.h"

#include "Board/ogxm_log.h"
#include "Board/board_api.h"
#include "Board/DebugProbe.h"
#include "UserSettings/UserSettings.h"
#include "Board/ModeIndicator.h"
#include "UserSettings/ModeCombos.h"
#include "UserSettings/InputSourceCombo.h"
#include "USBDevice/DeviceDriver/KBM/KbmSettings.h"
#include "USBDevice/HostCommand.h"
#include "Diagnostics/Diagnostics.h"
#include "Diagnostics/DiagnosticsBoard.h"
#if defined(CONFIG_EN_BLUETOOTH)
#include "Bluepad32/Bluepad32.h"
#elif defined(CONFIG_OGXM_BOARD_ESP32_BLUEPAD32_I2C)
#include "OGXMini/Board/ESP32_Bluepad32_I2C.h"
#endif

static constexpr uint32_t MODE_CHANGE_WATCHDOG_MS = 8000;

/* Custom: disconnect Bluetooth pads cleanly before a mode-change reboot (see
 * bluepad32::disconnect_pads_before_reboot). Dongle option, default from CMake
 * OGXM_DISCONNECT_PADS_ON_MODE_CHANGE (ON in this fork; OFF keeps the upstream behaviour). */
/* Custom: the Bluetooth controllers to sleep before a restart that drops their links anyway (the
 * Pico W's radio, or the hybrid's ESP32 reset with the RP2040): a Joy-Con that lost its link to a
 * reset did not page the adapter again when pressed and had to be paired again. */
void sleep_bt_pads_before_restart()
{
#if defined(CONFIG_EN_BLUETOOTH)
    bluepad32::disconnect_pads_before_reboot();
#elif defined(CONFIG_OGXM_BOARD_ESP32_BLUEPAD32_I2C)
    esp32_bp32_i2c::sleep_pads_before_reboot();
#endif
}

static void prepare_bt_for_mode_change_reboot()
{
    /* Custom fix: every caller stores a setting and reboots. Arm the watchdog before the first
     * step that talks to the other core, so a stall anywhere reboots the board instead of
     * leaving it frozen (board_api::usb::disconnect_all() re-arms it for the flash write). */
    watchdog_enable(MODE_CHANGE_WATCHDOG_MS, true);
    diag::session_freeze(board_api::ms_since_boot());  // Custom: before the pads are turned off
    if (dongle_settings::get().disconnect_pads_on_mode_change)
        sleep_bt_pads_before_restart();
}

/* Custom: flash key of the dongle options (UserSettings/DongleSettings). */
static const std::string DONGLE_SETTINGS_KEY = "dongle_cfg";
/* Custom: flash key of the mouse + keyboard mode mapping (USBDevice/DeviceDriver/KBM/KbmSettings). */
static const std::string KBM_SETTINGS_KEY = "kbm_cfg";
/* Custom: flash key of the web app's colour per output mode (Board/ModeIndicator.h ModeColors). */
static const std::string LED_COLORS_KEY = "led_colors";

/* Mode combos: Firmware/common/UserSettings/ModeCombos.h (shared with the ESP32 companion). */

#if defined(CONFIG_EN_ESP32)
/* RP2040 + ESP32 hybrids: the ESP32 reads the combos, from the same list. The GPIO modes would
 * take over the I2C pins, and Wii needs the Pico W radio. */
static constexpr const auto& VALID_DRIVER_TYPES = mode_combos::HYBRID_MODES;
#else
static constexpr DeviceDriverType VALID_DRIVER_TYPES[] = {
#if defined(CONFIG_EN_4CH)
    DeviceDriverType::DINPUT_DEBUG,  // Custom: D-Input/Debug, where the web app connects
    DeviceDriverType::XBOXOG, 
    DeviceDriverType::XBOXOG_SB, 
    DeviceDriverType::XINPUT,
    DeviceDriverType::PS3,
    DeviceDriverType::PS4,
    DeviceDriverType::STEAM,
    DeviceDriverType::PSCLASSIC, 
    DeviceDriverType::WIIU,
    DeviceDriverType::WII,
    #if defined(XREMOTE_ROM_AVAILABLE)
    DeviceDriverType::XBOXOG_XR,
    #endif

#elif MAX_GAMEPADS > 1
    DeviceDriverType::DINPUT_DEBUG, 
    DeviceDriverType::SWITCH, 
    DeviceDriverType::WIIU,
    DeviceDriverType::WII,

#else // MAX_GAMEPADS == 1
    DeviceDriverType::XBOXOG, 
    DeviceDriverType::XBOXOG_SB, 
    DeviceDriverType::DINPUT_DEBUG, 
    DeviceDriverType::SWITCH, 
    DeviceDriverType::WIIU,
    DeviceDriverType::WII,
    DeviceDriverType::PS3,
    DeviceDriverType::PS4,
    DeviceDriverType::STEAM,
    DeviceDriverType::PSCLASSIC,
    DeviceDriverType::PS1PS2,
    DeviceDriverType::GAMECUBE,
    DeviceDriverType::DREAMCAST,
    DeviceDriverType::N64,
    DeviceDriverType::XINPUT,
    DeviceDriverType::KBM,
    #if defined(XREMOTE_ROM_AVAILABLE)
    DeviceDriverType::XBOXOG_XR,
    #endif

#endif
};
#endif // CONFIG_EN_ESP32


const std::string UserSettings::INIT_FLAG_KEY()
{
    return std::string("init_flag");
}

const std::string UserSettings::PROFILE_KEY(const uint8_t profile_id)
{
    return std::string("profile_") + std::to_string(profile_id);
}

const std::string UserSettings::ACTIVE_PROFILE_KEY(const uint8_t index)
{
    return std::string("active_id_") + std::to_string(index);
}

const std::string UserSettings::DRIVER_TYPE_KEY()
{
    return std::string("driver_type");
}

const std::string UserSettings::INPUT_SOURCE_KEY()
{
    return std::string("input_source");
}

const std::string UserSettings::DATETIME_KEY()
{
    return std::string("datetime");
}

DeviceDriverType UserSettings::DEFAULT_DRIVER()
{
#if defined(CONFIG_OGXM_FIXED_DRIVER)
    return static_cast<DeviceDriverType>(OGXM_FIXED_DRIVER_TYPE);
#else
    return VALID_DRIVER_TYPES[0];
#endif
}

/* Custom: a command from the PC through the debug probe point (Board/DebugProbe.h), on every
 * board (the hybrid's main loop calls it too, as its combos come from the ESP32): the log options
 * live in RAM; a mode to change to in `driver` (true then: the caller stores it and restarts). */
uint8_t host_command::current_mode()
{
    return static_cast<uint8_t>(UserSettings::get_instance().get_current_driver());
}

bool UserSettings::take_probe_command(DeviceDriverType& driver_out)
{
    /* The computer's mode request over USB (USBDevice/HostCommand.h): same checks as the probe's. */
    uint8_t host_mode;
    if (host_command::take_mode(host_mode)) {
        const DeviceDriverType driver = normalized(static_cast<DeviceDriverType>(host_mode));
        if (is_valid_driver(driver) && driver != current_driver_) {
            diag::event(board_api::ms_since_boot(), "usb: mode %u asked by the computer",
                        static_cast<unsigned>(host_mode));
            driver_out = driver;
            return true;
        }
        diag::event(board_api::ms_since_boot(), "usb: mode %u refused (%s, current %u)",
                    static_cast<unsigned>(host_mode), is_valid_driver(driver) ? "already in it" : "not a mode here",
                    static_cast<unsigned>(current_driver_));
    }

    probe_command_t command;
    if (probe_take_command(&command)) {
        if (command.cmd == PROBE_CMD_OPTIONS) {
            dongle_settings::Settings s = dongle_settings::get();
            s.log_level = command.a > dongle_settings::kLogFlash ? dongle_settings::kLogFlash : command.a;
            s.link_diagnostics = command.b ? 1 : 0;
            dongle_settings::set(s);  // not saved: a restart brings back the saved options
            probe_ack(&command);
        } else if (command.cmd == PROBE_CMD_MODE) {
            const DeviceDriverType driver = normalized(static_cast<DeviceDriverType>(command.a));
            if (is_valid_driver(driver) && driver != current_driver_) {
                probe_ack(&command);
                driver_out = driver;
                return true;
            }
            diag::event(board_api::ms_since_boot(), "probe: mode %u refused (%s, current %u)",
                        static_cast<unsigned>(command.a), is_valid_driver(driver) ? "already in it" : "not a mode here",
                        static_cast<unsigned>(current_driver_));
        }
    }
    return false;
}

//Checks if button combo has been held for 3 seconds, returns true if mode has been changed
bool UserSettings::check_for_driver_change(Gamepad& gamepad)
{
    DeviceDriverType probe_driver = current_driver_;
    if (take_probe_command(probe_driver)) {
        current_driver_ = probe_driver;
        return true;
    }

#if defined(CONFIG_OGXM_FIXED_DRIVER) && !defined(CONFIG_OGXM_FIXED_DRIVER_ALLOW_COMBOS)
    (void)gamepad;
    return false;  // Fixed output build: combos disabled
#else
    /* Combos, Start + L3, a lone Joy-Con's stick as the D-pad and the modes turned off in the web
     * app: UserSettings/ComboCheck.h, shared with the ESP32 of the hybrid. Start + L3 is not
     * checked in Wii mode: there Bluetooth is the Wii link, not the controller input. */
    static mode_combos::ComboCheck s_combo_check;
    const Gamepad::PadIn gp_in = gamepad.get_pad_in();
    const auto result = s_combo_check.update(
        gp_in.buttons, gp_in.dpad, gamepad.combo_stick_as_dpad(), gp_in.joystick_lx, gp_in.joystick_ly,
        current_driver_, current_driver_ != DeviceDriverType::WII,
        [](DeviceDriverType driver) { return UserSettings::get_instance().is_valid_driver(driver); },
        dongle_settings::get());
    if (result.stop_search)
    {
        stop_search(gamepad);
        return false;
    }
    const DeviceDriverType new_driver = result.new_driver;
    if (new_driver == DeviceDriverType::NONE)
    {
        return false;
    }

    current_driver_ = new_driver;
    {
        /* Custom: the session's input-to-use latency goes into the summary kept across the reboot. */
        const Gamepad::LatencyStats lat = gamepad.latency_stats();
        diag::pipeline_latency(lat.samples, lat.avg_us, lat.max_us);
    }
    OGXM_LOG("WII driver check: returning true, new_driver=" + OGXM_TO_STRING(new_driver) + "\n");
    return true;
#endif
}

//Disconnects usb and resets pico, call from core0
bool UserSettings::store_profile(uint8_t index, const UserProfile& profile)
{
    if (profile.id < 1 || profile.id > MAX_PROFILES)
    {
        return false;
    }
    if (index > MAX_GAMEPADS - 1)
    {
        index = 0;
    }

    board_api::usb::disconnect_all();

    nvs_tool_.write(ACTIVE_PROFILE_KEY(index), &profile.id, sizeof(uint8_t));
    nvs_tool_.write(PROFILE_KEY(profile.id), &profile, sizeof(UserProfile));

    board_api::reboot();

    return true;
}

//Disconnects usb and resets pico, call from core0
bool UserSettings::store_profile_and_driver_type(DeviceDriverType new_driver_type, uint8_t index, const UserProfile& profile)
{
    new_driver_type = normalized(new_driver_type);
    if (profile.id < 1 || profile.id > MAX_PROFILES)
    {
        return false;
    }
    if (index > MAX_GAMEPADS - 1)
    {
        index = 0;
    }

    bool valid_driver = false;
    for (const auto& driver : VALID_DRIVER_TYPES)
    {
        if (new_driver_type == driver)
        {
            valid_driver = true;
            break;
        }
    }
    if (!valid_driver)
    {
        new_driver_type = DEFAULT_DRIVER();
    }

    prepare_bt_for_mode_change_reboot();
    board_api::usb::disconnect_all();

    keep_diag_session();  // Custom: session summary (Diagnostics/Diagnostics.h)
    nvs_tool_.write(DRIVER_TYPE_KEY(), reinterpret_cast<const uint8_t*>(&new_driver_type), sizeof(new_driver_type));
    nvs_tool_.write(ACTIVE_PROFILE_KEY(index), &profile.id, sizeof(uint8_t));
    nvs_tool_.write(PROFILE_KEY(profile.id), &profile, sizeof(UserProfile));
    
    board_api::reboot();
    
    return true;
}

//Disconnects usb and resets pico if it's a new & valid mode, call from core0
void UserSettings::store_driver_type(DeviceDriverType new_driver)
{
    new_driver = normalized(new_driver);
    if (!is_valid_driver(new_driver))
    {
        OGXM_LOG("Invalid driver type detected during store: " + OGXM_TO_STRING(new_driver) + "\n");
        return;
    }

    OGXM_LOG("Storing new driver type: " + OGXM_TO_STRING(new_driver) + "\n");
    diag::event(board_api::ms_since_boot(), "mode change to %s", diag::driver_name(new_driver));

    prepare_bt_for_mode_change_reboot();
    board_api::usb::disconnect_all();

    keep_diag_session();  // Custom: session summary (Diagnostics/Diagnostics.h)
    nvs_tool_.write(DRIVER_TYPE_KEY(), &new_driver, sizeof(uint8_t));

    board_api::reboot();
}

// Store driver and reboot only; no disconnect_all(). Use from Core0.
void UserSettings::store_driver_type_and_reboot(DeviceDriverType new_driver)
{
    new_driver = normalized(new_driver);
    if (!is_valid_driver(new_driver))
    {
        OGXM_LOG("Invalid driver type during store_and_reboot: " + OGXM_TO_STRING(new_driver) + "\n");
        return;
    }

    OGXM_LOG("Storing new driver type and rebooting: " + OGXM_TO_STRING(new_driver) + "\n");

    keep_diag_session();  // Custom: session summary (Diagnostics/Diagnostics.h)
    nvs_tool_.write(DRIVER_TYPE_KEY(), &new_driver, sizeof(uint8_t));

    board_api::reboot();
}

// Store driver to flash only. Used from Core0 after watchdog reboot (Wii exit) or from flash_safe_execute callback.
// Updates in-memory current_driver_ so the rest of run() sees the new mode.
bool UserSettings::store_driver_type_only(DeviceDriverType new_driver)
{
    new_driver = normalized(new_driver);
    if (!is_valid_driver(new_driver))
    {
        OGXM_LOG("Invalid driver type in store_driver_type_only: " + OGXM_TO_STRING(new_driver) + "\n");
        return false;
    }

    OGXM_LOG("Storing new driver type (flash only): " + OGXM_TO_STRING(new_driver) + "\n");

    nvs_tool_.write(DRIVER_TYPE_KEY(), &new_driver, sizeof(uint8_t));
    current_driver_ = new_driver;

    return true;
}

uint8_t UserSettings::get_active_profile_id(const uint8_t index)
{
    if (index > MAX_GAMEPADS - 1)
    {
        OGXM_LOG("UserSettings::get_active_profile_id: Invalid index\n");
        return 0x01;
    }

    uint8_t read_profile_id = 0;
    nvs_tool_.read(ACTIVE_PROFILE_KEY(index), &read_profile_id, sizeof(uint8_t));

    if (read_profile_id < 1 || read_profile_id > MAX_PROFILES)
    {
        OGXM_LOG("UserSettings::get_active_profile_id: Invalid profile id\n");
        return 0x01;
    }
    return read_profile_id;
}

UserProfile UserSettings::get_profile_by_index(const uint8_t index)
{
    return get_profile_by_id(get_active_profile_id(index));
}

UserProfile UserSettings::get_profile_by_id(const uint8_t profile_id)
{
    UserProfile profile;
    nvs_tool_.read(PROFILE_KEY(profile_id), &profile, sizeof(UserProfile));

    if (profile.id != profile_id)
    {
        OGXM_LOG("Profile read failed, returning default profile\n");
        return UserProfile();
    }
    return profile;
}

bool UserSettings::is_valid_driver(DeviceDriverType driver)
{
    driver = normalized(driver);  // Custom: the Web App mode is D-Input/Debug
    for (const auto& valid_driver : VALID_DRIVER_TYPES)
    {
        if (driver == valid_driver)
        {
            return true;
        }
    }
    return false;
}

DeviceDriverType UserSettings::get_current_driver()
{
#if defined(CONFIG_OGXM_FIXED_DRIVER) && !defined(CONFIG_OGXM_FIXED_DRIVER_ALLOW_COMBOS)
    return static_cast<DeviceDriverType>(OGXM_FIXED_DRIVER_TYPE);
#else
    if (current_driver_ != DeviceDriverType::NONE)
    {
        return current_driver_;
    }

    uint8_t stored_value = 0;
    bool read_ok = nvs_tool_.read(DRIVER_TYPE_KEY(), &stored_value, sizeof(uint8_t));

    if (read_ok && is_valid_driver(static_cast<DeviceDriverType>(stored_value)))
    {
        OGXM_LOG("Driver type read from flash: " + OGXM_TO_STRING(static_cast<DeviceDriverType>(stored_value)) + "\n");

        current_driver_ = normalized(static_cast<DeviceDriverType>(stored_value));
        return current_driver_;
    }

#if defined(CONFIG_OGXM_DEBUG)
    if (!read_ok)
        OGXM_LOG("Driver type read failed or key missing, using default\n");
    else
        OGXM_LOG("Driver type from flash raw=0x" + std::to_string(stored_value) + " invalid, using default " + OGXM_TO_STRING(DEFAULT_DRIVER()) + "\n");
#else
    OGXM_LOG("Invalid driver type read from flash, setting default driver\n");
#endif

    current_driver_ = DEFAULT_DRIVER();
    return current_driver_;
#endif  // !(CONFIG_OGXM_FIXED_DRIVER && !CONFIG_OGXM_FIXED_DRIVER_ALLOW_COMBOS)
}

HostInputSource UserSettings::get_input_source()
{
    if (!input_source_loaded_)
    {
        uint8_t stored = 0;
        if (nvs_tool_.read(INPUT_SOURCE_KEY(), &stored, sizeof(uint8_t)) && stored <= static_cast<uint8_t>(HostInputSource::N64_GPIO))
        {
            current_input_source_ = static_cast<HostInputSource>(stored);
        }
        input_source_loaded_ = true;
    }
    return current_input_source_;
}

void UserSettings::store_input_source(HostInputSource source)
{
    uint8_t v = static_cast<uint8_t>(source);
    nvs_tool_.write(INPUT_SOURCE_KEY(), &v, sizeof(uint8_t));
    current_input_source_ = source;
    input_source_loaded_ = true;
}

static constexpr unsigned INPUT_SOURCE_CHECK_COUNT = 2500 / 600;  /* 2.5s hold to cycle input source */

bool UserSettings::check_for_input_source_change(Gamepad& gamepad)
{
    /* Custom fix: Start + Back alone, triggers released, from gamepad 0 or, with a GPIO source,
     * from the USB controller too; released before the next step (UserSettings/InputSourceCombo.h,
     * MegaCadeDev/OGX-Mini-2026#108). Peeks: the combo check no longer takes an input from the queue. */
    static input_source_combo::Hold s_hold;
    const Gamepad::PadIn gp = gamepad.peek_latest_pad_in();
    bool held = input_source_combo::matches(gp.buttons, gp.dpad, gp.trigger_l, gp.trigger_r);
    bool from_usb = false;
    if (!held && get_input_source() != HostInputSource::USB)
        held = from_usb = input_source_combo::usb_held();
    if (!s_hold.update(held, INPUT_SOURCE_CHECK_COUNT))
    {
        return false;
    }
    DeviceDriverType dr = get_current_driver();
    HostInputSource cur = get_input_source();
    HostInputSource next = HostInputSource::USB;
    if (from_usb)
    {
        /* Custom fix: the USB controller asked while a GPIO port has the input: back to USB. */
        next = HostInputSource::USB;
    }
    else if (dr == DeviceDriverType::PS1PS2)
    {
        next = (cur == HostInputSource::USB) ? HostInputSource::PSX_GPIO : HostInputSource::USB;
    }
    else if (dr == DeviceDriverType::GAMECUBE)
    {
        next = (cur == HostInputSource::USB) ? HostInputSource::GAMECUBE_GPIO : HostInputSource::USB;
    }
    else if (dr == DeviceDriverType::DREAMCAST)
    {
        next = (cur == HostInputSource::USB) ? HostInputSource::DREAMCAST_GPIO : HostInputSource::USB;
    }
    else
    {
        /* Any other output (Switch, DInput, Xbox, etc.): cycle USB -> PSX_GPIO -> GAMECUBE_GPIO -> DREAMCAST_GPIO -> N64_GPIO -> USB */
        if (cur == HostInputSource::USB)
            next = HostInputSource::PSX_GPIO;
        else if (cur == HostInputSource::PSX_GPIO)
            next = HostInputSource::GAMECUBE_GPIO;
        else if (cur == HostInputSource::GAMECUBE_GPIO)
            next = HostInputSource::DREAMCAST_GPIO;
        else if (cur == HostInputSource::DREAMCAST_GPIO)
            next = HostInputSource::N64_GPIO;
        else if (cur == HostInputSource::N64_GPIO)
            next = HostInputSource::USB;
        else
            next = HostInputSource::USB;
    }
    store_input_source(next);
    OGXM_LOG("Input source changed to " + std::to_string(static_cast<uint8_t>(next)) + "\n");
    return true;
}

void UserSettings::write_datetime()
{
    nvs_tool_.write(DATETIME_KEY(), DATETIME_TAG.c_str(), DATETIME_TAG.size() + 1);
}

bool UserSettings::verify_datetime()
{
    char read_dt_tag[sizeof(BUILD_DATETIME)] = {0};  // the tag DATETIME_TAG holds, plus its NUL

    if (!nvs_tool_.read(DATETIME_KEY(), read_dt_tag, sizeof(read_dt_tag)) ||
        (std::strcmp(read_dt_tag, DATETIME_TAG.c_str()) != 0))
    {
        return false;
    }
    return true;
}

//Checks for first boot and initializes user profiles, call before tusb is inited.
void UserSettings::initialize_flash()
{
    OGXM_LOG("Initializing flash\n");

    uint8_t read_init_flag = 0;
    nvs_tool_.read(INIT_FLAG_KEY(), &read_init_flag, sizeof(uint8_t));

    if (read_init_flag == FLASH_INIT_FLAG)
    {
        OGXM_LOG("Flash already initialized: %i\n", read_init_flag);
        load_dongle_settings();
        load_kbm_settings();
        load_led_colors();
        return;
    }

    OGXM_LOG("Flash not initialized, erasing\n");
    nvs_tool_.erase_all();

    OGXM_LOG("Writing default driver\n");

    uint8_t device_mode_buffer = static_cast<uint8_t>(DEFAULT_DRIVER());
    nvs_tool_.write(DRIVER_TYPE_KEY(), &device_mode_buffer, sizeof(uint8_t));

    uint8_t input_source_buffer = static_cast<uint8_t>(HostInputSource::USB);
    nvs_tool_.write(INPUT_SOURCE_KEY(), &input_source_buffer, sizeof(uint8_t));

    OGXM_LOG("Writing default profile ids\n");

    for (uint8_t i = 0; i < MAX_GAMEPADS; i++)
    {
        uint8_t profile_id = i + 1;
        nvs_tool_.write(ACTIVE_PROFILE_KEY(i), &profile_id, sizeof(uint8_t));
    }

    OGXM_LOG("Writing default profiles\n");

    {
        UserProfile profile;
        OGXM_LOG("Profile size: %i\n", sizeof(UserProfile));

        for (uint8_t i = 0; i < MAX_PROFILES; i++)
        {
            profile.id = i + 1;
            nvs_tool_.write(PROFILE_KEY(profile.id), &profile, sizeof(UserProfile));
            OGXM_LOG("Profile " + std::to_string(profile.id) + " written\n");
        }
    }

    OGXM_LOG("Writing init flag\n");    

    uint8_t init_flag_buffer = FLASH_INIT_FLAG;
    nvs_tool_.write(INIT_FLAG_KEY(), &init_flag_buffer, sizeof(uint8_t));

    OGXM_LOG("Flash initialized\n");
    load_dongle_settings();
    load_kbm_settings();
    load_led_colors();
}

/* Custom: dongle options from flash; build-time defaults when missing or of another version. */
void UserSettings::load_dongle_settings()
{
    dongle_settings::Settings settings = dongle_settings::defaults();
    uint8_t stored[sizeof(dongle_settings::Settings)]{};
    const bool found = nvs_tool_.read(DONGLE_SETTINGS_KEY, stored, sizeof(stored)) &&
                       dongle_settings::decode(stored, sizeof(stored), settings);
    dongle_settings::set(settings);
    /* Custom: for the diagnostics report: whether they were found, and the table's state. */
    const NVSTool::Scan scan = nvs_tool_.scan();
    diag::settings_state(found, scan.used, scan.first_free, scan.used_after_free);
    if (nvs_tool_.recovered_at_boot()) {
        diag::event(board_api::ms_since_boot(), "settings: a rewrite cut by a reset finished from the journal");
    }
}

/* Custom: stop the search for new controllers until a pad goes away (Bluepad32/ScanPolicy.h); one
 * rumble pulse confirms it (longer than the Bluetooth feedback tick). */
void UserSettings::stop_search(Gamepad& gamepad)
{
    OGXM_LOG("Stop searching for new controllers\n");
#if defined(CONFIG_EN_BLUETOOTH)
    bluepad32::request_stop_search();  // its rumble goes to the pads on the Bluetooth core
#endif
    (void)gamepad;
}

/* Custom: diagnostics session summary, written with the mode change (Diagnostics/Diagnostics.h). */
static const std::string DIAG_SESSION_KEY = "diag_last";

/* Session summaries (Diagnostics/Diagnostics.h). A mode change keeps the new session in RAM and
 * writes only the one it replaces, if that one was not stored yet; the last controller going
 * away (turned off, the disconnect combo) writes the current one, so it survives unplugging the
 * adapter. One flash entry; Web App and short, controller-less sessions are never kept. */
void UserSettings::keep_diag_session()
{
    diag::session_freeze(board_api::ms_since_boot());
    uint8_t blob[diag::kSessionBytes]{};
    if (diag::take_replaced_session(blob, sizeof(blob)))
        nvs_tool_.write(DIAG_SESSION_KEY, blob, sizeof(blob));
}

void UserSettings::store_diag_session_and_reboot()
{
    uint8_t blob[diag::kSessionBytes]{};
    if (diag::session_capture(blob, sizeof(blob), board_api::ms_since_boot())) {
        nvs_tool_.write(DIAG_SESSION_KEY, blob, sizeof(blob));
        diag::mark_session_stored();
    }
    board_api::reboot();
}

void UserSettings::load_diag_session()
{
    uint8_t blob[diag::kSessionBytes]{};
    if (nvs_tool_.read(DIAG_SESSION_KEY, blob, sizeof(blob)))
        diag::set_stored_session(blob, sizeof(blob));

    /* A crash during the previous boot is stored once, so it is still in the report after a
     * power cycle; the same crash again (a crash loop) is not written again. */
    static const std::string DIAG_CRASH_KEY = "diag_crash";
    uint8_t crash[diag::kCrashBytes]{};
    uint8_t stored[diag::kCrashBytes]{};
    const bool have_stored = nvs_tool_.read(DIAG_CRASH_KEY, stored, sizeof(stored));
    const size_t n = diag::new_crash(crash, sizeof(crash));
    if (n) {
        diag::CrashInfo a{}, b{};
        std::memcpy(&a, crash, sizeof(a));
        std::memcpy(&b, stored, sizeof(b));
        a.uptime_ms = b.uptime_ms = 0;  // the same crash at another moment is the same crash
        if (!have_stored || std::memcmp(&a, &b, sizeof(a)) != 0)
            nvs_tool_.write(DIAG_CRASH_KEY, crash, sizeof(crash));
    } else if (have_stored) {
        diag::set_stored_crash(stored, sizeof(stored));
    }
}

/* Custom: mouse + keyboard mapping from flash; defaults when missing or of another version. */
void UserSettings::load_kbm_settings()
{
    kbm_settings::Settings settings = kbm_settings::defaults();
    uint8_t stored[sizeof(kbm_settings::Settings)]{};
    if (nvs_tool_.read(KBM_SETTINGS_KEY, stored, sizeof(stored)))
        kbm_settings::decode(stored, sizeof(stored), settings);
    kbm_settings::set(settings);
}

/* Custom: the web app's colour per output mode from flash; all defaults when missing. */
void UserSettings::load_led_colors()
{
    mode_indicator::ModeColors colors{};
    uint8_t stored[sizeof(mode_indicator::ModeColors)]{};
    if (nvs_tool_.read(LED_COLORS_KEY, stored, sizeof(stored)))
        mode_indicator::decode_colors(stored, sizeof(stored), colors);
    mode_indicator::set_custom_colors(colors);
}

/* Custom: stored and applied right away (lightbar and status LED), no reboot. */
void UserSettings::store_led_colors(const mode_indicator::ModeColors& colors)
{
    diag::event(board_api::ms_since_boot(), "mode colours saved");
    nvs_tool_.write(LED_COLORS_KEY, &colors, sizeof(colors));
    mode_indicator::set_custom_colors(colors);
}

/* Custom: stored and applied right away, no reboot (the mapping can be tuned while in use). */
void UserSettings::store_kbm_settings(const kbm_settings::Settings& settings)
{
    diag::event(board_api::ms_since_boot(), "mouse + keyboard mapping saved");
    nvs_tool_.write(KBM_SETTINGS_KEY, &settings, sizeof(settings));
    kbm_settings::set(settings);
}

bool UserSettings::store_dongle_settings(const dongle_settings::Settings& settings)
{
    diag::event(board_api::ms_since_boot(), "adapter options saved");
    /* Custom: the mode combo list and the full search time alone apply right away, no restart. */
    if (dongle_settings::same_except_live(settings, dongle_settings::get()))
    {
        if (!nvs_tool_.write(DONGLE_SETTINGS_KEY, &settings, sizeof(settings)))
            diag::event(board_api::ms_since_boot(), "adapter options NOT saved (flash write failed)");
        dongle_settings::set(settings);
        return false;
    }
    board_api::usb::disconnect_all();
    if (!nvs_tool_.write(DONGLE_SETTINGS_KEY, &settings, sizeof(settings)))
        diag::event(board_api::ms_since_boot(), "adapter options NOT saved (flash write failed)");
    board_api::reboot();
    return true;
}