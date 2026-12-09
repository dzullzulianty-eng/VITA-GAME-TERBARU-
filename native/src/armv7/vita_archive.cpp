#include "vitabru/armv7/vita_archive.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <zlib.h>

namespace vitabru::armv7 {
namespace {
constexpr std::uint32_t kEndSignature = 0x06054B50U;
constexpr std::uint32_t kCentralSignature = 0x02014B50U;
constexpr std::uint32_t kLocalSignature = 0x04034B50U;
constexpr std::uint32_t kDescriptorSignature = 0x08074B50U;
constexpr std::uint16_t kZip64Extra = 0x0001U;
constexpr std::uint64_t kMaxClassicZipOffset = 0xFFFFFFFFULL;
constexpr std::size_t kEndRecordBytes = 22U;
constexpr std::size_t kMaxCommentBytes = 65535U;
constexpr std::size_t kIoChunkBytes = 64U * 1024U;

struct ZipEntry {
    std::string name{};
    std::filesystem::path relative_path{};
    std::string collision_key{};
    std::uint16_t flags{};
    std::uint16_t method{};
    std::uint32_t crc{};
    std::uint32_t compressed_size{};
    std::uint32_t uncompressed_size{};
    std::uint32_t local_offset{};
    std::uint64_t data_offset{};
    std::uint64_t record_end{};
    bool directory{false};
};

struct Failure {
    VitaArchiveError error;
    std::string message;
};

struct DirectoryRecord {
    std::uint16_t entry_count{};
    std::uint32_t size{};
    std::uint32_t offset{};
};

[[nodiscard]] VitaArchiveInstallResult fail(VitaArchiveError error, std::string message) {
    VitaArchiveInstallResult result;
    result.error = error;
    result.message = std::move(message);
    return result;
}

[[nodiscard]] bool range_valid(std::uint64_t offset, std::uint64_t size,
                               std::uint64_t total) noexcept {
    return offset <= total && size <= total - offset;
}

[[nodiscard]] std::uint16_t read_u16(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint16_t>(bytes[0]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[1]) << 8U);
}

[[nodiscard]] std::uint32_t read_u32(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint32_t>(bytes[0]) |
           (static_cast<std::uint32_t>(bytes[1]) << 8U) |
           (static_cast<std::uint32_t>(bytes[2]) << 16U) |
           (static_cast<std::uint32_t>(bytes[3]) << 24U);
}

[[nodiscard]] bool read_exact_at(std::ifstream& input, std::uint64_t file_size,
                                 std::uint64_t offset, std::uint8_t* output,
                                 std::size_t count) {
    if (!range_valid(offset, count, file_size) ||
        offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()) ||
        count > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
        return false;
    }
    input.clear();
    input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!input) return false;
    if (count == 0U) return true;
    input.read(reinterpret_cast<char*>(output), static_cast<std::streamsize>(count));
    return input.good() || input.gcount() == static_cast<std::streamsize>(count);
}

[[nodiscard]] bool valid_utf8(std::string_view value) noexcept {
    std::size_t i = 0U;
    while (i < value.size()) {
        const auto c = static_cast<std::uint8_t>(value[i]);
        if (c <= 0x7FU) {
            ++i;
            continue;
        }
        std::size_t length = 0U;
        std::uint32_t codepoint = 0U;
        if (c >= 0xC2U && c <= 0xDFU) {
            length = 2U; codepoint = c & 0x1FU;
        } else if (c >= 0xE0U && c <= 0xEFU) {
            length = 3U; codepoint = c & 0x0FU;
        } else if (c >= 0xF0U && c <= 0xF4U) {
            length = 4U; codepoint = c & 0x07U;
        } else {
            return false;
        }
        if (length > value.size() - i) return false;
        for (std::size_t j = 1U; j < length; ++j) {
            const auto next = static_cast<std::uint8_t>(value[i + j]);
            if ((next & 0xC0U) != 0x80U) return false;
            codepoint = (codepoint << 6U) | (next & 0x3FU);
        }
        if ((length == 2U && codepoint < 0x80U) ||
            (length == 3U && codepoint < 0x800U) ||
            (length == 4U && codepoint < 0x10000U) ||
            codepoint > 0x10FFFFU ||
            (codepoint >= 0xD800U && codepoint <= 0xDFFFU)) {
            return false;
        }
        i += length;
    }
    return true;
}

[[nodiscard]] std::string ascii_collision_key(std::string value) {
    for (char& c : value) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= static_cast<unsigned char>('A') &&
            byte <= static_cast<unsigned char>('Z')) {
            c = static_cast<char>(byte - static_cast<unsigned char>('A') +
                                  static_cast<unsigned char>('a'));
        }
    }
    return value;
}

