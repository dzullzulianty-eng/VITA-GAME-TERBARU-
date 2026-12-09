#include "vitabru/firmware/pup.hpp"

#include <array>
#include <chrono>
#include <fstream>
#include <limits>
#include <system_error>
#include <utility>

namespace vitabru::firmware {
namespace {

constexpr std::uint64_t kPupHeaderSize = 0x80U;
constexpr std::uint64_t kPupRecordSize = 0x20U;
constexpr std::uint64_t kSceHeaderMinimum = 0x20U;
constexpr std::uint64_t kMaximumSceHeader = 0x1000U;
constexpr std::uint32_t kSceMagic = 0x00454353U;
constexpr std::uint32_t kSceVersion = 3U;
constexpr std::uint32_t kVitaSceFlags = 0x00030040U;
constexpr std::uint32_t kMaximumEntryCount = 4096U;

[[nodiscard]] std::uint32_t read_u32_le(const std::array<std::uint8_t, 0x80U>& b,
                                        std::size_t offset) noexcept {
    return static_cast<std::uint32_t>(b[offset]) |
           (static_cast<std::uint32_t>(b[offset + 1U]) << 8U) |
           (static_cast<std::uint32_t>(b[offset + 2U]) << 16U) |
           (static_cast<std::uint32_t>(b[offset + 3U]) << 24U);
}

[[nodiscard]] std::uint64_t read_u64_le(const std::array<std::uint8_t, 0x20U>& b,
                                        std::size_t offset) noexcept {
    std::uint64_t value = 0U;
    for (unsigned i = 0U; i < 8U; ++i)
        value |= static_cast<std::uint64_t>(b[offset + i]) << (i * 8U);
    return value;
}

[[nodiscard]] std::uint32_t read_u32_le(const std::array<std::uint8_t, 0x20U>& b,
                                        std::size_t offset) noexcept {
    return static_cast<std::uint32_t>(b[offset]) |
           (static_cast<std::uint32_t>(b[offset + 1U]) << 8U) |
           (static_cast<std::uint32_t>(b[offset + 2U]) << 16U) |
           (static_cast<std::uint32_t>(b[offset + 3U]) << 24U);
}

[[nodiscard]] std::uint64_t read_u64_le(const std::array<std::uint8_t, 0x80U>& b,
                                        std::size_t offset) noexcept {
    std::uint64_t value = 0U;
    for (unsigned i = 0U; i < 8U; ++i)
        value |= static_cast<std::uint64_t>(b[offset + i]) << (i * 8U);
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
    case 0x100U: // version.txt
    case 0x101U: // license.xml
    case 0x200U: // psp2swu.self
    case 0x204U: // cui_setupper.self
    case 0x400U: // package_scewm.wm
    case 0x401U: // package_sceas.as
    case 0x2005U:
    case 0x2006U:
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

[[nodiscard]] std::string failure_message(PupError error) {
    switch (error) {
    case PupError::None: return "PUP inspection completed";
    case PupError::OpenFailed: return "Could not open the PUP file";
    case PupError::FileTooSmall: return "PUP is smaller than its mandatory 0x80-byte header";
    case PupError::InvalidMagic: return "PUP header does not begin with SCEUF";
    case PupError::InvalidEntryCount: return "PUP entry count is zero or exceeds the safety limit";
    case PupError::InvalidEntryTable: return "PUP entry table is truncated or outside the file";
    case PupError::InvalidEntryRange: return "A PUP entry has an invalid or out-of-file range";
    case PupError::InvalidSceHeader: return "An SCE entry has an unsupported or malformed Vita header";
    case PupError::InvalidSceHeaderLength: return "SCE metadata offset is outside the bounded entry header";
    case PupError::NoRecognizedPartitions: return "PUP contains no recognized Vita firmware partitions";
    case PupError::PackageKindMismatch: return "Detected PUP type does not match the requested firmware slot";
    case PupError::DestinationError: return "Could not prepare the firmware package directory";
    case PupError::CopyFailure: return "Could not stage the PUP file";
    case PupError::VerificationFailure: return "Staged PUP did not pass content verification";
    }
    return "Unknown PUP error";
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
    case PupError::NoRecognizedPartitions: return "no-recognized-partitions";
    case PupError::PackageKindMismatch: return "package-kind-mismatch";
    case PupError::DestinationError: return "destination-error";
    case PupError::CopyFailure: return "copy-failure";
    case PupError::VerificationFailure: return "verification-failure";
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
    constexpr std::array<std::uint8_t, 5U> magic{{'S', 'C', 'E', 'U', 'F'}};
    for (std::size_t i = 0U; i < magic.size(); ++i) {
        if (header[i] != magic[i]) {
            result.error = PupError::InvalidMagic;
            result.message = failure_message(result.error);
            return result;
        }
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
    if (result.file_size < kPupHeaderSize ||
        static_cast<std::uint64_t>(result.entry_count) >
            (result.file_size - kPupHeaderSize) / kPupRecordSize) {
        result.error = PupError::InvalidEntryTable;
        result.message = failure_message(result.error);
        return result;
    }
    const std::uint64_t table_end =
        kPupHeaderSize + static_cast<std::uint64_t>(result.entry_count) * kPupRecordSize;

    std::array<std::uint8_t, 0x20U> record{};
    std::array<std::uint8_t, 0x20U> sce_header{};
    std::uint32_t main_count = 0U;
    std::uint32_t preinst_count = 0U;
    std::uint32_t font_count = 0U;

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
            entry_offset > result.file_size ||
            entry_size > result.file_size - entry_offset) {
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
        const std::uint32_t flags = read_u32_le(sce_header, 8U);
        const std::uint64_t metadata_offset = read_u64_le(sce_header, 16U);
        if (version != kSceVersion || flags != kVitaSceFlags) {
            result.error = PupError::InvalidSceHeader;
            result.message = failure_message(result.error);
            return result;
        }
        if (metadata_offset < kSceHeaderMinimum ||
            metadata_offset > kMaximumSceHeader ||
            metadata_offset > entry_size ||
            entry_size - metadata_offset < 5U) {
            result.error = PupError::InvalidSceHeaderLength;
            result.message = failure_message(result.error);
            return result;
        }

        std::array<std::uint8_t, 1U> type_byte{};
        if (!read_at(input, entry_offset + metadata_offset + 4U,
                     type_byte.data(), type_byte.size())) {
            result.error = PupError::InvalidSceHeaderLength;
            result.message = failure_message(result.error);
            return result;
        }

        const std::uint8_t type_id = type_byte[0U];
        if (type_id >= 0x1CU)
            continue;

        result.partitions.push_back(PupPartition{
            type_id, partition_name(type_id), entry_id, entry_offset, entry_size
        });
        if (is_main_partition(type_id)) ++main_count;
        else if (type_id == 0x17U) ++font_count;
        else if (type_id == 0x18U) ++preinst_count;
    }

    const unsigned category_count = (main_count > 0U ? 1U : 0U) +
                                    (preinst_count > 0U ? 1U : 0U) +
                                    (font_count > 0U ? 1U : 0U);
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
                     " from " + std::to_string(result.partitions.size()) +
                     " recognized firmware partition(s)";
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

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string suffix = ".stage-" + std::to_string(stamp);
    const std::filesystem::path temporary = destination.string() + suffix;
    const std::filesystem::path backup = destination.string() + ".backup-" + std::to_string(stamp);

    ec.clear();
    std::filesystem::copy_file(source, temporary,
                               std::filesystem::copy_options::none, ec);
    if (ec) {
        result.error = PupError::CopyFailure;
        result.message = failure_message(result.error) + ": " + ec.message();
        return result;
    }

    const PupInspection staged = inspector.inspect(temporary);
    if (!staged || staged.kind != result.inspection.kind ||
        staged.file_size != result.inspection.file_size ||
        staged.partitions.size() != result.inspection.partitions.size()) {
        std::filesystem::remove(temporary, ec);
        result.error = PupError::VerificationFailure;
        result.message = failure_message(result.error);
        return result;
    }

    bool backed_up = false;
    ec.clear();
    if (std::filesystem::exists(destination, ec) && !ec) {
        std::filesystem::rename(destination, backup, ec);
        if (ec) {
            std::filesystem::remove(temporary, ec);
            result.error = PupError::DestinationError;
            result.message = failure_message(result.error) + ": could not preserve existing package";
            return result;
        }
        backed_up = true;
    } else if (ec) {
        std::filesystem::remove(temporary, ec);
        result.error = PupError::DestinationError;
        result.message = failure_message(result.error) + ": " + ec.message();
        return result;
    }

    ec.clear();
    std::filesystem::rename(temporary, destination, ec);
    if (ec) {
        const std::string rename_error = ec.message();
        if (backed_up) {
            std::error_code restore_error;
            std::filesystem::rename(backup, destination, restore_error);
        }
        std::filesystem::remove(temporary, ec);
        result.error = PupError::DestinationError;
        result.message = failure_message(result.error) + ": " + rename_error;
        return result;
    }

    if (backed_up) {
        std::error_code cleanup_error;
        std::filesystem::remove(backup, cleanup_error);
    }

    const PupInspection final_check = inspector.inspect(destination);
    if (!final_check || final_check.kind != result.inspection.kind ||
        final_check.file_size != result.inspection.file_size) {
        result.error = PupError::VerificationFailure;
        result.message = failure_message(result.error);
        return result;
    }

    result.error = PupError::None;
    result.stored_path = destination;
    result.message = "Imported " + std::string(pup_package_kind_name(final_check.kind)) +
                     " package";
    result.inspection = final_check;
    return result;
}

} // namespace vitabru::firmware
