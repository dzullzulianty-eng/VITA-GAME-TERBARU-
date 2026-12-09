#include "vitabru/firmware/pup.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <exception>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <system_error>
#include <utility>

namespace vitabru::firmware {
namespace {
constexpr std::uint64_t kPupHeaderSize = 0x80U;
constexpr std::uint64_t kPupRecordSize = 0x20U;
constexpr std::uint64_t kSceHeaderMinimum = 0x20U;
constexpr std::uint64_t kMaximumSceHeader = 0x1000U;
constexpr std::uint64_t kSpkgHeaderSize = 0x80U;
constexpr std::uint32_t kSceMagic = 0x00454353U;
constexpr std::uint32_t kSceVersion = 3U;
constexpr std::uint8_t kVitaPlatform = 0x40U;
constexpr std::uint16_t kSceTypeSpkg = 3U;
constexpr std::uint32_t kMaximumEntryCount = 4096U;
constexpr std::uint64_t kBootSectorSize = 512U;

[[nodiscard]] std::uint16_t read_u16_le(const std::array<std::uint8_t, 0x80U>& b,
                                        std::size_t o) noexcept {
    return static_cast<std::uint16_t>(b[o]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(b[o + 1U]) << 8U);
}
[[nodiscard]] std::uint32_t read_u32_le(const std::array<std::uint8_t, 0x80U>& b,
                                        std::size_t o) noexcept {
    return static_cast<std::uint32_t>(b[o]) |
        (static_cast<std::uint32_t>(b[o + 1U]) << 8U) |
        (static_cast<std::uint32_t>(b[o + 2U]) << 16U) |
        (static_cast<std::uint32_t>(b[o + 3U]) << 24U);
}
[[nodiscard]] std::uint32_t read_u32_le(const std::array<std::uint8_t, 0x20U>& b,
                                        std::size_t o) noexcept {
    return static_cast<std::uint32_t>(b[o]) |
        (static_cast<std::uint32_t>(b[o + 1U]) << 8U) |
        (static_cast<std::uint32_t>(b[o + 2U]) << 16U) |
        (static_cast<std::uint32_t>(b[o + 3U]) << 24U);
}
[[nodiscard]] std::uint64_t read_u64_le(const std::array<std::uint8_t, 0x20U>& b,
                                        std::size_t o) noexcept {
    std::uint64_t value = 0U;
    for (unsigned i = 0U; i < 8U; ++i)
        value |= static_cast<std::uint64_t>(b[o + i]) << (i * 8U);
    return value;
}
[[nodiscard]] std::uint32_t read_u32_le(const std::array<std::uint8_t, 0x80U>& b,
                                        std::size_t o, int) noexcept {
    return static_cast<std::uint32_t>(b[o]) |
        (static_cast<std::uint32_t>(b[o + 1U]) << 8U) |
        (static_cast<std::uint32_t>(b[o + 2U]) << 16U) |
        (static_cast<std::uint32_t>(b[o + 3U]) << 24U);
}
[[nodiscard]] std::uint64_t read_u64_le(const std::array<std::uint8_t, 0x80U>& b,
                                        std::size_t o) noexcept {
    std::uint64_t value = 0U;
    for (unsigned i = 0U; i < 8U; ++i)
        value |= static_cast<std::uint64_t>(b[o + i]) << (i * 8U);
    return value;
}

[[nodiscard]] bool read_at(std::ifstream& input, std::uint64_t offset,
                           std::uint8_t* destination, std::size_t length) {
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()) ||
        length > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
        return false;
    input.clear();
    input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    return input.good() &&
        static_cast<bool>(input.read(reinterpret_cast<char*>(destination),
                                     static_cast<std::streamsize>(length)));
}

[[nodiscard]] bool is_non_partition_record(std::uint64_t id) noexcept {
    switch (id) {
    case 0x100U: case 0x101U: case 0x200U: case 0x204U:
    case 0x400U: case 0x401U: case 0x2005U: case 0x2006U:
        return true;
    default:
        return false;
    }
}
[[nodiscard]] std::string partition_name(std::uint8_t id) {
    switch (id) {
    case 0x01U: return "os0";
    case 0x09U: return "boot";
    case 0x0AU: return "vs0";
    case 0x16U: return "vs0_tar_patch";
    case 0x17U: return "sa0";
    case 0x18U: return "pd0";
    default: return "partition_" + std::to_string(id);
    }
}
[[nodiscard]] bool is_main_partition(std::uint8_t id) noexcept {
    return id == 0x01U || id == 0x09U || id == 0x0AU || id == 0x16U;
}
[[nodiscard]] bool is_filesystem_partition(std::uint8_t id) noexcept {
    return id == 0x01U || id == 0x0AU || id == 0x17U || id == 0x18U;
}
[[nodiscard]] std::string failure_message(PupError error) {
    switch (error) {
    case PupError::None: return "Operation completed";
    case PupError::OpenFailed: return "Could not open the PUP file";
    case PupError::FileTooSmall: return "PUP is smaller than its 0x80-byte header";
    case PupError::InvalidMagic: return "PUP header does not begin with SCEUF";
    case PupError::InvalidEntryCount: return "PUP entry count is zero or exceeds the safety limit";
    case PupError::InvalidEntryTable: return "PUP entry table is truncated or outside the file";
    case PupError::InvalidEntryRange: return "A PUP entry has an invalid or out-of-file range";
    case PupError::InvalidSceHeader: return "An SCE entry is not a supported Vita SPKG";
    case PupError::InvalidSceHeaderLength: return "SCE metadata/header length is outside the entry";
    case PupError::InvalidSpkgHeader: return "SPKG header is truncated or contains invalid fields";
    case PupError::SpkgPartitionMismatch: return "SPKG partition type does not match its PUP record";
    case PupError::NoRecognizedPartitions: return "PUP contains no recognized firmware partitions";
    case PupError::PackageKindMismatch: return "PUP type does not match the requested firmware slot";
    case PupError::DestinationError: return "Could not prepare the firmware destination";
    case PupError::CopyFailure: return "Could not stage the original PUP";
    case PupError::VerificationFailure: return "Staged PUP failed content verification";
    case PupError::DecoderUnavailable: return "No SCE/SPKG decoder is available";
    case PupError::DecodeFailure: return "SCE/SPKG partition decoding failed";
    case PupError::PartitionImageInvalid: return "Decoded data is not a valid Vita FAT/exFAT image";
    case PupError::PartitionImageTooLarge: return "Decoded partition exceeds the configured size limit";
    case PupError::TransactionFailure: return "Could not atomically install firmware images";
    case PupError::RollbackFailure: return "Installation failed and the previous destination could not be restored";
    }
    return "Unknown PUP error";
}
[[nodiscard]] bool same_inspection(const PupInspection& a, const PupInspection& b) {
    if (a.kind != b.kind || a.file_size != b.file_size ||
        a.pup_version != b.pup_version ||
        a.firmware_version != b.firmware_version ||
        a.build_number != b.build_number ||
        a.partitions.size() != b.partitions.size())
        return false;
    for (std::size_t i = 0U; i < a.partitions.size(); ++i) {
        const auto& x = a.partitions[i];
        const auto& y = b.partitions[i];
        if (x.table_index != y.table_index || x.type_id != y.type_id ||
            x.entry_id != y.entry_id || x.offset != y.offset || x.size != y.size ||
            x.sce_header_length != y.sce_header_length ||
            x.spkg.package_type != y.spkg.package_type ||
            x.spkg.final_size != y.spkg.final_size)
            return false;
    }
    return true;
}
[[nodiscard]] bool read_image_u16(const std::vector<std::uint8_t>& bytes,
                                  std::size_t offset, std::uint16_t& value) noexcept {
    if (offset > bytes.size() || bytes.size() - offset < 2U) return false;
    value = static_cast<std::uint16_t>(bytes[offset]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U);
    return true;
}
[[nodiscard]] std::uint32_t read_image_u32(const std::vector<std::uint8_t>& b,
                                           std::size_t o) noexcept {
    return static_cast<std::uint32_t>(b[o]) |
        (static_cast<std::uint32_t>(b[o + 1U]) << 8U) |
        (static_cast<std::uint32_t>(b[o + 2U]) << 16U) |
        (static_cast<std::uint32_t>(b[o + 3U]) << 24U);
}
[[nodiscard]] bool has_boot_signature(const std::vector<std::uint8_t>& b) noexcept {
    return b.size() >= kBootSectorSize && b[510U] == 0x55U && b[511U] == 0xAAU;
}
[[nodiscard]] bool verify_exfat_image(const std::vector<std::uint8_t>& b) noexcept {
    if (!has_boot_signature(b)) return false;
    constexpr std::array<std::uint8_t, 8U> oem{{'E','X','F','A','T',' ',' ',' '}};
    if (!std::equal(oem.begin(), oem.end(), b.begin() + 3)) return false;
    const std::uint8_t sector_shift = b[108U];
    const std::uint8_t cluster_shift = b[109U];
    const std::uint8_t fat_count = b[110U];
    return sector_shift >= 9U && sector_shift <= 12U &&
        cluster_shift <= 25U && fat_count >= 1U && fat_count <= 2U &&
        read_image_u32(b, 92U) > 0U && read_image_u32(b, 96U) >= 2U;
}
[[nodiscard]] bool verify_fat_image(const std::vector<std::uint8_t>& b) noexcept {
    if (!has_boot_signature(b)) return false;
    std::uint16_t bps = 0U, reserved = 0U, total16 = 0U;
    if (!read_image_u16(b, 11U, bps) || !read_image_u16(b, 14U, reserved) ||
        !read_image_u16(b, 19U, total16))
        return false;
    const std::uint8_t spc = b[13U];
    const std::uint8_t fats = b[16U];
    const bool valid_bps = bps == 512U || bps == 1024U || bps == 2048U || bps == 4096U;
    const bool valid_spc = spc != 0U && spc <= 128U && (spc & (spc - 1U)) == 0U;
    const std::uint32_t total32 = read_image_u32(b, 32U);
    return valid_bps && valid_spc && reserved > 0U && (fats == 1U || fats == 2U) &&
        (total16 != 0U || total32 != 0U);
}
[[nodiscard]] bool verify_partition_image(std::uint8_t type_id,
                                          const std::vector<std::uint8_t>& bytes) noexcept {
    return type_id == 0x18U ? verify_exfat_image(bytes) : verify_fat_image(bytes);
}
[[nodiscard]] std::string image_filename(std::uint8_t type_id) {
    return partition_name(type_id) + ".img";
}
[[nodiscard]] std::string timestamp_suffix() {
    return std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
}
[[nodiscard]] bool write_text_file(const std::filesystem::path& path, const std::string& value) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(value.data(), static_cast<std::streamsize>(value.size()));
    output.flush();
    return output.good();
}
} // namespace