[[nodiscard]] std::filesystem::path validate_entry_path(
    const std::string& name, std::size_t maximum_bytes, bool directory,
    std::string& collision_key) {
    if (name.empty() || name.size() > maximum_bytes ||
        name.front() == '/' || name.front() == '\\' ||
        name.find('\\') != std::string::npos || name.find(':') != std::string::npos ||
        !valid_utf8(name)) {
        throw Failure{VitaArchiveError::InvalidEntryPath,
                      "ZIP entry path is empty, too long, non-UTF-8, absolute, or uses forbidden separators"};
    }
    for (const unsigned char c : name) {
        if (c < 0x20U || c == 0x7FU) {
            throw Failure{VitaArchiveError::InvalidEntryPath,
                          "ZIP entry path contains a control character"};
        }
    }

    std::string normalized = name;
    if (directory && !normalized.empty() && normalized.back() == '/') {
        normalized.pop_back();
    }
    if (normalized.empty() || normalized.back() == '/' ||
        normalized.find("//") != std::string::npos) {
        throw Failure{VitaArchiveError::InvalidEntryPath,
                      "ZIP entry path contains an empty path component"};
    }

    std::size_t start = 0U;
    while (start < normalized.size()) {
        const std::size_t end = normalized.find('/', start);
        const std::size_t length = (end == std::string::npos ? normalized.size() : end) - start;
        const std::string_view component(normalized.data() + start, length);
        if (component.empty() || component == "." || component == "..") {
            throw Failure{VitaArchiveError::InvalidEntryPath,
                          "ZIP entry path contains a dot or parent-directory component"};
        }
        start = end == std::string::npos ? normalized.size() : end + 1U;
    }

    collision_key = ascii_collision_key(normalized);
    return std::filesystem::u8path(normalized);
}

[[nodiscard]] bool has_zip64_extra(const std::uint8_t* bytes, std::size_t length) {
    std::size_t cursor = 0U;
    while (cursor < length) {
        if (length - cursor < 4U) {
            throw Failure{VitaArchiveError::InvalidZip, "Malformed ZIP extra-field header"};
        }
        const std::uint16_t identifier = read_u16(bytes + cursor);
        const std::uint16_t field_size = read_u16(bytes + cursor + 2U);
        cursor += 4U;
        if (field_size > length - cursor) {
            throw Failure{VitaArchiveError::InvalidZip, "ZIP extra-field size exceeds its record"};
        }
        if (identifier == kZip64Extra) return true;
        cursor += field_size;
    }
    return false;
}

[[nodiscard]] DirectoryRecord find_end_record(std::ifstream& input, std::uint64_t file_size,
                                               const VitaArchiveConfig& config,
                                               std::uint64_t& end_offset) {
    if (file_size < kEndRecordBytes) {
        throw Failure{VitaArchiveError::InvalidZip, "Archive is shorter than a ZIP end record"};
    }
    const std::uint64_t tail_size = std::min<std::uint64_t>(
        file_size, kEndRecordBytes + kMaxCommentBytes);
    const std::uint64_t tail_offset = file_size - tail_size;
    std::vector<std::uint8_t> tail(static_cast<std::size_t>(tail_size));
    if (!read_exact_at(input, file_size, tail_offset, tail.data(), tail.size())) {
        throw Failure{VitaArchiveError::ArchiveReadFailure, "Could not read ZIP end-record search window"};
    }

    std::optional<std::size_t> found;
    if (tail.size() >= kEndRecordBytes) {
        for (std::size_t position = tail.size() - kEndRecordBytes + 1U;
             position-- > 0U;) {
            if (read_u32(tail.data() + position) != kEndSignature) continue;
            const std::uint16_t comment_length = read_u16(tail.data() + position + 20U);
            if (position + kEndRecordBytes + comment_length == tail.size()) {
                found = position;
                break;
            }
        }
    }
    if (!found.has_value()) {
        throw Failure{VitaArchiveError::InvalidZip, "ZIP end-of-central-directory record was not found"};
    }

    const std::uint8_t* record = tail.data() + *found;
    const std::uint16_t disk_number = read_u16(record + 4U);
    const std::uint16_t central_disk = read_u16(record + 6U);
    const std::uint16_t entries_on_disk = read_u16(record + 8U);
    const std::uint16_t total_entries = read_u16(record + 10U);
    const std::uint32_t central_size = read_u32(record + 12U);
    const std::uint32_t central_offset = read_u32(record + 16U);

    if (disk_number != 0U || central_disk != 0U || entries_on_disk != total_entries) {
        throw Failure{VitaArchiveError::MultiDiskUnsupported,
                      "Multi-disk ZIP archives are not supported"};
    }
    if (total_entries == 0xFFFFU || central_size == 0xFFFFFFFFU ||
        central_offset == 0xFFFFFFFFU) {
        throw Failure{VitaArchiveError::Zip64Unsupported, "ZIP64 archives are not supported in this stage"};
    }
    if (total_entries == 0U || total_entries > config.maximum_entries) {
        throw Failure{VitaArchiveError::TooManyEntries,
                      "ZIP central directory entry count is empty or exceeds the configured limit"};
    }
    if (central_size > config.maximum_central_directory_bytes) {
        throw Failure{VitaArchiveError::InvalidZip,
                      "ZIP central directory exceeds the configured metadata limit"};
    }

    end_offset = tail_offset + *found;
    if (!range_valid(central_offset, central_size, end_offset) ||
        static_cast<std::uint64_t>(central_offset) + central_size != end_offset) {
        throw Failure{VitaArchiveError::InvalidZip,
                      "ZIP central directory range does not end at the end record"};
    }
    return {total_entries, central_size, central_offset};
}

