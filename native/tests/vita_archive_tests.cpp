#include "vitabru/armv7/vita_archive.hpp"

#include <algorithm>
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

#include <zlib.h>

using namespace vitabru::armv7;

namespace {
struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
#define CHECK(x) do { if (!(x)) throw Failure(std::string("failed: ") + #x + " at line " + std::to_string(__LINE__)); } while (false)

void put16(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value);
    bytes[offset + 1U] = static_cast<std::uint8_t>(value >> 8U);
}
void put32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0U; i < 4U; ++i)
        bytes[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
}
void append16(std::vector<std::uint8_t>& bytes, std::uint16_t value) {
    const auto offset = bytes.size(); bytes.resize(offset + 2U); put16(bytes, offset, value);
}
void append32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    const auto offset = bytes.size(); bytes.resize(offset + 4U); put32(bytes, offset, value);
}

struct SfoField { std::string key; std::string value; };

std::vector<std::uint8_t> make_sfo(const std::string& title_id = "VBRU00013") {
    const std::vector<SfoField> fields{
        {"TITLE", "Archive Import Fixture"},
        {"TITLE_ID", title_id},
        {"CATEGORY", "gd"}
    };
    constexpr std::size_t header_size = 20U;
    constexpr std::size_t index_size = 16U;
    const std::size_t key_offset = header_size + fields.size() * index_size;
    std::vector<std::uint8_t> keys;
    std::vector<std::uint8_t> data;
    std::vector<std::uint16_t> key_offsets;
    std::vector<std::uint32_t> data_offsets;
    for (const auto& field : fields) {
        key_offsets.push_back(static_cast<std::uint16_t>(keys.size()));
        keys.insert(keys.end(), field.key.begin(), field.key.end());
        keys.push_back(0U);
        data_offsets.push_back(static_cast<std::uint32_t>(data.size()));
        data.insert(data.end(), field.value.begin(), field.value.end());
        data.push_back(0U);
        while ((data.size() % 4U) != 0U) data.push_back(0U);
    }
    const std::size_t data_offset = key_offset + keys.size();
    std::vector<std::uint8_t> bytes(data_offset + data.size(), 0U);
    bytes[0] = 0U; bytes[1] = 'P'; bytes[2] = 'S'; bytes[3] = 'F';
    put32(bytes, 4U, 0x00000101U);
    put32(bytes, 8U, static_cast<std::uint32_t>(key_offset));
    put32(bytes, 12U, static_cast<std::uint32_t>(data_offset));
    put32(bytes, 16U, static_cast<std::uint32_t>(fields.size()));
    for (std::size_t i = 0U; i < fields.size(); ++i) {
        const std::size_t record = header_size + i * index_size;
        put16(bytes, record, key_offsets[i]);
        put16(bytes, record + 2U, 0x0204U);
        put32(bytes, record + 4U, static_cast<std::uint32_t>(fields[i].value.size() + 1U));
        put32(bytes, record + 8U, static_cast<std::uint32_t>(fields[i].value.size() + 1U));
        put32(bytes, record + 12U, data_offsets[i]);
    }
    std::copy(keys.begin(), keys.end(), bytes.begin() + static_cast<std::ptrdiff_t>(key_offset));
    std::copy(data.begin(), data.end(), bytes.begin() + static_cast<std::ptrdiff_t>(data_offset));
    return bytes;
}

struct ArchiveItem {
    std::string name;
    std::vector<std::uint8_t> data;
    std::uint16_t method{8U};
    std::uint16_t flags{0x0800U};
    std::uint32_t external_attributes{0U};
    bool corrupt_crc{false};
};

