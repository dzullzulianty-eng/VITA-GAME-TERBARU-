#pragma once

#include <cstdint>
#include <filesystem>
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
    NoRecognizedPartitions,
    PackageKindMismatch,
    DestinationError,
    CopyFailure,
    VerificationFailure
};

struct PupPartition {
    std::uint8_t type_id{};
    std::string name;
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

class FirmwarePackageStore final {
public:
    explicit FirmwarePackageStore(std::filesystem::path package_directory);

    // Copies the original PUP into a canonical slot. It does not decrypt or
    // extract firmware partitions; that is a separate installation stage.
    [[nodiscard]] PupImportResult import_file(
        const std::filesystem::path& source,
        std::optional<PupPackageKind> expected_kind = std::nullopt) const;

    [[nodiscard]] std::filesystem::path path_for(PupPackageKind kind) const;

private:
    std::filesystem::path package_directory_;
};

[[nodiscard]] const char* pup_package_kind_name(PupPackageKind kind) noexcept;
[[nodiscard]] const char* pup_error_name(PupError error) noexcept;

} // namespace vitabru::firmware