[[nodiscard]] std::vector<ZipEntry> parse_central_directory(
    std::ifstream& input, std::uint64_t file_size, const DirectoryRecord& directory,
    std::uint64_t end_offset, const VitaArchiveConfig& config) {
    std::vector<std::uint8_t> bytes(directory.size);
    if (!read_exact_at(input, file_size, directory.offset, bytes.data(), bytes.size())) {
        throw Failure{VitaArchiveError::ArchiveReadFailure, "Could not read ZIP central directory"};
    }

    std::vector<ZipEntry> entries;
    entries.reserve(directory.entry_count);
    std::set<std::string> names;
    std::size_t cursor = 0U;
    std::uint64_t total_uncompressed = 0U;

    for (std::uint16_t index = 0U; index < directory.entry_count; ++index) {
        if (bytes.size() - cursor < 46U ||
            read_u32(bytes.data() + cursor) != kCentralSignature) {
            throw Failure{VitaArchiveError::InvalidZip, "Malformed ZIP central directory entry"};
        }
        const std::uint8_t* record = bytes.data() + cursor;
        const std::uint16_t made_by = read_u16(record + 4U);
        const std::uint16_t flags = read_u16(record + 8U);
        const std::uint16_t method = read_u16(record + 10U);
        const std::uint32_t crc = read_u32(record + 16U);
        const std::uint32_t compressed_size = read_u32(record + 20U);
        const std::uint32_t uncompressed_size = read_u32(record + 24U);
        const std::uint16_t name_length = read_u16(record + 28U);
        const std::uint16_t extra_length = read_u16(record + 30U);
        const std::uint16_t comment_length = read_u16(record + 32U);
        const std::uint16_t disk_start = read_u16(record + 34U);
        const std::uint32_t external_attributes = read_u32(record + 38U);
        const std::uint32_t local_offset = read_u32(record + 42U);
        const std::uint64_t full_length = 46ULL + name_length + extra_length + comment_length;

        if (!range_valid(cursor, full_length, bytes.size())) {
            throw Failure{VitaArchiveError::InvalidZip, "Central directory variable fields are out of range"};
        }
        if (disk_start != 0U) {
            throw Failure{VitaArchiveError::MultiDiskUnsupported,
                          "ZIP entry references another disk"};
        }
        if (compressed_size == 0xFFFFFFFFU || uncompressed_size == 0xFFFFFFFFU ||
            local_offset == 0xFFFFFFFFU) {
            throw Failure{VitaArchiveError::Zip64Unsupported,
                          "ZIP64 entry sizes and offsets are not supported"};
        }
        if ((flags & 0x0001U) != 0U || (flags & 0x0040U) != 0U ||
            (flags & 0x2000U) != 0U) {
            throw Failure{VitaArchiveError::EncryptedEntry,
                          "Encrypted or masked ZIP entries are not accepted"};
        }
        const std::uint16_t allowed_flags = static_cast<std::uint16_t>(
            0x0808U | (method == 8U ? 0x0006U : 0U));
        if ((flags & static_cast<std::uint16_t>(~allowed_flags)) != 0U) {
            throw Failure{VitaArchiveError::UnsupportedFlags,
                          "ZIP entry uses unsupported general-purpose flags"};
        }
        if (method != 0U && method != 8U) {
            throw Failure{VitaArchiveError::UnsupportedCompression,
                          "Only stored and raw DEFLATE ZIP entries are supported"};
        }
        if (method == 0U && (flags & 0x0006U) != 0U) {
            throw Failure{VitaArchiveError::UnsupportedFlags,
                          "Stored ZIP entries must not carry DEFLATE option flags"};
        }
        if (uncompressed_size > config.maximum_entry_uncompressed_bytes) {
            throw Failure{VitaArchiveError::EntryTooLarge,
                          "ZIP entry exceeds the configured uncompressed file-size limit"};
        }
        if (uncompressed_size > config.maximum_total_uncompressed_bytes -
                                std::min(total_uncompressed, config.maximum_total_uncompressed_bytes)) {
            throw Failure{VitaArchiveError::ExpansionLimitExceeded,
                          "ZIP archive exceeds the total uncompressed-size limit"};
        }
        total_uncompressed += uncompressed_size;
        if (uncompressed_size != 0U) {
            if (compressed_size == 0U ||
                static_cast<std::uint64_t>(uncompressed_size) >
                    static_cast<std::uint64_t>(compressed_size) * config.maximum_compression_ratio) {
                throw Failure{VitaArchiveError::CompressionRatioExceeded,
                              "ZIP entry exceeds the configured compression-ratio limit"};
            }
        }
        if (method == 0U && compressed_size != uncompressed_size) {
            throw Failure{VitaArchiveError::InvalidZip,
                          "Stored ZIP entry has different compressed and uncompressed sizes"};
        }

        const std::string name(reinterpret_cast<const char*>(record + 46U), name_length);
        if ((flags & 0x0800U) == 0U &&
            std::any_of(name.begin(), name.end(), [](unsigned char c) { return c >= 0x80U; })) {
            throw Failure{VitaArchiveError::InvalidEntryPath,
                          "Non-ASCII ZIP paths must explicitly declare UTF-8 encoding"};
        }
        const std::uint8_t* extra = record + 46U + name_length;
        if (has_zip64_extra(extra, extra_length)) {
            throw Failure{VitaArchiveError::Zip64Unsupported,
                          "ZIP64 extra fields are not supported"};
        }

        const unsigned host_system = made_by >> 8U;
        const std::uint32_t unix_mode = external_attributes >> 16U;
        const std::uint32_t unix_type = unix_mode & 0170000U;
        if (host_system == 3U && unix_type == 0120000U) {
            throw Failure{VitaArchiveError::SymlinkEntry, "Symbolic-link ZIP entries are not accepted"};
        }
        if (host_system == 3U && unix_type != 0U &&
            unix_type != 0100000U && unix_type != 0040000U) {
            throw Failure{VitaArchiveError::InvalidEntryPath,
                          "ZIP archive contains a non-regular special file"};
        }

        const bool trailing_slash = !name.empty() && name.back() == '/';
        const bool dos_directory = (external_attributes & 0x10U) != 0U;
        const bool unix_directory = host_system == 3U && unix_type == 0040000U;
        const bool is_directory = trailing_slash || dos_directory || unix_directory;
        if (is_directory &&
            (uncompressed_size != 0U || compressed_size != 0U || crc != 0U)) {
            throw Failure{VitaArchiveError::InvalidZip,
                          "Directory ZIP entries must not contain compressed or uncompressed payload data"};
        }
        if (!is_directory && host_system == 3U && unix_type == 0040000U) {
            throw Failure{VitaArchiveError::InvalidZip, "Invalid ZIP directory metadata"};
        }

        std::string collision_key;
        std::filesystem::path relative = validate_entry_path(
            name, config.maximum_path_bytes, is_directory, collision_key);
        if (!names.insert(collision_key).second) {
            throw Failure{VitaArchiveError::DuplicateEntry,
                          "ZIP archive contains duplicate or case-colliding entry paths"};
        }

        ZipEntry entry;
        entry.name = name;
        entry.relative_path = std::move(relative);
        entry.collision_key = std::move(collision_key);
        entry.flags = flags;
        entry.method = method;
        entry.crc = crc;
        entry.compressed_size = compressed_size;
        entry.uncompressed_size = uncompressed_size;
        entry.local_offset = local_offset;
        entry.directory = is_directory;
        entries.push_back(std::move(entry));
        cursor += static_cast<std::size_t>(full_length);
    }

    if (cursor != bytes.size()) {
        throw Failure{VitaArchiveError::InvalidZip,
                      "Central directory contains trailing or unaccounted records"};
    }

    for (const ZipEntry& entry : entries) {
        std::size_t slash = entry.collision_key.find('/');
        while (slash != std::string::npos) {
            const std::string ancestor = entry.collision_key.substr(0U, slash);
            const auto found = std::find_if(entries.begin(), entries.end(),
                [&ancestor](const ZipEntry& candidate) {
                    return candidate.collision_key == ancestor;
                });
            if (found != entries.end() && !found->directory) {
                throw Failure{VitaArchiveError::InvalidEntryPath,
                              "A ZIP file entry is also used as a parent directory"};
            }
            slash = entry.collision_key.find('/', slash + 1U);
        }
    }

    (void)end_offset;
    return entries;
}