std::vector<std::uint8_t> deflate_raw(const std::vector<std::uint8_t>& input) {
    z_stream stream{};
    if (deflateInit2(&stream, Z_BEST_SPEED, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
        throw Failure("deflateInit2 failed");
    std::vector<std::uint8_t> output(compressBound(static_cast<uLong>(input.size())) + 32U);
    stream.next_in = const_cast<Bytef*>(input.data());
    stream.avail_in = static_cast<uInt>(input.size());
    stream.next_out = output.data();
    stream.avail_out = static_cast<uInt>(output.size());
    const int status = deflate(&stream, Z_FINISH);
    if (status != Z_STREAM_END) {
        (void)deflateEnd(&stream);
        throw Failure("raw deflate failed");
    }
    output.resize(stream.total_out);
    (void)deflateEnd(&stream);
    return output;
}

std::vector<std::uint8_t> make_zip(const std::vector<ArchiveItem>& items) {
    struct Central {
        ArchiveItem item;
        std::vector<std::uint8_t> compressed;
        std::uint32_t crc{};
        std::uint32_t local_offset{};
    };
    std::vector<Central> records;
    records.reserve(items.size());
    std::vector<std::uint8_t> output;

    for (const auto& item : items) {
        Central central;
        central.item = item;
        central.compressed = item.method == 8U ? deflate_raw(item.data) : item.data;
        central.crc = static_cast<std::uint32_t>(
            ::crc32(0L, item.data.data(), static_cast<uInt>(item.data.size())));
        if (item.corrupt_crc) central.crc ^= 0x00000001U;
        central.local_offset = static_cast<std::uint32_t>(output.size());

        append32(output, 0x04034B50U);
        append16(output, 20U);
        append16(output, item.flags);
        append16(output, item.method);
        append16(output, 0U);
        append16(output, 0U);
        append32(output, central.crc);
        append32(output, static_cast<std::uint32_t>(central.compressed.size()));
        append32(output, static_cast<std::uint32_t>(item.data.size()));
        append16(output, static_cast<std::uint16_t>(item.name.size()));
        append16(output, 0U);
        output.insert(output.end(), item.name.begin(), item.name.end());
        output.insert(output.end(), central.compressed.begin(), central.compressed.end());
        records.push_back(std::move(central));
    }

    const std::uint32_t central_offset = static_cast<std::uint32_t>(output.size());
    for (const auto& record : records) {
        append32(output, 0x02014B50U);
        append16(output, static_cast<std::uint16_t>((3U << 8U) | 20U));
        append16(output, 20U);
        append16(output, record.item.flags);
        append16(output, record.item.method);
        append16(output, 0U);
        append16(output, 0U);
        append32(output, record.crc);
        append32(output, static_cast<std::uint32_t>(record.compressed.size()));
        append32(output, static_cast<std::uint32_t>(record.item.data.size()));
        append16(output, static_cast<std::uint16_t>(record.item.name.size()));
        append16(output, 0U);
        append16(output, 0U);
        append16(output, 0U);
        append16(output, 0U);
        append32(output, record.item.external_attributes);
        append32(output, record.local_offset);
        output.insert(output.end(), record.item.name.begin(), record.item.name.end());
    }
    const std::uint32_t central_size = static_cast<std::uint32_t>(output.size()) - central_offset;
    append32(output, 0x06054B50U);
    append16(output, 0U);
    append16(output, 0U);
    append16(output, static_cast<std::uint16_t>(records.size()));
    append16(output, static_cast<std::uint16_t>(records.size()));
    append32(output, central_size);
    append32(output, central_offset);
    append16(output, 0U);
    return output;
}

void write_file(const std::filesystem::path& path, const std::vector<std::uint8_t>& data) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!output) throw Failure("fixture file write failed");
}

