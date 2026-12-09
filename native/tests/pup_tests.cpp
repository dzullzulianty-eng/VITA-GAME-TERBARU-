#include "vitabru/firmware/pup.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace vitabru::firmware;

namespace {
struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
#define CHECK(condition) do { if (!(condition)) throw Failure(std::string("failed: ") + #condition + " at line " + std::to_string(__LINE__)); } while (false)

void put32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0U; i < 4U; ++i)
        bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
}
void put64(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint64_t value) {
    for (unsigned i = 0U; i < 8U; ++i)
        bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
}

std::vector<std::uint8_t> make_pup(const std::vector<std::uint8_t>& partition_ids) {
    constexpr std::size_t header_size = 0x80U;
    constexpr std::size_t record_size = 0x20U;
    constexpr std::size_t payload_size = 0x1100U;
    const std::size_t table_end = header_size + partition_ids.size() * record_size;
    std::vector<std::uint8_t> bytes(table_end + partition_ids.size() * payload_size, 0U);
    const std::array<std::uint8_t, 5U> magic{{'S','C','E','U','F'}};
    std::copy(magic.begin(), magic.end(), bytes.begin());
    put32(bytes, 0x08U, 1U);
    put32(bytes, 0x10U, 0x03740000U);
    put32(bytes, 0x14U, 1234U);
    put32(bytes, 0x18U, static_cast<std::uint32_t>(partition_ids.size()));

    for (std::size_t i = 0U; i < partition_ids.size(); ++i) {
        const std::size_t record = header_size + i * record_size;
        const std::uint64_t entry_offset = table_end + i * payload_size;
        put64(bytes, record, 0x3000U + i);
        put64(bytes, record + 8U, entry_offset);
        put64(bytes, record + 16U, payload_size);
        put64(bytes, record + 24U, 0U);

        const std::size_t payload = static_cast<std::size_t>(entry_offset);
        put32(bytes, payload, 0x00454353U);
        put32(bytes, payload + 4U, 3U);
        put32(bytes, payload + 8U, 0x00030040U);
        put64(bytes, payload + 16U, 0x1000U);
        put64(bytes, payload + 24U, payload_size - 0x1000U);
        bytes[payload + 0x1004U] = partition_ids[i];
    }
    return bytes;
}

struct TempDirectory {
    std::filesystem::path path;
    TempDirectory() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() / ("vitabru-pup-tests-" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }
    ~TempDirectory() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void write_bytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!output) throw Failure("could not write test fixture");
}

void test_detects_main_firmware_from_partitions() {
    TempDirectory temp;
    const auto path = temp.path / "PSP2UPDAT.PUP";
    write_bytes(path, make_pup({0x01U, 0x0AU, 0x09U}));
    const auto result = PupPackageInspector{}.inspect(path);
    CHECK(result);
    CHECK(result.kind == PupPackageKind::MainFirmware);
    CHECK(result.partitions.size() == 3U);
    CHECK(result.partitions[0].name == "os0");
    CHECK(result.partitions[1].name == "vs0");
    CHECK(result.firmware_version == 0x03740000U);
    CHECK(result.build_number == 1234U);
}

void test_detects_preinstalled_even_when_filename_is_generic() {
    TempDirectory temp;
    const auto path = temp.path / "PSP2UPDAT.PUP";
    write_bytes(path, make_pup({0x18U}));
    const auto result = PupPackageInspector{}.inspect(path);
    CHECK(result);
    CHECK(result.kind == PupPackageKind::PreinstalledPackage);
    CHECK(result.partitions[0].name == "pd0");
}

void test_detects_font_package_even_when_filename_is_generic() {
    TempDirectory temp;
    const auto path = temp.path / "PSP2UPDAT.PUP";
    write_bytes(path, make_pup({0x17U}));
    const auto result = PupPackageInspector{}.inspect(path);
    CHECK(result);
    CHECK(result.kind == PupPackageKind::FontPackage);
    CHECK(result.partitions[0].name == "sa0");
}

void test_combined_package_is_not_mislabelled_as_one_slot() {
    TempDirectory temp;
    const auto path = temp.path / "combined.pup";
    write_bytes(path, make_pup({0x01U, 0x17U, 0x18U}));
    const auto result = PupPackageInspector{}.inspect(path);
    CHECK(result);
    CHECK(result.kind == PupPackageKind::CombinedFirmware);
}

void test_rejects_invalid_magic_and_truncated_table() {
    TempDirectory temp;
    auto invalid = make_pup({0x01U});
    invalid[0] = 'X';
    const auto bad_magic = temp.path / "bad-magic.pup";
    write_bytes(bad_magic, invalid);
    CHECK(PupPackageInspector{}.inspect(bad_magic).error == PupError::InvalidMagic);

    auto truncated = make_pup({0x01U});
    put32(truncated, 0x18U, 0xFFFFFFFFU);
    const auto bad_table = temp.path / "bad-table.pup";
    write_bytes(bad_table, truncated);
    CHECK(PupPackageInspector{}.inspect(bad_table).error == PupError::InvalidEntryCount);
}