void validate_local_records(std::ifstream& input, std::uint64_t file_size,
                            std::uint64_t central_offset, std::vector<ZipEntry>& entries) {
    std::vector<std::pair<std::uint64_t, std::uint64_t>> local_ranges;
    local_ranges.reserve(entries.size());

    for (ZipEntry& entry : entries) {
        std::array<std::uint8_t, 30U> local{};
        if (!read_exact_at(input, file_size, entry.local_offset, local.data(), local.size()) ||
            read_u32(local.data()) != kLocalSignature) {
            throw Failure{VitaArchiveError::InvalidZip, "ZIP local file header is missing or truncated"};
        }
        const std::uint16_t local_flags = read_u16(local.data() + 6U);
        const std::uint16_t local_method = read_u16(local.data() + 8U);
        const std::uint32_t local_crc = read_u32(local.data() + 14U);
        const std::uint32_t local_compressed = read_u32(local.data() + 18U);
        const std::uint32_t local_uncompressed = read_u32(local.data() + 22U);
        const std::uint16_t name_length = read_u16(local.data() + 26U);
        const std::uint16_t extra_length = read_u16(local.data() + 28U);
        if (local_flags != entry.flags || local_method != entry.method) {
            throw Failure{VitaArchiveError::InvalidZip,
                          "Local and central ZIP flags or compression methods disagree"};
        }
        if (local_compressed == 0xFFFFFFFFU || local_uncompressed == 0xFFFFFFFFU) {
            throw Failure{VitaArchiveError::Zip64Unsupported, "ZIP64 local header is not supported"};
        }

        std::vector<std::uint8_t> variable(static_cast<std::size_t>(name_length) + extra_length);
        const std::uint64_t variable_offset = static_cast<std::uint64_t>(entry.local_offset) + local.size();
        if (!read_exact_at(input, file_size, variable_offset, variable.data(), variable.size())) {
            throw Failure{VitaArchiveError::InvalidZip, "ZIP local header name or extra field is truncated"};
        }
        const std::string local_name(reinterpret_cast<const char*>(variable.data()), name_length);
        if (local_name != entry.name) {
            throw Failure{VitaArchiveError::InvalidZip,
                          "Local and central ZIP entry names disagree"};
        }
        if (has_zip64_extra(variable.data() + name_length, extra_length)) {
            throw Failure{VitaArchiveError::Zip64Unsupported, "ZIP64 local extra field is not supported"};
        }

        const bool descriptor = (entry.flags & 0x0008U) != 0U;
        if (!descriptor && (local_crc != entry.crc ||
                            local_compressed != entry.compressed_size ||
                            local_uncompressed != entry.uncompressed_size)) {
            throw Failure{VitaArchiveError::InvalidZip,
                          "Local ZIP CRC or size fields disagree with the central directory"};
        }
        if (descriptor && ((local_crc != 0U && local_crc != entry.crc) ||
                           (local_compressed != 0U && local_compressed != entry.compressed_size) ||
                           (local_uncompressed != 0U && local_uncompressed != entry.uncompressed_size))) {
            throw Failure{VitaArchiveError::InvalidZip,
                          "ZIP data-descriptor local fields disagree with central metadata"};
        }

        entry.data_offset = variable_offset + variable.size();
        if (!range_valid(entry.data_offset, entry.compressed_size, central_offset)) {
            throw Failure{VitaArchiveError::InvalidZip,
                          "ZIP entry payload overlaps or extends into the central directory"};
        }
        entry.record_end = entry.data_offset + entry.compressed_size;
        if (descriptor) {
            std::array<std::uint8_t, 16U> descriptor_bytes{};
            if (!read_exact_at(input, file_size, entry.record_end,
                               descriptor_bytes.data(), 12U)) {
                throw Failure{VitaArchiveError::InvalidZip, "ZIP data descriptor is truncated"};
            }
            std::size_t offset = 0U;
            std::size_t length = 12U;
            if (read_u32(descriptor_bytes.data()) == kDescriptorSignature) {
                if (!read_exact_at(input, file_size, entry.record_end,
                                   descriptor_bytes.data(), descriptor_bytes.size())) {
                    throw Failure{VitaArchiveError::InvalidZip, "Signed ZIP data descriptor is truncated"};
                }
                offset = 4U;
                length = 16U;
            }
            if (read_u32(descriptor_bytes.data() + offset) != entry.crc ||
                read_u32(descriptor_bytes.data() + offset + 4U) != entry.compressed_size ||
                read_u32(descriptor_bytes.data() + offset + 8U) != entry.uncompressed_size) {
                throw Failure{VitaArchiveError::InvalidZip,
                              "ZIP data descriptor disagrees with central directory metadata"};
            }
            entry.record_end += length;
        }
        if (entry.record_end > central_offset) {
            throw Failure{VitaArchiveError::InvalidZip,
                          "ZIP local record extends into the central directory"};
        }
        local_ranges.emplace_back(entry.local_offset, entry.record_end);
    }

    std::sort(local_ranges.begin(), local_ranges.end());
    for (std::size_t i = 1U; i < local_ranges.size(); ++i) {
        if (local_ranges[i].first < local_ranges[i - 1U].second) {
            throw Failure{VitaArchiveError::InvalidZip,
                          "ZIP local file records overlap each other"};
        }
    }
}