const char* pup_package_kind_name(PupPackageKind kind) noexcept {
    switch (kind) {
    case PupPackageKind::Unknown: return "unknown";
    case PupPackageKind::MainFirmware: return "main-firmware";
    case PupPackageKind::PreinstalledPackage: return "preinstalled-package";
    case PupPackageKind::FontPackage: return "font-package";
    case PupPackageKind::CombinedFirmware: return "combined-firmware";
    }
    return "unknown";
}
const char* pup_error_name(PupError error) noexcept {
    switch (error) {
    case PupError::None: return "none";
    case PupError::OpenFailed: return "open-failed";
    case PupError::FileTooSmall: return "file-too-small";
    case PupError::InvalidMagic: return "invalid-magic";
    case PupError::InvalidEntryCount: return "invalid-entry-count";
    case PupError::InvalidEntryTable: return "invalid-entry-table";
    case PupError::InvalidEntryRange: return "invalid-entry-range";
    case PupError::InvalidSceHeader: return "invalid-sce-header";
    case PupError::InvalidSceHeaderLength: return "invalid-sce-header-length";
    case PupError::InvalidSpkgHeader: return "invalid-spkg-header";
    case PupError::SpkgPartitionMismatch: return "spkg-partition-mismatch";
    case PupError::NoRecognizedPartitions: return "no-recognized-partitions";
    case PupError::PackageKindMismatch: return "package-kind-mismatch";
    case PupError::DestinationError: return "destination-error";
    case PupError::CopyFailure: return "copy-failure";
    case PupError::VerificationFailure: return "verification-failure";
    case PupError::DecoderUnavailable: return "decoder-unavailable";
    case PupError::DecodeFailure: return "decode-failure";
    case PupError::PartitionImageInvalid: return "partition-image-invalid";
    case PupError::PartitionImageTooLarge: return "partition-image-too-large";
    case PupError::TransactionFailure: return "transaction-failure";
    case PupError::RollbackFailure: return "rollback-failure";
    }
    return "unknown";
}

