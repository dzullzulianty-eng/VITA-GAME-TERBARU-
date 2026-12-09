#include "vitabru/firmware/pup.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace vitabru::firmware;

namespace {
struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
#define CHECK(condition) do { if (!(condition)) throw Failure(std::string("failed: ") + #condition + " at line " + std::to_string(__LINE__)); } while (false)

void put16(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint16_t value) {
    for (unsigned i = 0U; i < 2U; ++i)
        bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
}
void put32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0U; i < 4U; ++i)
        bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
}
void put64(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint64_t value) {
    for (unsigned i = 0U; i < 8U; ++i)
        bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
}

std::vector<std::uint8_t> make_pup(
    const std::vector<std::uint8_t>& partition_ids,
    const std::vector<std::uint64_t>& part_index_overrides = {}) {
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

    std::map<std::uint8_t, std::uint64_t> part_counts;
    for (const auto id : partition_ids) ++part_counts[id];
    std::map<std::uint8_t, std::uint64_t> part_indices;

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
        bytes[payload + 8U] = 0x40U; // Vita platform
        bytes[payload + 9U] = 0U;    // key revision
        put16(bytes, payload + 10U, 3U); // SceType::SPKG
        put32(bytes, payload + 12U, 0x80U); // SCE metadata offset
        put64(bytes, payload + 16U, 0x1000U); // SCE header length
        put64(bytes, payload + 24U, payload_size - 0x1000U);

        const std::size_t spkg = payload + 0x1000U;
        put32(bytes, spkg + 4U, partition_ids[i]);
        put32(bytes, spkg + 8U, 1U);
        put64(bytes, spkg + 16U, 0x03740000U);
        put64(bytes, spkg + 24U, part_counts[partition_ids[i]] * 0x1000U);
        put64(bytes, spkg + 32U, 0x1000U);
        put64(bytes, spkg + 80U, 0x1080U);
        put64(bytes, spkg + 88U, 0x80U);
        const std::uint64_t default_part_index = part_indices[partition_ids[i]]++;
        const std::uint64_t part_index = part_index_overrides.empty()
            ? default_part_index : part_index_overrides.at(i);
        put64(bytes, spkg + 96U, part_index);
        put64(bytes, spkg + 104U, part_counts[partition_ids[i]]);
    }
    return bytes;
}

std::vector<std::uint8_t> make_fat_image() {
    std::vector<std::uint8_t> image(4096U, 0U);
    image[0] = 0xEBU; image[1] = 0x3CU; image[2] = 0x90U;
    put16(image, 11U, 512U);
    image[13U] = 1U;
    put16(image, 14U, 1U);
    image[16U] = 2U;
    put16(image, 17U, 512U);
    put16(image, 19U, 8U);
    image[510U] = 0x55U; image[511U] = 0xAAU;
    return image;
}

std::vector<std::uint8_t> make_exfat_image() {
    std::vector<std::uint8_t> image(4096U, 0U);
    image[0] = 0xEBU; image[1] = 0x76U; image[2] = 0x90U;
    const std::array<std::uint8_t, 8U> oem{{'E','X','F','A','T',' ',' ',' '}};
    std::copy(oem.begin(), oem.end(), image.begin() + 3);
    put32(image, 92U, 128U);
    put32(image, 96U, 2U);
    image[108U] = 9U;
    image[109U] = 3U;
    image[110U] = 1U;
    image[510U] = 0x55U; image[511U] = 0xAAU;
    return image;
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
std::vector<std::uint8_t> read_bytes(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) throw Failure("could not read test file");
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(input),
                                     std::istreambuf_iterator<char>());
}

class MultipartMarkerDecoder final : public ISceSpkgDecoder {
public:
    bool decode_partition_chunk(const std::filesystem::path&,
                                const PupPartition& partition,
                                std::ostream& plaintext,
                                std::string&) const override {
        auto image = make_fat_image();
        image[512U] = partition.spkg.part_index == 0U ? 0x11U : 0x22U;
        plaintext.write(reinterpret_cast<const char*>(image.data()),
                        static_cast<std::streamsize>(image.size()));
        return plaintext.good();
    }
};