[[nodiscard]] bool path_is_within(const std::filesystem::path& root,
                                  const std::filesystem::path& candidate) {
    auto root_it = root.begin();
    auto candidate_it = candidate.begin();
    for (; root_it != root.end(); ++root_it, ++candidate_it) {
        if (candidate_it == candidate.end() || *root_it != *candidate_it) return false;
    }
    return true;
}

class StagingDirectory final {
public:
    explicit StagingDirectory(std::filesystem::path path) : path_(std::move(path)) {}
    ~StagingDirectory() {
        if (!path_.empty()) {
            std::error_code ignored;
            std::filesystem::remove_all(path_, ignored);
        }
    }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
    void moved() noexcept { path_.clear(); }
private:
    std::filesystem::path path_;
};

[[nodiscard]] std::filesystem::path create_staging_directory(
    const std::filesystem::path& root) {
    static std::atomic_uint64_t sequence{0U};
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    for (unsigned attempt = 0U; attempt < 64U; ++attempt) {
        const auto id = sequence.fetch_add(1U, std::memory_order_relaxed);
        const auto path = root / (".vitabru-import-" + std::to_string(ticks) + "-" + std::to_string(id));
        std::error_code ec;
        if (std::filesystem::create_directory(path, ec)) return path;
        if (ec && ec != std::errc::file_exists) {
            throw Failure{VitaArchiveError::IoFailure,
                          "Could not create package staging directory: " + ec.message()};
        }
    }
    throw Failure{VitaArchiveError::IoFailure, "Could not reserve a unique package staging directory"};
}