PupInspection PupPackageInspector::inspect(const std::filesystem::path& path) const {
    PupInspection result{};
    result.source_path = path;
    std::error_code ec;
    result.file_size = std::filesystem::file_size(path, ec);
    if (ec) {
        result.error = PupError::OpenFailed;
        result.message = failure_message(result.error);
        return result;
    }
    if (result.file_size < kPupHeaderSize) {
        result.error = PupError::FileTooSmall;
        result.message = failure_message(result.error);
        return result;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        result.error = PupError::OpenFailed;
        result.message = failure_message(result.error);
        return result;
    }

    std::array<std::uint8_t, 0x80U> header{};
    if (!read_at(input, 0U, header.data(), header.size())) {
        result.error = PupError::FileTooSmall;
        result.message = failure_message(result.error);
        return result;
    }
    constexpr std::array<std::uint8_t, 5U> magic{{'S','C','E','U','F'}};
    if (!std::equal(magic.begin(), magic.end(), header.begin())) {
        result.error = PupError::InvalidMagic;
        result.message = failure_message(result.error);
        return result;
    }

    result.pup_version = read_u32_le(header, 0x08U);
    result.firmware_version = read_u32_le(header, 0x10U);
    result.build_number = read_u32_le(header, 0x14U);
    result.entry_count = read_u32_le(header, 0x18U);
    if (result.entry_count == 0U || result.entry_count > kMaximumEntryCount) {
        result.error = PupError::InvalidEntryCount;
        result.message = failure_message(result.error);
        return result;
    }
    if (static_cast<std::uint64_t>(result.entry_count) >
        (result.file_size - kPupHeaderSize) / kPupRecordSize) {
        result.error = PupError::InvalidEntryTable;
        result.message = failure_message(result.error);
        return result;
    }
    const std::uint64_t table_end = kPupHeaderSize +
        static_cast<std::uint64_t>(result.entry_count) * kPupRecordSize;

    std::array<std::uint8_t, 0x20U> record{};
    std::array<std::uint8_t, 0x20U> sce_header{};
    std::array<std::uint8_t, 0x80U> spkg_header{};
    std::uint32_t main_count = 0U, preinst_count = 0U, font_count = 0U;

    for (std::uint32_t index = 0U; index < result.entry_count; ++index) {
        const std::uint64_t record_offset = kPupHeaderSize +
            static_cast<std::uint64_t>(index) * kPupRecordSize;
        if (!read_at(input, record_offset, record.data(), record.size())) {
            result.error = PupError::InvalidEntryTable;
            result.message = failure_message(result.error);
            return result;
        }
        const std::uint64_t entry_id = read_u64_le(record, 0U);
        const std::uint64_t entry_offset = read_u64_le(record, 8U);
        const std::uint64_t entry_size = read_u64_le(record, 16U);
        if (entry_size == 0U || entry_offset < table_end ||
            entry_offset > result.file_size || entry_size > result.file_size - entry_offset) {
            result.error = PupError::InvalidEntryRange;
            result.message = failure_message(result.error);
            return result;
        }
        if (is_non_partition_record(entry_id) || entry_size < kSceHeaderMinimum)
            continue;
        if (!read_at(input, entry_offset, sce_header.data(), sce_header.size())) {
            result.error = PupError::InvalidEntryRange;
            result.message = failure_message(result.error);
            return result;
        }
        const std::uint32_t sce_magic =
            static_cast<std::uint32_t>(sce_header[0U]) |
            (static_cast<std::uint32_t>(sce_header[1U]) << 8U) |
            (static_cast<std::uint32_t>(sce_header[2U]) << 16U) |
            (static_cast<std::uint32_t>(sce_header[3U]) << 24U);
        if (sce_magic != kSceMagic)
            continue;

        const std::uint32_t version = read_u32_le(sce_header, 4U);
        const std::uint8_t platform = sce_header[8U];
        const std::uint8_t key_revision = sce_header[9U];
        const std::uint16_t sce_type = static_cast<std::uint16_t>(sce_header[10U]) |
            static_cast<std::uint16_t>(static_cast<std::uint16_t>(sce_header[11U]) << 8U);
        const std::uint32_t metadata_offset = read_u32_le(sce_header, 12U);
        const std::uint64_t header_length = read_u64_le(sce_header, 16U);
        const std::uint64_t data_length = read_u64_le(sce_header, 24U);

        if (sce_type != kSceTypeSpkg || platform != kVitaPlatform)
            continue;
        if (version != kSceVersion) {
            result.error = PupError::InvalidSceHeader;
            result.message = failure_message(result.error);
            return result;
        }
        if (header_length < kSceHeaderMinimum || header_length > kMaximumSceHeader ||
            metadata_offset < kSceHeaderMinimum || metadata_offset > header_length ||
            header_length > entry_size || kSpkgHeaderSize > entry_size - header_length ||
            data_length > entry_size - header_length) {
            result.error = PupError::InvalidSceHeaderLength;
            result.message = failure_message(result.error);
            return result;
        }
        if (!read_at(input, entry_offset + header_length, spkg_header.data(), spkg_header.size())) {
            result.error = PupError::InvalidSpkgHeader;
            result.message = failure_message(result.error);
            return result;
        }

        SpkgHeaderInfo info{};
        info.package_type = read_u32_le(spkg_header, 4U);
        info.flags = read_u32_le(spkg_header, 8U);
        info.update_version = read_u64_le(spkg_header, 16U);
        info.final_size = read_u64_le(spkg_header, 24U);
        info.decrypted_size = read_u64_le(spkg_header, 32U);
        info.package_offset = read_u64_le(spkg_header, 80U);
        info.package_size = read_u64_le(spkg_header, 88U);
        info.part_index = read_u64_le(spkg_header, 96U);
        info.part_count = read_u64_le(spkg_header, 104U);
        if (info.package_type >= 0x1CU || info.final_size == 0U ||
            info.decrypted_size == 0U ||
            (info.part_count != 0U && info.part_index >= info.part_count)) {
            result.error = PupError::InvalidSpkgHeader;
            result.message = failure_message(result.error);
            return result;
        }

        const std::uint8_t type_id = static_cast<std::uint8_t>(info.package_type);
        PupPartition partition{};
        partition.table_index = index;
        partition.type_id = type_id;
        partition.name = partition_name(type_id);
        partition.entry_id = entry_id;
        partition.offset = entry_offset;
        partition.size = entry_size;
        partition.sce_platform = platform;
        partition.sce_key_revision = key_revision;
        partition.sce_type = sce_type;
        partition.sce_metadata_offset = metadata_offset;
        partition.sce_header_length = header_length;
        partition.sce_data_length = data_length;
        partition.spkg = info;
        result.partitions.push_back(std::move(partition));

        if (is_main_partition(type_id)) ++main_count;
        else if (type_id == 0x17U) ++font_count;
        else if (type_id == 0x18U) ++preinst_count;
    }

    const unsigned category_count = (main_count > 0U ? 1U : 0U) +
        (preinst_count > 0U ? 1U : 0U) + (font_count > 0U ? 1U : 0U);
    if (category_count == 0U) {
        result.error = PupError::NoRecognizedPartitions;
        result.message = failure_message(result.error);
        return result;
    }
    if (category_count > 1U) result.kind = PupPackageKind::CombinedFirmware;
    else if (main_count > 0U) result.kind = PupPackageKind::MainFirmware;
    else if (preinst_count > 0U) result.kind = PupPackageKind::PreinstalledPackage;
    else result.kind = PupPackageKind::FontPackage;

    result.error = PupError::None;
    result.message = "Detected " + std::string(pup_package_kind_name(result.kind)) +
        " from " + std::to_string(result.partitions.size()) + " validated Vita SPKG partition(s)";
    return result;
}

