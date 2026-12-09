#pragma once

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace vitabru::firmware {

enum class PupPackageKind : std::uint8_t {
    Unknown,
    MainFirmware,
    PreinstalledPackage,
    FontPackage,
    CombinedFirmware
};

enum class PupError : std::uint8_t {
    None,
    OpenFailed,
    FileTooSmall,
    InvalidMagic,
    InvalidEntryCount,
    InvalidEntryTable,
    InvalidEntryRange,
    InvalidSceHeader,
    InvalidSceHeaderLength,
    InvalidSpkgHeader,
    SpkgPartitionMismatch,
    NoRecognizedPartitions,
    PackageKindMismatch,
    DestinationError,
    CopyFailure,
    VerificationFailure,
    DecoderUnavailable,
    DecodeFailure,
    PartitionImageInvalid,
    PartitionImageTooLarge,
    TransactionFailure,
    RollbackFailure,
    SpkgPartSequenceInvalid,
    SpkgFinalSizeMismatch,
    OverlappingEntryRanges,
    EntryExtractionTooLarge,
    EntryExtractionFailed,
    EntryDestinationConflict,
    EntryVerificationFailure
};

struct SpkgHeaderInfo {
    std::uint32_t package_type{};
    std::uint32_t flags{};
    std::uint64_t update_version{};
    std::uint64_t final_size{};
    std::uint64_t decrypted_size{};
    std::uint64_t package_offset{};
    std::uint64_t package_size{};
    std::uint64_t part_index{};
    std::uint64_t part_count{};
};

struct PupPartition {
    std::uint32_t table_index{};
    std::uint8_t type_id{};
    std::string name;
    std::uint64_t entry_id{};
    std::uint64_t offset{};
    std::uint64_t size{};
    std::uint8_t sce_platform{};
    std::uint8_t sce_key_revision{};
    std::uint16_t sce_type{};
    std::uint32_t sce_metadata_offset{};
    std::uint64_t sce_header_length{};
    std::uint64_t sce_data_length{};
    SpkgHeaderInfo spkg{};
};

struct PupEntryRecord {
    std::uint32_t table_index{};
    std::uint64_t entry_id{};
    std::uint64_t offset{};
    std::uint64_t size{};
};

struct PupInspection {
    PupError error{PupError::None};
    PupPackageKind kind{PupPackageKind::Unknown};
    std::filesystem::path source_path;
    std::uint64_t file_size{};
    std::uint32_t pup_version{};
    std::uint32_t firmware_version{};
    std::uint32_t build_number{};
    std::uint32_t entry_count{};
    std::vector<PupEntryRecord> entries;
    std::vector<PupPartition> partitions;
    std::string message;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == PupError::None;
    }
};

struct PupImportResult {
    PupError error{PupError::None};
    PupInspection inspection;
    std::filesystem::path stored_path;
    std::string message;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == PupError::None && !stored_path.empty();
    }
};

class PupPackageInspector final {
public:
    [[nodiscard]] PupInspection inspect(const std::filesystem::path& path) const;
};

struct PupEntryExtractConfig {
    std::uint64_t maximum_entry_size{1ULL * 1024ULL * 1024ULL * 1024ULL};
    std::uint64_t maximum_total_size{8ULL * 1024ULL * 1024ULL * 1024ULL};
};

struct PupExtractedEntry {
    PupEntryRecord record;
    std::filesystem::path file_path;
    std::uint32_t crc32{};
};

struct PupEntryExtractionResult {
    PupError error{PupError::None};
    PupInspection inspection;
    std::filesystem::path extracted_directory;
    std::vector<PupExtractedEntry> extracted_entries;
    std::string message;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == PupError::None && !extracted_directory.empty() &&
            extracted_entries.size() == inspection.entries.size();
    }
};

// Exports the exact raw bytes of every SCEUF entry. Filenames are generated
// from numeric table metadata; PUP contents are never used as filesystem paths.
class PupEntryExtractor final {
public:
    explicit PupEntryExtractor(PupEntryExtractConfig config = {});
    [[nodiscard]] PupEntryExtractionResult extract(
        const std::filesystem::path& pup_path,
        const std::filesystem::path& destination_directory) const;

private:
    PupEntryExtractConfig config_;
};

class FirmwarePackageStore final {
public:
    explicit FirmwarePackageStore(std::filesystem::path package_directory);

    // Stores the original PUP in a canonical slot. Importing does not decrypt
    // encrypted SCE/SPKG payloads or claim that firmware is installed.
    [[nodiscard]] PupImportResult import_file(
        const std::filesystem::path& source,
        std::optional<PupPackageKind> expected_kind = std::nullopt) const;

    [[nodiscard]] std::filesystem::path path_for(PupPackageKind kind) const;

private:
    std::filesystem::path package_directory_;
};

// Platform crypto is injected here. The decoder must decrypt/authenticate the
// SCE metadata and segments, decompress them, and return one plaintext image
// fragment. This repository intentionally embeds no Sony firmware keys.
class ISceSpkgDecoder {
public:
    virtual ~ISceSpkgDecoder() = default;
    [[nodiscard]] virtual bool decode_partition_chunk(
        const std::filesystem::path& pup_path,
        const PupPartition& partition,
        std::ostream& plaintext,
        std::string& error_message) const = 0;
};

struct FirmwareInstallConfig {
    std::uint64_t maximum_partition_size{2ULL * 1024ULL * 1024ULL * 1024ULL};
};

struct FirmwareInstallResult {
    PupError error{PupError::None};
    PupPackageKind kind{PupPackageKind::Unknown};
    std::filesystem::path installed_directory;
    std::vector<std::filesystem::path> installed_images;
    std::vector<std::string> skipped_components;
    std::string message;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == PupError::None && !installed_images.empty();
    }
};

class PupFirmwareInstaller final {
public:
    explicit PupFirmwareInstaller(FirmwareInstallConfig config = {});
    [[nodiscard]] FirmwareInstallResult install(
        const std::filesystem::path& pup_path,
        const std::filesystem::path& destination_directory,
        const ISceSpkgDecoder& decoder) const;
private:
    FirmwareInstallConfig config_;
};

[[nodiscard]] const char* pup_package_kind_name(PupPackageKind kind) noexcept;
[[nodiscard]] const char* pup_error_name(PupError error) noexcept;

} // namespace vitabru::firmware