void write_output(std::ofstream& output, const std::uint8_t* bytes, std::size_t count,
                  std::uint64_t& produced, std::uint64_t expected, uLong& crc) {
    if (count > expected - std::min(produced, expected)) {
        throw Failure{VitaArchiveError::CorruptEntry,
                      "ZIP decompressed output exceeds the declared uncompressed size"};
    }
    if (count != 0U) {
        output.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(count));
        if (!output) {
            throw Failure{VitaArchiveError::IoFailure, "Could not write extracted package file"};
        }
        crc = ::crc32(crc, bytes, static_cast<uInt>(count));
        produced += count;
    }
}

void extract_file_entry(std::ifstream& input, std::uint64_t file_size,
                        const ZipEntry& entry, const std::filesystem::path& staging_root,
                        const std::filesystem::path& target) {
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) {
        throw Failure{VitaArchiveError::IoFailure,
                      "Could not create extracted directory: " + ec.message()};
    }
    const auto canonical_parent = std::filesystem::canonical(target.parent_path(), ec);
    if (ec) {
        throw Failure{VitaArchiveError::IoFailure, "Could not resolve extracted parent directory"};
    }
    if (!path_is_within(staging_root, canonical_parent)) {
        throw Failure{VitaArchiveError::InvalidEntryPath,
                      "Extracted parent directory resolves outside the staging root"};
    }

    std::ofstream output(target, std::ios::binary | std::ios::trunc);
    if (!output) {
        throw Failure{VitaArchiveError::IoFailure, "Could not create extracted package file"};
    }

    uLong crc = ::crc32(0L, Z_NULL, 0);
    std::uint64_t produced = 0U;
    if (entry.method == 0U) {
        std::array<std::uint8_t, kIoChunkBytes> buffer{};
        std::uint64_t consumed = 0U;
        while (consumed < entry.compressed_size) {
            const std::size_t chunk = static_cast<std::size_t>(
                std::min<std::uint64_t>(buffer.size(), entry.compressed_size - consumed));
            if (!read_exact_at(input, file_size, entry.data_offset + consumed, buffer.data(), chunk)) {
                throw Failure{VitaArchiveError::ArchiveReadFailure, "Could not read stored ZIP entry payload"};
            }
            write_output(output, buffer.data(), chunk, produced, entry.uncompressed_size, crc);
            consumed += chunk;
        }
    } else {
        z_stream stream{};
        if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
            throw Failure{VitaArchiveError::CorruptEntry, "Could not initialize raw DEFLATE decoder"};
        }
        struct InflateGuard {
            z_stream* stream;
            ~InflateGuard() { (void)inflateEnd(stream); }
        } guard{&stream};

        std::array<std::uint8_t, kIoChunkBytes> input_buffer{};
        std::array<std::uint8_t, kIoChunkBytes> output_buffer{};
        std::uint64_t loaded = 0U;
        bool finished = false;
        while (!finished) {
            if (stream.avail_in == 0U && loaded < entry.compressed_size) {
                const std::size_t chunk = static_cast<std::size_t>(
                    std::min<std::uint64_t>(input_buffer.size(), entry.compressed_size - loaded));
                if (!read_exact_at(input, file_size, entry.data_offset + loaded,
                                   input_buffer.data(), chunk)) {
                    throw Failure{VitaArchiveError::ArchiveReadFailure, "Could not read DEFLATE ZIP payload"};
                }
                stream.next_in = input_buffer.data();
                stream.avail_in = static_cast<uInt>(chunk);
                loaded += chunk;
            }

            stream.next_out = output_buffer.data();
            stream.avail_out = static_cast<uInt>(output_buffer.size());
            const uInt before_in = stream.avail_in;
            const int status = inflate(&stream, Z_NO_FLUSH);
            const std::size_t output_count = output_buffer.size() - stream.avail_out;
            write_output(output, output_buffer.data(), output_count,
                         produced, entry.uncompressed_size, crc);

            if (status == Z_STREAM_END) {
                finished = true;
            } else if (status != Z_OK) {
                throw Failure{VitaArchiveError::CorruptEntry,
                              "DEFLATE stream is invalid or incomplete"};
            } else if (before_in == stream.avail_in && output_count == 0U &&
                       loaded == entry.compressed_size) {
                throw Failure{VitaArchiveError::CorruptEntry,
                              "DEFLATE stream ended without reaching a valid end marker"};
            }
        }
        const std::uint64_t consumed = loaded - stream.avail_in;
        if (consumed != entry.compressed_size) {
            throw Failure{VitaArchiveError::CorruptEntry,
                          "DEFLATE stream leaves trailing compressed data"};
        }
    }

    output.flush();
    if (!output) {
        throw Failure{VitaArchiveError::IoFailure, "Could not flush extracted package file"};
    }
    output.close();
    if (produced != entry.uncompressed_size) {
        throw Failure{VitaArchiveError::CorruptEntry,
                      "Extracted ZIP size differs from central directory metadata"};
    }
    if (static_cast<std::uint32_t>(crc) != entry.crc) {
        throw Failure{VitaArchiveError::CrcMismatch, "Extracted ZIP entry CRC-32 does not match"};
    }
}