struct TempRoot {
    std::filesystem::path path;
    explicit TempRoot(const char* prefix) {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
            (std::string(prefix) + "-" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }
    ~TempRoot() { std::error_code ignored; std::filesystem::remove_all(path, ignored); }
};

std::vector<ArchiveItem> good_items(const std::string& title_id = "VBRU00013") {
    return {
        {"VitaGame/sce_sys/param.sfo", make_sfo(title_id), 8U},
        {"VitaGame/eboot.bin", {0x7FU,'E','L','F',1U,1U,1U,0U}, 0U},
        {"VitaGame/data/config.bin", {1U,2U,3U,4U,5U,6U,7U,8U}, 8U}
    };
}
std::filesystem::path create_archive(const std::filesystem::path& root,
                                     const std::string& filename,
                                     const std::vector<ArchiveItem>& items) {
    const auto path = root / filename;
    write_file(path, make_zip(items));
    return path;
}
bool has_staging_directory(const std::filesystem::path& root) {
    std::error_code ec;
    if (!std::filesystem::exists(root, ec) || ec) return false;
    for (const auto& entry : std::filesystem::directory_iterator(root, ec)) {
        if (ec) return false;
        if (entry.path().filename().string().find(".vitabru-import-") == 0U) return true;
    }
    return false;
}

void test_import_zip_with_nested_application_and_deflate() {
    TempRoot temp("vitabru-zip-valid");
    const auto archive = create_archive(temp.path, "game.zip", good_items());
    const auto result = VitaArchiveInstaller::install(archive, temp.path / "installed");
    CHECK(result);
    CHECK(result.application.title_id == "VBRU00013");
    CHECK(result.application.title == "Archive Import Fixture");
    CHECK(result.application.executable_path.filename() == "eboot.bin");
    CHECK(result.extracted_entries == 3U);
    CHECK(result.extracted_bytes == make_sfo().size() + 8U + 8U);
    CHECK(std::filesystem::is_regular_file(result.application.executable_path));
    CHECK(std::filesystem::is_regular_file(result.installed_root / "VitaGame" / "data" / "config.bin"));
    CHECK(!has_staging_directory(temp.path / "installed"));
}

void test_import_vpk_extension_and_refuse_overwrite() {
    TempRoot temp("vitabru-vpk-valid");
    const auto archive = create_archive(temp.path, "owned-homebrew.vpk", good_items("VBRU00014"));
    const auto destination = temp.path / "library";
    const auto first = VitaArchiveInstaller::install(archive, destination);
    CHECK(first);
    const auto second = VitaArchiveInstaller::install(archive, destination);
    CHECK(second.error == VitaArchiveError::DestinationExists);
    CHECK(std::filesystem::is_regular_file(first.application.executable_path));
}

void test_reject_path_traversal_and_absolute_names_transactionally() {
    for (const std::string name : {"../escaped.bin", "/absolute.bin", "C:/drive.bin", "folder\\escape.bin"}) {
        TempRoot temp("vitabru-zip-path");
        auto items = good_items();
        items.push_back({name, {9U}, 0U});
        const auto archive = create_archive(temp.path, "bad.zip", items);
        const auto result = VitaArchiveInstaller::install(archive, temp.path / "installed");
        CHECK(result.error == VitaArchiveError::InvalidEntryPath);
        CHECK(!std::filesystem::exists(temp.path / "escaped.bin"));
        CHECK(!std::filesystem::exists(temp.path / "absolute.bin"));
        CHECK(!has_staging_directory(temp.path / "installed"));
    }
}

void test_reject_encrypted_and_unsupported_compression_entries() {
    {
        TempRoot temp("vitabru-zip-encrypted");
        auto items = good_items();
        items[2].flags = static_cast<std::uint16_t>(items[2].flags | 1U);
        const auto archive = create_archive(temp.path, "encrypted.zip", items);
        CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed").error ==
              VitaArchiveError::EncryptedEntry);
    }
    {
        TempRoot temp("vitabru-zip-method");
        auto items = good_items();
        items[2].method = 99U;
        const auto archive = create_archive(temp.path, "method.zip", items);
        CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed").error ==
              VitaArchiveError::UnsupportedCompression);
    }
}

void test_reject_crc_mismatch_and_duplicate_paths() {
    {
        TempRoot temp("vitabru-zip-crc");
        auto items = good_items();
        items[1].corrupt_crc = true;
        const auto archive = create_archive(temp.path, "crc.zip", items);
        CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed").error ==
              VitaArchiveError::CrcMismatch);
        CHECK(!has_staging_directory(temp.path / "installed"));
    }
    {
        TempRoot temp("vitabru-zip-duplicate");
        auto items = good_items();
        items.push_back(items[2]);
        const auto archive = create_archive(temp.path, "duplicate.zip", items);
        CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed").error ==
              VitaArchiveError::DuplicateEntry);
    }
}