FirmwarePackageStore::FirmwarePackageStore(std::filesystem::path package_directory)
    : package_directory_(std::move(package_directory)) {}

std::filesystem::path FirmwarePackageStore::path_for(PupPackageKind kind) const {
    switch (kind) {
    case PupPackageKind::MainFirmware: return package_directory_ / "firmware_main.pup";
    case PupPackageKind::PreinstalledPackage: return package_directory_ / "firmware_preinst.pup";
    case PupPackageKind::FontPackage: return package_directory_ / "firmware_font.pup";
    case PupPackageKind::CombinedFirmware: return package_directory_ / "firmware_combined.pup";
    case PupPackageKind::Unknown: return {};
    }
    return {};
}

PupImportResult FirmwarePackageStore::import_file(
    const std::filesystem::path& source,
    std::optional<PupPackageKind> expected_kind) const {
    PupImportResult result{};
    const PupPackageInspector inspector;
    result.inspection = inspector.inspect(source);
    if (!result.inspection) {
        result.error = result.inspection.error;
        result.message = result.inspection.message;
        return result;
    }
    if (expected_kind && *expected_kind != result.inspection.kind) {
        result.error = PupError::PackageKindMismatch;
        result.message = failure_message(result.error);
        return result;
    }
    const std::filesystem::path destination = path_for(result.inspection.kind);
    if (destination.empty()) {
        result.error = PupError::PackageKindMismatch;
        result.message = failure_message(result.error);
        return result;
    }

    std::error_code ec;
    std::filesystem::create_directories(package_directory_, ec);
    if (ec) {
        result.error = PupError::DestinationError;
        result.message = failure_message(result.error) + ": " + ec.message();
        return result;
    }

    const std::string suffix = ".stage-" + timestamp_suffix();
    const std::filesystem::path temporary = destination.string() + suffix;
    const std::filesystem::path backup = destination.string() + ".backup-" + timestamp_suffix();
    std::filesystem::copy_file(source, temporary, std::filesystem::copy_options::none, ec);
    if (ec) {
        result.error = PupError::CopyFailure;
        result.message = failure_message(result.error) + ": " + ec.message();
        return result;
    }

    const PupInspection staged = inspector.inspect(temporary);
    if (!staged || !same_inspection(result.inspection, staged)) {
        std::error_code cleanup;
        std::filesystem::remove(temporary, cleanup);
        result.error = PupError::VerificationFailure;
        result.message = failure_message(result.error);
        return result;
    }

    bool backed_up = false;
    ec.clear();
    const bool destination_exists = std::filesystem::exists(destination, ec);
    if (ec) {
        std::error_code cleanup;
        std::filesystem::remove(temporary, cleanup);
        result.error = PupError::DestinationError;
        result.message = failure_message(result.error);
        return result;
    }
    if (destination_exists) {
        std::filesystem::rename(destination, backup, ec);
        if (ec) {
            const std::string reason = ec.message();
            std::error_code cleanup;
            std::filesystem::remove(temporary, cleanup);
            result.error = PupError::DestinationError;
            result.message = failure_message(result.error) + ": " + reason;
            return result;
        }
        backed_up = true;
    }

    ec.clear();
    std::filesystem::rename(temporary, destination, ec);
    if (ec) {
        const std::string reason = ec.message();
        if (backed_up) {
            std::error_code restore_error;
            std::filesystem::rename(backup, destination, restore_error);
            if (restore_error) {
                result.error = PupError::RollbackFailure;
                result.message = failure_message(result.error) + ": " + restore_error.message();
                return result;
            }
        }
        std::error_code cleanup;
        std::filesystem::remove(temporary, cleanup);
        result.error = PupError::DestinationError;
        result.message = failure_message(result.error) + ": " + reason;
        return result;
    }

    const PupInspection final_check = inspector.inspect(destination);
    if (!final_check || !same_inspection(result.inspection, final_check)) {
        std::error_code remove_error;
        std::filesystem::remove(destination, remove_error);
        if (backed_up) {
            std::error_code restore_error;
            std::filesystem::rename(backup, destination, restore_error);
            if (remove_error || restore_error) {
                result.error = PupError::RollbackFailure;
                result.message = failure_message(result.error);
                return result;
            }
        } else if (remove_error) {
            result.error = PupError::RollbackFailure;
            result.message = failure_message(result.error) + ": " + remove_error.message();
            return result;
        }
        result.error = PupError::VerificationFailure;
        result.message = failure_message(result.error);
        return result;
    }

    if (backed_up) {
        std::error_code cleanup_error;
        std::filesystem::remove(backup, cleanup_error);
    }
    result.error = PupError::None;
    result.stored_path = destination;
    result.message = "Imported " + std::string(pup_package_kind_name(final_check.kind)) + " package";
    result.inspection = final_check;
    return result;
}