[[nodiscard]] std::filesystem::path find_application_root(
    const std::filesystem::path& staging, const ApplicationDiscoveryConfig& discovery_config) {
    std::vector<std::filesystem::path> candidates;
    std::error_code ec;
    std::filesystem::recursive_directory_iterator iterator(
        staging, std::filesystem::directory_options::none, ec);
    const std::filesystem::recursive_directory_iterator end;
    if (ec) {
        throw Failure{VitaArchiveError::IoFailure, "Could not enumerate extracted package"};
    }

    for (; iterator != end; iterator.increment(ec)) {
        if (ec) {
            throw Failure{VitaArchiveError::IoFailure, "Error while enumerating extracted package"};
        }
        const auto status = iterator->symlink_status(ec);
        if (ec) {
            throw Failure{VitaArchiveError::IoFailure, "Could not inspect extracted package entry"};
        }
        if (std::filesystem::is_symlink(status)) {
            throw Failure{VitaArchiveError::InvalidEntryPath,
                          "Unexpected symbolic link appeared in package staging directory"};
        }
        if (!std::filesystem::is_regular_file(status) ||
            iterator->path().filename() != "param.sfo" ||
            iterator->path().parent_path().filename() != "sce_sys") {
            continue;
        }
        candidates.push_back(iterator->path().parent_path().parent_path());
        if (candidates.size() > 1U) {
            throw Failure{VitaArchiveError::AmbiguousApplications,
                          "Archive contains more than one sce_sys/param.sfo application candidate"};
        }
    }
    if (candidates.empty()) {
        throw Failure{VitaArchiveError::MissingApplication,
                      "Archive does not contain sce_sys/param.sfo for an extracted Vita application"};
    }

    const auto discovery = VitaApplicationDiscovery::discover(candidates.front(), discovery_config);
    if (!discovery) {
        throw Failure{VitaArchiveError::InvalidApplication,
                      std::string(application_error_name(discovery.error)) + ": " + discovery.message};
    }
    return candidates.front();
}

} // namespace

const char* vita_archive_error_name(VitaArchiveError error) noexcept {
    switch (error) {
    case VitaArchiveError::None: return "none";
    case VitaArchiveError::InvalidConfiguration: return "invalid-configuration";
    case VitaArchiveError::ArchiveNotRegular: return "archive-not-regular";
    case VitaArchiveError::ArchiveTooLarge: return "archive-too-large";
    case VitaArchiveError::ArchiveReadFailure: return "archive-read-failure";
    case VitaArchiveError::InvalidZip: return "invalid-zip";
    case VitaArchiveError::MultiDiskUnsupported: return "multi-disk-unsupported";
    case VitaArchiveError::Zip64Unsupported: return "zip64-unsupported";
    case VitaArchiveError::TooManyEntries: return "too-many-entries";
    case VitaArchiveError::UnsupportedFlags: return "unsupported-flags";
    case VitaArchiveError::EncryptedEntry: return "encrypted-entry";
    case VitaArchiveError::UnsupportedCompression: return "unsupported-compression";
    case VitaArchiveError::InvalidEntryPath: return "invalid-entry-path";
    case VitaArchiveError::DuplicateEntry: return "duplicate-entry";
    case VitaArchiveError::SymlinkEntry: return "symlink-entry";
    case VitaArchiveError::EntryTooLarge: return "entry-too-large";
    case VitaArchiveError::ExpansionLimitExceeded: return "expansion-limit-exceeded";
    case VitaArchiveError::CompressionRatioExceeded: return "compression-ratio-exceeded";
    case VitaArchiveError::CorruptEntry: return "corrupt-entry";
    case VitaArchiveError::CrcMismatch: return "crc-mismatch";
    case VitaArchiveError::MissingApplication: return "missing-application";
    case VitaArchiveError::AmbiguousApplications: return "ambiguous-applications";
    case VitaArchiveError::InvalidApplication: return "invalid-application";
    case VitaArchiveError::DestinationInvalid: return "destination-invalid";
    case VitaArchiveError::DestinationExists: return "destination-exists";
    case VitaArchiveError::IoFailure: return "io-failure";
    }
    return "unknown";
}

