#pragma once

#include "vitabru/armv7/application.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace vitabru::armv7 {

enum class VitaArchiveError : std::uint8_t {
    None,
    InvalidConfiguration,
    ArchiveNotRegular,
    ArchiveTooLarge,
    ArchiveReadFailure,
    InvalidZip,
    MultiDiskUnsupported,
    Zip64Unsupported,
    TooManyEntries,
    UnsupportedFlags,
    EncryptedEntry,
    UnsupportedCompression,
    InvalidEntryPath,
    DuplicateEntry,
    SymlinkEntry,
    EntryTooLarge,
    ExpansionLimitExceeded,
    CompressionRatioExceeded,
    CorruptEntry,
    CrcMismatch,
    MissingApplication,
    AmbiguousApplications,
    InvalidApplication,
    DestinationInvalid,
    DestinationExists,
    IoFailure
};

struct VitaArchiveConfig {
    ApplicationDiscoveryConfig discovery{};
    std::uint64_t maximum_archive_bytes{4ULL * 1024ULL * 1024ULL * 1024ULL};
    std::uint64_t maximum_total_uncompressed_bytes{8ULL * 1024ULL * 1024ULL * 1024ULL};
    std::uint64_t maximum_entry_uncompressed_bytes{2ULL * 1024ULL * 1024ULL * 1024ULL};
    std::size_t maximum_entries{100000U};
    std::size_t maximum_path_bytes{1024U};
    std::uint32_t maximum_compression_ratio{1000U};
    std::uint32_t maximum_central_directory_bytes{64U * 1024U * 1024U};
};

struct VitaArchiveInstallResult {
    VitaArchiveError error{VitaArchiveError::None};
    std::string message{};
    std::filesystem::path installed_root{};
    std::filesystem::path application_root{};
    VitaApplicationMetadata application{};
    std::size_t extracted_entries{};
    std::uint64_t extracted_bytes{};

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == VitaArchiveError::None;
    }
};

class VitaArchiveInstaller final {
public:
    // Installs ZIP/VPK containers holding one already-readable Vita application.
    // Retail encrypted PKG/SELF content is intentionally not decrypted.
    [[nodiscard]] static VitaArchiveInstallResult install(
        const std::filesystem::path& archive,
        const std::filesystem::path& installation_root,
        VitaArchiveConfig config = {});
};

[[nodiscard]] const char* vita_archive_error_name(VitaArchiveError) noexcept;

} // namespace vitabru::armv7