void test_reject_symlink_and_compression_bomb_ratio() {
    {
        TempRoot temp("vitabru-zip-symlink");
        auto items = good_items();
        ArchiveItem link{"VitaGame/link", {'e','b','o','o','t','.','b','i','n'}, 0U};
        link.external_attributes = static_cast<std::uint32_t>(0120777U << 16U);
        items.push_back(link);
        const auto archive = create_archive(temp.path, "symlink.zip", items);
        CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed").error ==
              VitaArchiveError::SymlinkEntry);
    }
    {
        TempRoot temp("vitabru-zip-ratio");
        auto items = good_items();
        items.push_back({"VitaGame/data/repetitive.bin", std::vector<std::uint8_t>(4096U, 0U), 8U});
        const auto archive = create_archive(temp.path, "ratio.zip", items);
        VitaArchiveConfig config;
        config.maximum_compression_ratio = 8U;
        CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed", config).error ==
              VitaArchiveError::CompressionRatioExceeded);
    }
}

void test_reject_ambiguous_and_missing_application() {
    {
        TempRoot temp("vitabru-zip-ambiguous");
        auto items = good_items("VBRU00015");
        auto second = good_items("VBRU00016");
        for (auto& item : second) item.name = "Second/" + item.name.substr(std::string("VitaGame/").size());
        items.insert(items.end(), second.begin(), second.end());
        const auto archive = create_archive(temp.path, "two-apps.zip", items);
        CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed").error ==
              VitaArchiveError::AmbiguousApplications);
    }
    {
        TempRoot temp("vitabru-zip-missing-app");
        const auto archive = create_archive(temp.path, "data-only.zip",
            {{"README.txt", {'n','o',' ','a','p','p'}, 8U}});
        CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed").error ==
              VitaArchiveError::MissingApplication);
    }
}

void test_archive_and_expansion_size_limits() {
    TempRoot temp("vitabru-zip-limits");
    const auto archive = create_archive(temp.path, "normal.zip", good_items());
    VitaArchiveConfig config;
    config.maximum_archive_bytes = 8U;
    CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed", config).error ==
          VitaArchiveError::ArchiveTooLarge);

    config = VitaArchiveConfig{};
    config.maximum_total_uncompressed_bytes = 32U;
    CHECK(VitaArchiveInstaller::install(archive, temp.path / "installed", config).error ==
          VitaArchiveError::ExpansionLimitExceeded);
}

void test_invalid_archive_does_not_leave_partial_install() {
    TempRoot temp("vitabru-zip-corrupt");
    const auto archive = temp.path / "truncated.zip";
    write_file(archive, {0x50U,0x4BU,0x03U,0x04U,0x00U});
    const auto result = VitaArchiveInstaller::install(archive, temp.path / "installed");
    CHECK(!result);
    CHECK(!std::filesystem::exists(temp.path / "installed" / "VBRU00013"));
    CHECK(!has_staging_directory(temp.path / "installed"));
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"ZIP nested application import and DEFLATE", test_import_zip_with_nested_application_and_deflate},
        {"VPK extension import and no-overwrite policy", test_import_vpk_extension_and_refuse_overwrite},
        {"path traversal and absolute-path rejection", test_reject_path_traversal_and_absolute_names_transactionally},
        {"encrypted and unsupported compression rejection", test_reject_encrypted_and_unsupported_compression_entries},
        {"CRC mismatch and duplicate-path rejection", test_reject_crc_mismatch_and_duplicate_paths},
        {"symlink and compression-ratio rejection", test_reject_symlink_and_compression_bomb_ratio},
        {"ambiguous and missing application detection", test_reject_ambiguous_and_missing_application},
        {"archive and expansion size limits", test_archive_and_expansion_size_limits},
        {"corrupt archive rollback", test_invalid_archive_does_not_leave_partial_install},
    };
    unsigned passed = 0U;
    for (const auto& [name, test] : tests) {
        try {
            test();
            ++passed;
            std::cout << "[PASS] " << name << '\n';
        } catch (const std::exception& error) {
            std::cerr << "[FAIL] " << name << ": " << error.what() << '\n';
            return 1;
        }
    }
    std::cout << passed << "/" << tests.size() << " tests passed\n";
    return 0;
}