class FakeDecoder final : public ISceSpkgDecoder {
public:
    bool fail{false};
    std::uint8_t fail_type{0xFFU};
    std::uint8_t invalid_type{0xFFU};

    bool decode_partition_chunk(const std::filesystem::path&,
                                const PupPartition& partition,
                                std::ostream& plaintext,
                                std::string& error_message) const override {
        if (fail || partition.type_id == fail_type) {
            error_message = "synthetic decoder failure";
            return false;
        }
        const auto bytes = partition.type_id == 0x18U ? make_exfat_image() : make_fat_image();
        const auto output_bytes = partition.type_id == invalid_type
            ? std::vector<std::uint8_t>(4096U, 0U) : bytes;
        plaintext.write(reinterpret_cast<const char*>(output_bytes.data()),
                        static_cast<std::streamsize>(output_bytes.size()));
        return plaintext.good();
    }
};

void test_detects_main_firmware_from_validated_spkg_entries() {
    TempDirectory temp;
    const auto path = temp.path / "PSP2UPDAT.PUP";
    write_bytes(path, make_pup({0x01U, 0x0AU, 0x09U}));
    const auto result = PupPackageInspector{}.inspect(path);
    CHECK(result);
    CHECK(result.kind == PupPackageKind::MainFirmware);
    CHECK(result.partitions.size() == 3U);
    CHECK(result.partitions[0].name == "os0");
    CHECK(result.partitions[1].name == "vs0");
    CHECK(result.partitions[1].sce_type == 3U);
    CHECK(result.partitions[1].spkg.package_type == 0x0AU);
    CHECK(result.partitions[1].spkg.part_count == 1U);
    CHECK(result.firmware_version == 0x03740000U);
    CHECK(result.build_number == 1234U);
}

void test_detects_preinstalled_and_font_from_spkg_type() {
    TempDirectory temp;
    const auto preinst_path = temp.path / "PSP2UPDAT.PUP";
    write_bytes(preinst_path, make_pup({0x18U}));
    const auto preinst = PupPackageInspector{}.inspect(preinst_path);
    CHECK(preinst && preinst.kind == PupPackageKind::PreinstalledPackage);
    CHECK(preinst.partitions[0].name == "pd0");

    const auto font_path = temp.path / "same-name" / "PSP2UPDAT.PUP";
    write_bytes(font_path, make_pup({0x17U}));
    const auto font = PupPackageInspector{}.inspect(font_path);
    CHECK(font && font.kind == PupPackageKind::FontPackage);
    CHECK(font.partitions[0].name == "sa0");
}

void test_combined_package_is_not_mislabelled_as_one_slot() {
    TempDirectory temp;
    const auto path = temp.path / "combined.pup";
    write_bytes(path, make_pup({0x01U, 0x17U, 0x18U}));
    const auto result = PupPackageInspector{}.inspect(path);
    CHECK(result && result.kind == PupPackageKind::CombinedFirmware);
}

void test_rejects_invalid_magic_table_and_entry_range() {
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

    auto bad_range = make_pup({0x01U});
    put64(bad_range, 0x80U + 8U, 0xFFFFFFFFFFFFFFF0ULL);
    const auto range_path = temp.path / "bad-range.pup";
    write_bytes(range_path, bad_range);
    CHECK(PupPackageInspector{}.inspect(range_path).error == PupError::InvalidEntryRange);
}

void test_rejects_invalid_sce_and_spkg_metadata() {
    TempDirectory temp;
    const std::size_t payload = 0x80U + 0x20U;

    auto bad_package_type = make_pup({0x01U});
    put32(bad_package_type, payload + 0x1000U + 4U, 0x20U);
    const auto spkg_path = temp.path / "bad-spkg.pup";
    write_bytes(spkg_path, bad_package_type);
    CHECK(PupPackageInspector{}.inspect(spkg_path).error == PupError::InvalidSpkgHeader);

    auto bad_header_length = make_pup({0x01U});
    put64(bad_header_length, payload + 16U, 0xFFFFU);
    const auto header_path = temp.path / "bad-header.pup";
    write_bytes(header_path, bad_header_length);
    CHECK(PupPackageInspector{}.inspect(header_path).error == PupError::InvalidSceHeaderLength);
}