VitaArchiveInstallResult VitaArchiveInstaller::install(
    const std::filesystem::path& archive,
    const std::filesystem::path& installation_root,
    VitaArchiveConfig config) {
    try {
        if (config.maximum_archive_bytes == 0U ||
            config.maximum_total_uncompressed_bytes == 0U ||
            config.maximum_entry_uncompressed_bytes == 0U ||
            config.maximum_entries == 0U || config.maximum_path_bytes == 0U ||
            config.maximum_compression_ratio == 0U ||
            config.maximum_central_directory_bytes < 46U) {
            return fail(VitaArchiveError::InvalidConfiguration,
                        "ZIP import limits must all be non-zero and central-directory limit must hold one record");
        }

        std::error_code ec;
        if (!std::filesystem::is_regular_file(archive, ec) || ec) {
            return fail(VitaArchiveError::ArchiveNotRegular,
                        "Archive path does not identify a regular file");
        }
        const std::uint64_t archive_size = std::filesystem::file_size(archive, ec);
        if (ec || archive_size == 0U) {
            return fail(VitaArchiveError::ArchiveReadFailure,
                        "Archive is empty or its size cannot be read");
        }
        if (archive_size > config.maximum_archive_bytes) {
            return fail(VitaArchiveError::ArchiveTooLarge,
                        "Archive exceeds the configured compressed-file-size limit");
        }

        std::ifstream input(archive, std::ios::binary);
        if (!input) {
            return fail(VitaArchiveError::ArchiveReadFailure, "Could not open archive file");
        }

        std::uint64_t end_offset = 0U;
        const DirectoryRecord directory = find_end_record(input, archive_size, config, end_offset);
        std::vector<ZipEntry> entries = parse_central_directory(
            input, archive_size, directory, end_offset, config);
        validate_local_records(input, archive_size, directory.offset, entries);

        std::filesystem::create_directories(installation_root, ec);
        if (ec) {
            return fail(VitaArchiveError::DestinationInvalid,
                        "Could not create installation root: " + ec.message());
        }
        const auto canonical_root = std::filesystem::canonical(installation_root, ec);
        if (ec || !std::filesystem::is_directory(canonical_root, ec) || ec) {
            return fail(VitaArchiveError::DestinationInvalid,
                        "Installation root is not a usable directory");
        }

        const std::filesystem::path staging_path = create_staging_directory(canonical_root);
        StagingDirectory staging(staging_path);
        const auto canonical_staging = std::filesystem::canonical(staging_path, ec);
        if (ec) {
            return fail(VitaArchiveError::IoFailure, "Could not canonicalize package staging directory");
        }

        VitaArchiveInstallResult result;
        for (const ZipEntry& entry : entries) {
            const auto target = staging_path / entry.relative_path;
            if (entry.directory) {
                std::filesystem::create_directories(target, ec);
                if (ec) {
                    return fail(VitaArchiveError::IoFailure,
                                "Could not create archive directory: " + ec.message());
                }
                const auto canonical = std::filesystem::canonical(target, ec);
                if (ec || !path_is_within(canonical_staging, canonical)) {
                    return fail(VitaArchiveError::InvalidEntryPath,
                                "Archive directory resolves outside the staging root");
                }
                continue;
            }

            extract_file_entry(input, archive_size, entry, canonical_staging, target);
            const auto canonical_target = std::filesystem::weakly_canonical(target, ec);
            if (ec || !path_is_within(canonical_staging, canonical_target)) {
                return fail(VitaArchiveError::InvalidEntryPath,
                            "Extracted file resolves outside the staging root");
            }
            ++result.extracted_entries;
            result.extracted_bytes += entry.uncompressed_size;
        }

        const std::filesystem::path app_in_staging =
            find_application_root(staging_path, config.discovery);
        const auto discovered = VitaApplicationDiscovery::discover(app_in_staging, config.discovery);
        if (!discovered) {
            return fail(VitaArchiveError::InvalidApplication,
                        std::string(application_error_name(discovered.error)) + ": " + discovered.message);
        }

        const std::filesystem::path final_root = canonical_root / discovered.application.title_id;
        const auto final_status = std::filesystem::symlink_status(final_root, ec);
        if (ec && ec != std::errc::no_such_file_or_directory) {
            return fail(VitaArchiveError::IoFailure,
                        "Could not inspect the final installation path: " + ec.message());
        }
        if (!ec && final_status.type() != std::filesystem::file_type::not_found) {
            return fail(VitaArchiveError::DestinationExists,
                        "An installation with this Vita TITLE_ID already exists; existing files were not overwritten");
        }
        ec.clear();

        const std::filesystem::path relative_app =
            std::filesystem::relative(app_in_staging, staging_path, ec);
        if (ec || relative_app.empty() || relative_app.is_absolute()) {
            return fail(VitaArchiveError::IoFailure,
                        "Could not compute application path inside extracted package");
        }
        std::filesystem::rename(staging_path, final_root, ec);
        if (ec) {
            return fail(VitaArchiveError::IoFailure,
                        "Could not atomically install extracted package: " + ec.message());
        }
        staging.moved();

        const std::filesystem::path installed_app = final_root / relative_app;
        const auto installed_discovery =
            VitaApplicationDiscovery::discover(installed_app, config.discovery);
        if (!installed_discovery) {
            std::error_code rollback_error;
            std::filesystem::remove_all(final_root, rollback_error);
            if (rollback_error) {
                return fail(VitaArchiveError::IoFailure,
                            "Post-install validation failed and rollback could not remove the installed directory: " +
                                rollback_error.message());
            }
            return fail(VitaArchiveError::InvalidApplication,
                        "Installed package failed its post-rename validation; installation was rolled back");
        }

        result.installed_root = final_root;
        result.application_root = installed_app;
        result.application = installed_discovery.application;
        return result;
    } catch (const Failure& error) {
        return fail(error.error, error.message);
    } catch (const std::bad_alloc&) {
        return fail(VitaArchiveError::ArchiveTooLarge,
                    "Host memory allocation failed while validating the archive");
    } catch (const std::filesystem::filesystem_error& error) {
        return fail(VitaArchiveError::IoFailure, error.what());
    } catch (const std::exception& error) {
        return fail(VitaArchiveError::IoFailure, error.what());
    }
}

} // namespace vitabru::armv7