PupFirmwareInstaller::PupFirmwareInstaller(FirmwareInstallConfig config)
    : config_(config) {}

FirmwareInstallResult PupFirmwareInstaller::install(
    const std::filesystem::path& pup_path,
    const std::filesystem::path& destination_directory,
    const ISceSpkgDecoder& decoder) const {
    FirmwareInstallResult result{};
    const PupInspection inspection = PupPackageInspector{}.inspect(pup_path);
    if (!inspection) {
        result.error = inspection.error;
        result.message = inspection.message;
        return result;
    }
    result.kind = inspection.kind;
    if (config_.maximum_partition_size == 0U) {
        result.error = PupError::PartitionImageTooLarge;
        result.message = failure_message(result.error);
        return result;
    }

    std::error_code ec;
    const std::filesystem::path parent = destination_directory.has_parent_path()
        ? destination_directory.parent_path() : std::filesystem::current_path();
    std::filesystem::create_directories(parent, ec);
    if (ec) {
        result.error = PupError::DestinationError;
        result.message = failure_message(result.error) + ": " + ec.message();
        return result;
    }
    const std::string suffix = timestamp_suffix();
    const std::filesystem::path stage_directory =
        parent / (destination_directory.filename().string() + ".stage-" + suffix);
    const std::filesystem::path backup_directory =
        parent / (destination_directory.filename().string() + ".backup-" + suffix);
    std::filesystem::create_directory(stage_directory, ec);
    if (ec) {
        result.error = PupError::DestinationError;
        result.message = failure_message(result.error) + ": " + ec.message();
        return result;
    }

    std::map<std::uint8_t, std::uint64_t> accumulated_sizes;
    std::map<std::uint8_t, std::filesystem::path> staged_images;
    for (const PupPartition& partition : inspection.partitions) {
        if (!is_filesystem_partition(partition.type_id)) {
            result.skipped_components.push_back(partition.name);
            continue;
        }

        std::vector<std::uint8_t> plaintext;
        std::string decode_error;
        bool decoded = false;
        try {
            decoded = decoder.decode_partition_chunk(pup_path, partition, plaintext, decode_error);
        } catch (const std::exception& exception) {
            decode_error = exception.what();
        } catch (...) {
            decode_error = "Decoder raised an unknown exception";
        }
        if (!decoded || plaintext.empty()) {
            std::filesystem::remove_all(stage_directory, ec);
            result.error = PupError::DecodeFailure;
            result.message = failure_message(result.error);
            if (!decode_error.empty()) result.message += ": " + decode_error;
            return result;
        }

        const std::uint64_t current_size = accumulated_sizes[partition.type_id];
        if (current_size > config_.maximum_partition_size ||
            plaintext.size() > config_.maximum_partition_size - current_size) {
            std::filesystem::remove_all(stage_directory, ec);
            result.error = PupError::PartitionImageTooLarge;
            result.message = failure_message(result.error);
            return result;
        }

        const auto image_path = stage_directory / image_filename(partition.type_id);
        const auto mode = current_size == 0U ? std::ios::trunc : std::ios::app;
        std::ofstream output(image_path, std::ios::binary | mode);
        if (!output) {
            std::filesystem::remove_all(stage_directory, ec);
            result.error = PupError::DestinationError;
            result.message = failure_message(result.error);
            return result;
        }
        output.write(reinterpret_cast<const char*>(plaintext.data()),
                     static_cast<std::streamsize>(plaintext.size()));
        output.flush();
        if (!output.good()) {
            std::filesystem::remove_all(stage_directory, ec);
            result.error = PupError::DestinationError;
            result.message = failure_message(result.error) + ": partition write failed";
            return result;
        }
        accumulated_sizes[partition.type_id] = current_size + plaintext.size();
        staged_images[partition.type_id] = image_path;
    }

    if (staged_images.empty()) {
        std::filesystem::remove_all(stage_directory, ec);
        result.error = PupError::NoRecognizedPartitions;
        result.message = failure_message(result.error);
        return result;
    }

    for (const auto& [type_id, image_path] : staged_images) {
        std::ifstream input(image_path, std::ios::binary);
        const std::uint64_t image_size = accumulated_sizes[type_id];
        if (!input || image_size > std::numeric_limits<std::size_t>::max() ||
            image_size > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())) {
            std::filesystem::remove_all(stage_directory, ec);
            result.error = PupError::PartitionImageTooLarge;
            result.message = failure_message(result.error);
            return result;
        }
        std::vector<std::uint8_t> image(static_cast<std::size_t>(image_size));
        if (!input.read(reinterpret_cast<char*>(image.data()), static_cast<std::streamsize>(image.size())) ||
            !verify_partition_image(type_id, image)) {
            std::filesystem::remove_all(stage_directory, ec);
            result.error = PupError::PartitionImageInvalid;
            result.message = failure_message(result.error) + ": " + image_filename(type_id);
            return result;
        }
    }

    std::ostringstream manifest;
    manifest << "VITA BRU firmware image set\n"
        << "kind=" << pup_package_kind_name(inspection.kind) << '\n'
        << "firmware_version=0x" << std::hex << inspection.firmware_version << '\n'
        << "build_number=" << std::dec << inspection.build_number << '\n';
    for (const auto& [type_id, path] : staged_images) {
        (void)path;
        manifest << "partition=" << partition_name(type_id) << '\n';
    }
    for (const auto& skipped : result.skipped_components)
        manifest << "skipped_component=" << skipped << '\n';
    if (!write_text_file(stage_directory / "firmware_manifest.txt", manifest.str())) {
        std::filesystem::remove_all(stage_directory, ec);
        result.error = PupError::DestinationError;
        result.message = failure_message(result.error) + ": manifest write failed";
        return result;
    }

    bool backed_up = false;
    ec.clear();
    const bool destination_exists = std::filesystem::exists(destination_directory, ec);
    if (ec) {
        std::filesystem::remove_all(stage_directory, ec);
        result.error = PupError::DestinationError;
        result.message = failure_message(result.error);
        return result;
    }
    if (destination_exists) {
        std::filesystem::rename(destination_directory, backup_directory, ec);
        if (ec) {
            const std::string reason = ec.message();
            std::error_code cleanup;
            std::filesystem::remove_all(stage_directory, cleanup);
            result.error = PupError::TransactionFailure;
            result.message = failure_message(result.error) + ": " + reason;
            return result;
        }
        backed_up = true;
    }

    ec.clear();
    std::filesystem::rename(stage_directory, destination_directory, ec);
    if (ec) {
        const std::string reason = ec.message();
        if (backed_up) {
            std::error_code restore_error;
            std::filesystem::rename(backup_directory, destination_directory, restore_error);
            if (restore_error) {
                result.error = PupError::RollbackFailure;
                result.message = failure_message(result.error) + ": " + restore_error.message();
                return result;
            }
        }
        std::error_code cleanup;
        std::filesystem::remove_all(stage_directory, cleanup);
        result.error = PupError::TransactionFailure;
        result.message = failure_message(result.error) + ": " + reason;
        return result;
    }

    if (backed_up) {
        std::error_code cleanup_error;
        std::filesystem::remove_all(backup_directory, cleanup_error);
    }
    result.error = PupError::None;
    result.installed_directory = destination_directory;
    for (const auto& [type_id, path] : staged_images) {
        (void)path;
        result.installed_images.push_back(destination_directory / image_filename(type_id));
    }
    result.message = "Installed and validated " + std::to_string(result.installed_images.size()) +
        " firmware partition image(s)";
    return result;
}

} // namespace vitabru::firmware