void test_rejects_invalid_entry_range_and_sce_metadata_offset() {
    TempDirectory temp;
    auto bad_range = make_pup({0x01U});
    put64(bad_range, 0x80U + 8U, 0xFFFFFFFFFFFFFFF0ULL);
    const auto range_path = temp.path / "bad-range.pup";
    write_bytes(range_path, bad_range);
    CHECK(PupPackageInspector{}.inspect(range_path).error == PupError::InvalidEntryRange);

    auto bad_metadata = make_pup({0x17U});
    const std::size_t payload = 0x80U + 0x20U;
    put64(bad_metadata, payload + 16U, 0xFFFFU);
    const auto metadata_path = temp.path / "bad-meta.pup";
    write_bytes(metadata_path, bad_metadata);
    CHECK(PupPackageInspector{}.inspect(metadata_path).error == PupError::InvalidSceHeaderLength);
}

void test_slot_mismatch_does_not_write_a_package() {
    TempDirectory temp;
    const auto source = temp.path / "same-name" / "PSP2UPDAT.PUP";
    write_bytes(source, make_pup({0x17U}));
    FirmwarePackageStore store(temp.path / "firmware");
    const auto result = store.import_file(source, PupPackageKind::MainFirmware);
    CHECK(!result);
    CHECK(result.error == PupError::PackageKindMismatch);
    CHECK(!std::filesystem::exists(store.path_for(PupPackageKind::MainFirmware)));
}

void test_three_same_named_files_are_stored_in_separate_slots() {
    TempDirectory temp;
    const auto root = temp.path / "downloads";
    const auto main_source = root / "main" / "PSP2UPDAT.PUP";
    const auto preinst_source = root / "preinst" / "PSP2UPDAT.PUP";
    const auto font_source = root / "font" / "PSP2UPDAT.PUP";
    write_bytes(main_source, make_pup({0x01U, 0x0AU}));
    write_bytes(preinst_source, make_pup({0x18U}));
    write_bytes(font_source, make_pup({0x17U}));

    FirmwarePackageStore store(temp.path / "installed-packages");
    const auto main = store.import_file(main_source);
    const auto preinst = store.import_file(preinst_source);
    const auto font = store.import_file(font_source);
    CHECK(main && preinst && font);
    CHECK(main.stored_path.filename() == "firmware_main.pup");
    CHECK(preinst.stored_path.filename() == "firmware_preinst.pup");
    CHECK(font.stored_path.filename() == "firmware_font.pup");
    CHECK(PupPackageInspector{}.inspect(main.stored_path).kind == PupPackageKind::MainFirmware);
    CHECK(PupPackageInspector{}.inspect(preinst.stored_path).kind == PupPackageKind::PreinstalledPackage);
    CHECK(PupPackageInspector{}.inspect(font.stored_path).kind == PupPackageKind::FontPackage);
}

void test_reimport_replaces_only_matching_category() {
    TempDirectory temp;
    const auto first = temp.path / "first" / "PSP2UPDAT.PUP";
    const auto second = temp.path / "second" / "PSP2UPDAT.PUP";
    write_bytes(first, make_pup({0x17U}));
    write_bytes(second, make_pup({0x17U, 0x17U}));
    FirmwarePackageStore store(temp.path / "packages");
    CHECK(store.import_file(first));
    CHECK(store.import_file(second));
    const auto saved = store.path_for(PupPackageKind::FontPackage);
    const auto checked = PupPackageInspector{}.inspect(saved);
    CHECK(checked);
    CHECK(checked.partitions.size() == 2U);
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"main firmware detection", test_detects_main_firmware_from_partitions},
        {"pre-installed detection", test_detects_preinstalled_even_when_filename_is_generic},
        {"font package detection", test_detects_font_package_even_when_filename_is_generic},
        {"combined firmware detection", test_combined_package_is_not_mislabelled_as_one_slot},
        {"invalid PUP rejection", test_rejects_invalid_magic_and_truncated_table},
        {"entry/header validation", test_rejects_invalid_entry_range_and_sce_metadata_offset},
        {"slot mismatch rejection", test_slot_mismatch_does_not_write_a_package},
        {"separate canonical firmware slots", test_three_same_named_files_are_stored_in_separate_slots},
        {"safe same-slot replacement", test_reimport_replaces_only_matching_category},
    };
    unsigned passed = 0U;
    for (const auto& [name, test] : tests) {
        try {
            test();
            ++passed;
            std::cout << "[PASS] " << name << '\n';
        } catch (const std::exception& exception) {
            std::cerr << "[FAIL] " << name << ": " << exception.what() << '\n';
            return 1;
        }
    }
    std::cout << passed << " PUP tests passed\n";
    return 0;
}
