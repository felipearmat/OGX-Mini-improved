// NVSTool on RP2350 builds that support A2 silicon (NVS_TOP_RESERVED_SECTORS = 1): the settings
// sit under BTstack's bank, which pico_btstack keeps one sector below the top of the flash (the
// RP2350-E10 absolute UF2 block lands in the last sector). Until 2026-12 the settings stayed at the
// top and their second sector was the bank's first: pairings and settings overwrote each other.
// Covered: the first boot moves the old settings (and only plausible keys from the shared sector),
// a pending old journal is applied, and nothing NVSTool does touches the bank or the top sector.
#include <cstring>
#include <string>

#include "UserSettings/NVSTool.h"
#include "test.h"

namespace {

constexpr uint32_t S = FLASH_SECTOR_SIZE;
constexpr uint32_t kTop = PICO_FLASH_SIZE_BYTES - S;            // reserved (E10 block)
constexpr uint32_t kBank = PICO_FLASH_SIZE_BYTES - 3 * S;       // pico_btstack's bank, 2 sectors
constexpr uint32_t kOldStart = PICO_FLASH_SIZE_BYTES - 4 * S;   // old settings: kOldStart, kBank
constexpr uint32_t kOldJournal = kOldStart - 2 * S;
constexpr uint32_t kEntry = 256;

uint8_t* mem() { return mock_flash::memory(); }

void put_entry(uint32_t at, const char* key, uint32_t value) {
    std::memset(mem() + at, 0, 16);
    std::memset(mem() + at + 16, 0xFF, kEntry - 16);
    std::strncpy(reinterpret_cast<char*>(mem() + at), key, 15);
    std::memcpy(mem() + at + 16, &value, sizeof(value));
}

void put_header(uint32_t at) {  // an empty entry: the "INVALID" key, the value erased
    std::memset(mem() + at, 0, 16);
    std::memcpy(mem() + at, "INVALID", 7);
    std::memset(mem() + at + 16, 0xFF, kEntry - 16);
}

uint32_t crc32(const uint8_t* d, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= d[i];
        for (int b = 0; b < 8; ++b) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

uint8_t pattern(uint32_t i) { return static_cast<uint8_t>(i * 13 + 5); }

// What a Pico 2 W running v1.6.2 or older has at the top of its flash.
void old_layout() {
    std::memset(mem(), 0xFF, PICO_FLASH_SIZE_BYTES);
    for (uint32_t i = 0; i < 2 * S; ++i) mem()[kBank + i] = pattern(i);  // BTstack's records
    std::memset(mem() + kTop, 0xFF, S);
    std::memset(mem() + kTop + S - 256, 0xEF, 256);                      // the E10 block
    put_header(kOldStart);
    for (int i = 1; i < 16; ++i)
        put_entry(kOldStart + i * kEntry, ("key_" + std::to_string(i)).c_str(), 0xA000u + i);
    // Settings entries that ended up between BTstack's records in the shared sector.
    std::memcpy(mem() + kBank, "BTstack\x01SMER", 12);
    std::memcpy(mem() + kBank + 2 * kEntry, "BP3\x03", 4);
    put_entry(kBank + 3 * kEntry, "diag_crash", 0xC0C0);
    put_entry(kBank + 4 * kEntry, "dongle_cfg", 0x0A09);
    put_entry(kBank + 5 * kEntry, "key_2", 0xDEAD);  // a later copy of a key: find() never saw it
    std::memset(mem() + kOldJournal + S, 0, 256);    // the old journal header, cleared
}

uint32_t read_u32(NVSTool& nvs, const std::string& key, bool& found) {
    uint32_t v = 0;
    found = nvs.read(key, &v, sizeof(v));
    return v;
}

}  // namespace

TEST(layout_leaves_the_bank_and_the_top_sector_alone) {
    CHECK_EQ(NVSTool::BANK_OFFSET, kBank);
    CHECK_EQ(NVSTool::SETTINGS_OFFSET, kOldStart - S);
    CHECK(NVSTool::SETTINGS_OFFSET + NVSTool::USED_SECTORS * S <= kBank);
}

TEST(the_first_boot_moves_the_old_settings_under_the_bank) {
    old_layout();
    std::array<uint8_t, 3 * S> before;
    std::memcpy(before.data(), mem() + kBank, before.size());
    NVSTool& nvs = NVSTool::get_instance();  // the first use: migrates, then nothing to format
    CHECK(nvs.migrated_at_boot());
    bool found = false;
    for (int i = 1; i < 16; ++i) {
        CHECK_EQ(read_u32(nvs, "key_" + std::to_string(i), found), 0xA000u + i);
        CHECK(found);
    }
    CHECK_EQ(read_u32(nvs, "dongle_cfg", found), 0x0A09u);
    CHECK(found);
    CHECK_EQ(read_u32(nvs, "diag_crash", found), 0xC0C0u);
    CHECK(found);
    CHECK_EQ(read_u32(nvs, "key_2", found), 0xA002u);  // the copy find() used before
    CHECK_EQ(nvs.scan().used, 17u);                     // BTstack's records were not taken
    CHECK(std::memcmp(before.data(), mem() + kBank, before.size()) == 0);

    // Writing until the table is full stays under the bank.
    for (uint32_t i = 0; i < NVSTool::MAX_ENTRIES + 3; ++i) {
        const uint32_t v = i;
        nvs.write("fill_" + std::to_string(i), &v, sizeof(v));
    }
    nvs.erase_all();
    CHECK(std::memcmp(before.data(), mem() + kBank, before.size()) == 0);
    CHECK(!nvs.migrate_from_top());  // formatted at the new place: nothing to move
    CHECK_EQ(mock_flash::stats().ops_with_irqs_enabled, 0);
}

TEST(a_rewrite_the_old_firmware_left_in_its_journal_is_applied) {
    NVSTool& nvs = NVSTool::get_instance();
    old_layout();
    // The old firmware had journaled a new first sector (key_3 = 0x3333) when a reset came.
    std::memcpy(mem() + kOldJournal, mem() + kOldStart, S);
    put_entry(kOldJournal + 3 * kEntry, "key_3", 0x3333);
    struct { uint32_t magic, target, crc, check; } h{0x4A53564Eu, kOldStart, crc32(mem() + kOldJournal, S), 0};
    h.check = ~(h.magic ^ h.target ^ h.crc);
    std::memset(mem() + kOldJournal + S, 0xFF, S);
    std::memcpy(mem() + kOldJournal + S, &h, sizeof(h));
    CHECK(nvs.migrate_from_top());
    bool found = false;
    CHECK_EQ(read_u32(nvs, "key_3", found), 0x3333u);
    CHECK_EQ(read_u32(nvs, "key_4", found), 0xA004u);
    CHECK(!nvs.recover());  // the new journal (under the new settings) holds nothing
    CHECK_EQ(read_u32(nvs, "key_3", found), 0x3333u);
}

TEST(a_blank_flash_is_formatted_not_migrated) {
    NVSTool& nvs = NVSTool::get_instance();
    std::memset(mem(), 0xFF, PICO_FLASH_SIZE_BYTES);
    CHECK(!nvs.migrate_from_top());  // no old header
}

TEST_MAIN()