void test_import_stores_same_named_files_in_distinct_slots() {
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

void test_import_slot_mismatch_does_not_write() {
    TempDirectory temp;
    const auto source = temp.path / "same-name" / "PSP2UPDAT.PUP";
    write_bytes(source, make_pup({0x17U}));
    FirmwarePackageStore store(temp.path / "firmware");
    const auto result = store.import_file(source, PupPackageKind::MainFirmware);
    CHECK(!result);
    CHECK(result.error == PupError::PackageKindMismatch);
    CHECK(!std::filesystem::exists(store.path_for(PupPackageKind::MainFirmware)));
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
    const auto saved = PupPackageInspector{}.inspect(store.path_for(PupPackageKind::FontPackage));
    CHECK(saved && saved.partitions.size() == 2U);
}

void test_installs_multipart_partitions_in_declared_index_order() {
    TempDirectory temp;
    const auto pup = temp.path / "multipart.pup";
    // The PUP table order is intentionally reversed relative to SPKG order.
    write_bytes(pup, make_pup({0x17U, 0x17U}, {1U, 0U}));
    MultipartMarkerDecoder decoder;
    const auto destination = temp.path / "multipart-images";
    const auto installed = PupFirmwareInstaller{}.install(pup, destination, decoder);
    CHECK(installed);
    const auto image = read_bytes(destination / "sa0.img");
    CHECK(image.size() == 8192U);
    CHECK(image[512U] == 0x11U);
    CHECK(image[4096U + 512U] == 0x22U);
}

void test_rejects_incomplete_or_duplicate_multipart_sequence() {
    TempDirectory temp;
    const auto pup = temp.path / "bad-multipart.pup";
    auto bytes = make_pup({0x17U, 0x17U});
    const std::size_t second_spkg = 0x80U + 2U * 0x20U + 0x1100U + 0x1000U;
    put64(bytes, second_spkg + 96U, 0U);
    write_bytes(pup, bytes);

    const auto destination = temp.path / "existing-images";
    std::filesystem::create_directories(destination);
    write_bytes(destination / "old.marker", {0xA5U});
    FakeDecoder decoder;
    const auto result = PupFirmwareInstaller{}.install(pup, destination, decoder);
    CHECK(!result);
    CHECK(result.error == PupError::SpkgPartSequenceInvalid);
    CHECK(std::filesystem::exists(destination / "old.marker"));
}

void test_rejects_final_decompressed_size_mismatch() {
    TempDirectory temp;
    const auto pup = temp.path / "bad-final-size.pup";
    auto bytes = make_pup({0x17U});
    const std::size_t spkg = 0x80U + 0x20U + 0x1000U;
    put64(bytes, spkg + 24U, 0x1001U);
    write_bytes(pup, bytes);

    FakeDecoder decoder;
    const auto result = PupFirmwareInstaller{}.install(pup, temp.path / "images", decoder);
    CHECK(!result);
    CHECK(result.error == PupError::SpkgFinalSizeMismatch);
}


void test_inspector_records_all_raw_entries_and_rejects_overlaps() {
    TempDirectory temp;
    const auto path = temp.path / "multi-entry.pup";
    write_bytes(path, make_pup({0x17U, 0x18U}));
    const auto inspection = PupPackageInspector{}.inspect(path);
    CHECK(inspection);
    CHECK(inspection.entries.size() == 2U);
    CHECK(inspection.entries[0].table_index == 0U);
    CHECK(inspection.entries[0].entry_id == 0x3000U);
    CHECK(inspection.entries[1].table_index == 1U);
    CHECK(inspection.entries[1].entry_id == 0x3001U);

    auto overlapping = make_pup({0x17U, 0x18U});
    const std::uint64_t first_entry_offset = 0x80U + 2U * 0x20U;
    put64(overlapping, 0x80U + 0x20U + 8U, first_entry_offset);
    const auto overlapping_path = temp.path / "overlapping.pup";
    write_bytes(overlapping_path, overlapping);
    const auto bad = PupPackageInspector{}.inspect(overlapping_path);
    CHECK(!bad);
    CHECK(bad.error == PupError::OverlappingEntryRanges);
}

void test_exports_raw_pup_entries_with_generated_names_and_manifest() {
    TempDirectory temp;
    const auto path = temp.path / "firmware.pup";
    const auto source = make_pup({0x17U, 0x18U});
    write_bytes(path, source);
    const auto inspection = PupPackageInspector{}.inspect(path);
    CHECK(inspection);
    PupEntryExtractor extractor;
    const auto destination = temp.path / "raw-entries";
    const auto result = extractor.extract(path, destination);
    CHECK(result);
    CHECK(result.extracted_entries.size() == 2U);
    CHECK(result.extracted_entries[0].file_path.filename() ==
          "entry_0000_id_0000000000003000.bin");
    CHECK(result.extracted_entries[1].file_path.filename() ==
          "entry_0001_id_0000000000003001.bin");
    for (std::size_t i = 0U; i < inspection.entries.size(); ++i) {
        const auto& entry = inspection.entries[i];
        const std::vector<std::uint8_t> expected(
            source.begin() + static_cast<std::ptrdiff_t>(entry.offset),
            source.begin() + static_cast<std::ptrdiff_t>(entry.offset + entry.size));
        CHECK(read_bytes(result.extracted_entries[i].file_path) == expected);
        CHECK(std::filesystem::file_size(result.extracted_entries[i].file_path) == entry.size);
    }
    const auto manifest = read_bytes(destination / "pup_entries_manifest.txt");
    const std::string manifest_text(manifest.begin(), manifest.end());
    CHECK(manifest_text.find("CRC32") != std::string::npos);
    CHECK(manifest_text.find("not cryptographic authentication") != std::string::npos);
}

void test_entry_export_limits_and_source_destination_conflicts_preserve_data() {
    TempDirectory temp;
    const auto path = temp.path / "firmware.pup";
    write_bytes(path, make_pup({0x17U}));
    const auto destination = temp.path / "existing-export";
    std::filesystem::create_directories(destination);
    write_bytes(destination / "old.marker", {0xA5U});

    PupEntryExtractConfig config{};
    config.maximum_entry_size = 1024U;
    PupEntryExtractor limited(config);
    const auto too_large = limited.extract(path, destination);
    CHECK(!too_large);
    CHECK(too_large.error == PupError::EntryExtractionTooLarge);
    CHECK(std::filesystem::exists(destination / "old.marker"));

    const auto conflict = PupEntryExtractor{}.extract(path, temp.path);
    CHECK(!conflict);
    CHECK(conflict.error == PupError::EntryDestinationConflict);
    CHECK(std::filesystem::exists(path));
}

void test_installs_validated_main_images_transactionally() {
    TempDirectory temp;
    const auto pup = temp.path / "main" / "PSP2UPDAT.PUP";
    write_bytes(pup, make_pup({0x01U, 0x0AU, 0x09U}));
    FakeDecoder decoder;
    const auto destination = temp.path / "vita-fs" / "firmware-images";
    const auto installed = PupFirmwareInstaller{}.install(pup, destination, decoder);
    CHECK(installed);
    CHECK(installed.kind == PupPackageKind::MainFirmware);
    CHECK(installed.installed_images.size() == 2U);
    CHECK(std::filesystem::exists(destination / "os0.img"));
    CHECK(std::filesystem::exists(destination / "vs0.img"));
    CHECK(read_bytes(destination / "os0.img") == make_fat_image());
    CHECK(std::filesystem::exists(destination / "firmware_manifest.txt"));
    CHECK(installed.skipped_components.size() == 1U);
}

void test_installs_preinstalled_exfat_and_font_fat_images() {
    TempDirectory temp;
    const auto preinst = temp.path / "preinst.pup";
    const auto font = temp.path / "font.pup";
    write_bytes(preinst, make_pup({0x18U}));
    write_bytes(font, make_pup({0x17U}));
    FakeDecoder decoder;

    const auto preinstalled = PupFirmwareInstaller{}.install(preinst, temp.path / "pd0", decoder);
    CHECK(preinstalled);
    CHECK(preinstalled.installed_images.size() == 1U);
    CHECK(read_bytes(temp.path / "pd0" / "pd0.img") == make_exfat_image());

    const auto fonts = PupFirmwareInstaller{}.install(font, temp.path / "sa0", decoder);
    CHECK(fonts);
    CHECK(std::filesystem::exists(temp.path / "sa0" / "sa0.img"));
}

void test_decoder_or_image_failure_keeps_previous_install_untouched() {
    TempDirectory temp;
    const auto pup = temp.path / "font.pup";
    write_bytes(pup, make_pup({0x17U}));
    const auto destination = temp.path / "installed";
    std::filesystem::create_directories(destination);
    write_bytes(destination / "old.marker", {1U, 2U, 3U});

    FakeDecoder decoder;
    decoder.fail = true;
    const auto failed = PupFirmwareInstaller{}.install(pup, destination, decoder);
    CHECK(!failed);
    CHECK(failed.error == PupError::DecodeFailure);
    CHECK(std::filesystem::exists(destination / "old.marker"));

    decoder.fail = false;
    decoder.invalid_type = 0x17U;
    const auto invalid = PupFirmwareInstaller{}.install(pup, destination, decoder);
    CHECK(!invalid);
    CHECK(invalid.error == PupError::PartitionImageInvalid);
    CHECK(std::filesystem::exists(destination / "old.marker"));
}

void test_image_size_limit_is_enforced() {
    TempDirectory temp;
    const auto pup = temp.path / "font.pup";
    write_bytes(pup, make_pup({0x17U}));
    FakeDecoder decoder;
    FirmwareInstallConfig config{};
    config.maximum_partition_size = 1024U;
    const auto result = PupFirmwareInstaller(config).install(pup, temp.path / "images", decoder);
    CHECK(!result);
    CHECK(result.error == PupError::PartitionImageTooLarge);
}
} // namespace

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"validated SCEUF/SPKG main firmware", test_detects_main_firmware_from_validated_spkg_entries},
        {"pre-installed and font partition identification", test_detects_preinstalled_and_font_from_spkg_type},
        {"combined package detection", test_combined_package_is_not_mislabelled_as_one_slot},
        {"PUP table and entry-range validation", test_rejects_invalid_magic_table_and_entry_range},
        {"SCE/SPKG metadata validation", test_rejects_invalid_sce_and_spkg_metadata},
        {"raw PUP entry inventory and overlap rejection", test_inspector_records_all_raw_entries_and_rejects_overlaps},
        {"transactional raw PUP entry export", test_exports_raw_pup_entries_with_generated_names_and_manifest},
        {"raw PUP export limits and destination safety", test_entry_export_limits_and_source_destination_conflicts_preserve_data},
        {"separate canonical PUP slots", test_import_stores_same_named_files_in_distinct_slots},
        {"import category mismatch", test_import_slot_mismatch_does_not_write},
        {"safe PUP replacement", test_reimport_replaces_only_matching_category},
        {"multipart image segments follow declared SPKG part index", test_installs_multipart_partitions_in_declared_index_order},
        {"duplicate/incomplete multipart sequence rejection", test_rejects_incomplete_or_duplicate_multipart_sequence},
        {"SPKG final decompressed-size reconciliation", test_rejects_final_decompressed_size_mismatch},
        {"main partition image install", test_installs_validated_main_images_transactionally},
        {"pd0 exFAT and sa0 FAT install", test_installs_preinstalled_exfat_and_font_fat_images},
        {"decoder/image rollback safety", test_decoder_or_image_failure_keeps_previous_install_untouched},
        {"partition output bounds", test_image_size_limit_is_enforced}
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
    std::cout << passed << " firmware tests passed\n";
    return 0;
}
