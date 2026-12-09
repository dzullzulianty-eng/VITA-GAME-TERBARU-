#include "vitabru/firmware/sce_metadata.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <exception>
#include <fstream>
#include <limits>
#include <system_error>
#include <utility>

#include <zlib.h>

namespace vitabru::firmware {
namespace {

constexpr std::uint32_t kMaximumSectionCount = 4096U;
constexpr std::uint32_t kMaximumKeyCount = 4096U;
constexpr std::uint64_t kSceMetadataPrefixSize = 48U;
constexpr std::uint32_t kSceMagic = 0x00454353U;
constexpr std::uint32_t kSceVersion = 3U;
constexpr std::uint8_t kVitaPlatform = 0x40U;
constexpr std::uint16_t kSceTypeSpkg = 3U;
constexpr std::size_t kIoChunkSize = 64U * 1024U;

[[nodiscard]] std::uint16_t read_u16_le(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint16_t>(bytes[0U]) |
        static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[1U]) << 8U);
}
[[nodiscard]] std::uint32_t read_u32_le(const std::uint8_t* bytes) noexcept {
    return static_cast<std::uint32_t>(bytes[0U]) |
        (static_cast<std::uint32_t>(bytes[1U]) << 8U) |
        (static_cast<std::uint32_t>(bytes[2U]) << 16U) |
        (static_cast<std::uint32_t>(bytes[3U]) << 24U);
}
[[nodiscard]] std::uint64_t read_u64_le(const std::uint8_t* bytes) noexcept {
    std::uint64_t value = 0U;
    for (unsigned i = 0U; i < 8U; ++i)
        value |= static_cast<std::uint64_t>(bytes[i]) << (i * 8U);
    return value;
}
[[nodiscard]] std::int32_t read_i32_le(const std::uint8_t* bytes) noexcept {
    const std::uint32_t value = read_u32_le(bytes);
    return static_cast<std::int32_t>(value);
}

[[nodiscard]] bool range_fits(std::uint64_t offset, std::uint64_t size,
                              std::uint64_t limit) noexcept {
    return offset <= limit && size <= limit - offset;
}

[[nodiscard]] bool read_exact(std::istream& input, std::uint8_t* destination,
                              std::size_t length) {
    if (length == 0U)
        return true;
    return static_cast<bool>(input.read(reinterpret_cast<char*>(destination),
                                        static_cast<std::streamsize>(length)));
}

[[nodiscard]] bool read_file_range(std::ifstream& input, std::uint64_t offset,
                                   std::uint8_t* destination, std::size_t length) {
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()) ||
        length > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
        return false;
    input.clear();
    input.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    return input.good() && read_exact(input, destination, length);
}

void secure_clear(std::span<std::uint8_t> bytes) noexcept {
    volatile std::uint8_t* pointer = bytes.data();
    for (std::size_t i = 0U; i < bytes.size(); ++i)
        pointer[i] = 0U;
}

[[nodiscard]] bool all_zero(std::span<const std::uint8_t> bytes) noexcept {
    return std::all_of(bytes.begin(), bytes.end(),
                       [](std::uint8_t value) { return value == 0U; });
}

[[nodiscard]] bool copy_exact(std::istream& input, std::uint64_t input_size,
                              std::ostream& output, std::string& error_message) {
    std::array<char, kIoChunkSize> buffer{};
    std::uint64_t remaining = input_size;
    while (remaining > 0U) {
        const auto count = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, buffer.size()));
        if (!input.read(buffer.data(), static_cast<std::streamsize>(count))) {
            error_message = "Segment data is truncated";
            return false;
        }
        output.write(buffer.data(), static_cast<std::streamsize>(count));
        if (!output.good()) {
            error_message = "Segment output stream rejected data";
            return false;
        }
        remaining -= count;
    }
    return true;
}

class TemporaryFile final {
public:
    TemporaryFile() {
        static std::atomic<std::uint64_t> sequence{0U};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
            ("vitabru-sce-segment-" + std::to_string(stamp) + "-" +
             std::to_string(sequence.fetch_add(1U, std::memory_order_relaxed)) + ".tmp");
    }
    ~TemporaryFile() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }
    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

[[nodiscard]] bool inflate_deflate_file(const std::filesystem::path& compressed_path,
                                        std::uint64_t compressed_size,
                                        std::ostream& output,
                                        std::uint64_t maximum_output_size,
                                        std::string& error_message) {
    std::ifstream input(compressed_path, std::ios::binary);
    if (!input) {
        error_message = "Could not reopen decrypted segment for DEFLATE";
        return false;
    }

    z_stream stream{};
    if (inflateInit(&stream) != Z_OK) {
        error_message = "zlib inflateInit failed";
        return false;
    }

    std::array<std::uint8_t, kIoChunkSize> input_buffer{};
    std::array<std::uint8_t, kIoChunkSize> output_buffer{};
    std::uint64_t input_remaining = compressed_size;
    std::uint64_t output_total = 0U;
    int status = Z_OK;
    bool success = false;

    while (status != Z_STREAM_END) {
        if (stream.avail_in == 0U && input_remaining > 0U) {
            const auto count = static_cast<std::size_t>(
                std::min<std::uint64_t>(input_remaining, input_buffer.size()));
            if (!read_exact(input, input_buffer.data(), count)) {
                error_message = "Compressed segment ended before its declared size";
                break;
            }
            input_remaining -= count;
            stream.next_in = input_buffer.data();
            stream.avail_in = static_cast<uInt>(count);
        }

        stream.next_out = output_buffer.data();
        stream.avail_out = static_cast<uInt>(output_buffer.size());
        const int flush = input_remaining == 0U ? Z_FINISH : Z_NO_FLUSH;
        status = inflate(&stream, flush);

        const std::size_t produced = output_buffer.size() - stream.avail_out;
        if (produced > maximum_output_size - output_total) {
            error_message = "DEFLATE output exceeded the configured per-segment limit";
            break;
        }
        if (produced > 0U) {
            output.write(reinterpret_cast<const char*>(output_buffer.data()),
                          static_cast<std::streamsize>(produced));
            if (!output.good()) {
                error_message = "Firmware output stream rejected decompressed data";
                break;
            }
            output_total += produced;
        }

        if (status == Z_STREAM_END) {
            if (input_remaining != 0U || stream.avail_in != 0U) {
                error_message = "Compressed segment contains trailing bytes";
                status = Z_DATA_ERROR;
                break;
            }
            success = true;
            break;
        }
        if (status != Z_OK) {
            error_message = "DEFLATE stream is invalid or incomplete (zlib status " +
                std::to_string(status) + ")";
            break;
        }
        if (input_remaining == 0U && stream.avail_in == 0U && produced == 0U) {
            error_message = "DEFLATE stream made no progress before end-of-stream";
            break;
        }
    }

    inflateEnd(&stream);
    return success;
}

[[nodiscard]] bool copy_file_to_output(const std::filesystem::path& path,
                                       std::uint64_t size,
                                       std::ostream& output,
                                       std::uint64_t maximum_output_size,
                                       std::string& error_message) {
    if (size > maximum_output_size) {
        error_message = "Uncompressed segment exceeds the configured output limit";
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error_message = "Could not reopen decrypted segment";
        return false;
    }
    return copy_exact(input, size, output, error_message);
}

[[nodiscard]] bool decode_one_section(
    std::ifstream& pup,
    const PupPartition& partition,
    const SceMetadataSection& section,
    const SceMetadata& metadata,
    const ISceCryptoBackend& crypto,
    std::ostream& output,
    const SceSpkgDecodeLimits& limits,
    std::string& error_message) {

    if (section.hash_type != SceHashType::None) {
        error_message = "HMAC-protected metadata sections are parsed but not decoded until a verified hash layout is implemented";
        return false;
    }
    if (!range_fits(section.offset, section.size, partition.size)) {
        error_message = "Metadata section range escapes its SPKG entry";
        return false;
    }
    if (section.size > limits.maximum_compressed_segment_size) {
        error_message = "Encrypted segment exceeds the configured compressed-segment limit";
        return false;
    }
    if (partition.offset > std::numeric_limits<std::uint64_t>::max() - section.offset) {
        error_message = "SPKG segment absolute offset overflows";
        return false;
    }
    const std::uint64_t absolute_offset = partition.offset + section.offset;

    pup.clear();
    if (absolute_offset > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())) {
        error_message = "SPKG segment offset cannot be represented by the host stream";
        return false;
    }
    pup.seekg(static_cast<std::streamoff>(absolute_offset), std::ios::beg);
    if (!pup.good()) {
        error_message = "Could not seek to SPKG segment";
        return false;
    }

    const bool needs_temporary = section.compression == SceCompressionType::Deflate;
    if (!needs_temporary && section.encryption == SceEncryptionType::None)
        return copy_exact(pup, section.size, output, error_message);

    TemporaryFile temporary;
    std::ofstream decrypted_file(temporary.path(), std::ios::binary | std::ios::trunc);
    if (!decrypted_file) {
        error_message = "Could not create temporary segment file";
        return false;
    }

    bool decoded = false;
    if (section.encryption == SceEncryptionType::Aes128Ctr) {
        if (section.encryption_key_index < 0 ||
            section.encryption_iv_index < 0 ||
            static_cast<std::size_t>(section.encryption_key_index) >= metadata.key_vault.size() ||
            static_cast<std::size_t>(section.encryption_iv_index) >= metadata.key_vault.size()) {
            error_message = "AES-CTR key or IV index is outside the metadata key vault";
            return false;
        }
        const auto& key = metadata.key_vault[static_cast<std::size_t>(section.encryption_key_index)];
        const auto& iv = metadata.key_vault[static_cast<std::size_t>(section.encryption_iv_index)];
        decoded = crypto.decrypt_aes128_ctr_stream(
            pup, section.size, key, iv, decrypted_file, error_message);
    } else if (section.encryption == SceEncryptionType::None) {
        decoded = copy_exact(pup, section.size, decrypted_file, error_message);
    } else {
        error_message = "Unsupported SPKG section encryption type";
        return false;
    }
    decrypted_file.flush();
    if (!decoded || !decrypted_file.good())
        return false;
    decrypted_file.close();

    std::error_code ec;
    const std::uint64_t decrypted_size = std::filesystem::file_size(temporary.path(), ec);
    if (ec || decrypted_size != section.size) {
        error_message = "Decrypted segment size does not match metadata";
        return false;
    }

    if (section.compression == SceCompressionType::Deflate)
        return inflate_deflate_file(temporary.path(), decrypted_size, output,
                                    limits.maximum_decompressed_segment_size,
                                    error_message);

    return copy_file_to_output(temporary.path(), decrypted_size, output,
                               limits.maximum_decompressed_segment_size,
                               error_message);
}

} // namespace

SceMetadataKeyTableProvider::SceMetadataKeyTableProvider(
    std::vector<SceMetadataKeyRecord> records)
    : records_(std::move(records)) {
    valid_ = std::all_of(records_.begin(), records_.end(),
        [](const SceMetadataKeyRecord& record) {
            return record.minimum_system_version <= record.maximum_system_version;
        });
}

SceMetadataKeyTableProvider::~SceMetadataKeyTableProvider() {
    for (auto& record : records_) {
        secure_clear(record.material.aes256_key);
        secure_clear(record.material.aes256_iv);
    }
}

bool SceMetadataKeyTableProvider::resolve_metadata_key(
    const SceMetadataKeyContext& context,
    SceMetadataKeyMaterial& material,
    std::string& error_message) const {
    secure_clear(material.aes256_key);
    secure_clear(material.aes256_iv);
    error_message.clear();

    if (!valid_) {
        error_message = "Metadata key table contains an invalid version range";
        return false;
    }

    const SceMetadataKeyRecord* match = nullptr;
    for (const auto& record : records_) {
        if (record.sce_type != context.sce_type ||
            record.key_revision != context.key_revision ||
            context.system_version < record.minimum_system_version ||
            context.system_version > record.maximum_system_version)
            continue;

        if (match != nullptr) {
            error_message = "Metadata key table has overlapping records for this SCE context";
            return false;
        }
        match = &record;
    }

    if (match == nullptr) {
        error_message = "No authorized metadata key matches this SCE type, revision and system version";
        return false;
    }

    material = match->material;
    return true;
}

const char* sce_metadata_error_name(SceMetadataError error) noexcept {
    switch (error) {
    case SceMetadataError::None: return "none";
    case SceMetadataError::TooSmall: return "too-small";
    case SceMetadataError::InvalidMetadataInfoPadding: return "invalid-metadata-info-padding";
    case SceMetadataError::InvalidMetadataHeader: return "invalid-metadata-header";
    case SceMetadataError::TooManySections: return "too-many-sections";
    case SceMetadataError::TooManyKeys: return "too-many-keys";
    case SceMetadataError::TruncatedSectionTable: return "truncated-section-table";
    case SceMetadataError::TruncatedKeyVault: return "truncated-key-vault";
    case SceMetadataError::TruncatedOptionalHeaders: return "truncated-optional-headers";
    case SceMetadataError::InvalidSectionSize: return "invalid-section-size";
    case SceMetadataError::InvalidSectionRange: return "invalid-section-range";
    case SceMetadataError::InvalidSegmentIndex: return "invalid-segment-index";
    case SceMetadataError::UnsupportedHashType: return "unsupported-hash-type";
    case SceMetadataError::UnsupportedSignatureType: return "unsupported-signature-type";
    case SceMetadataError::UnsupportedEncryptionType: return "unsupported-encryption-type";
    case SceMetadataError::UnsupportedCompressionType: return "unsupported-compression-type";
    case SceMetadataError::InvalidHashKeyIndex: return "invalid-hash-key-index";
    case SceMetadataError::InvalidEncryptionKeyIndex: return "invalid-encryption-key-index";
    case SceMetadataError::InvalidEncryptionIvIndex: return "invalid-encryption-iv-index";
    }
    return "unknown";
}

SceMetadataParseResult SceMetadataParser::parse(
    std::span<const std::uint8_t> decrypted_metadata,
    std::uint64_t maximum_section_range) const {
    SceMetadataParseResult result{};
    constexpr std::size_t kHeaderOffset = 0U;
    constexpr std::size_t kHeaderEnd = MetadataHeaderSize;
    if (decrypted_metadata.size() < MetadataHeaderSize) {
        result.error = SceMetadataError::TooSmall;
        result.message = "Decrypted metadata does not contain the 32-byte MetadataHeader";
        return result;
    }

    const std::uint8_t* header = decrypted_metadata.data() + kHeaderOffset;
    result.metadata.signature_input_length = read_u64_le(header);
    const std::uint32_t signature_type = read_u32_le(header + 8U);
    if (signature_type == static_cast<std::uint32_t>(SceSignatureType::Ecdsa160)) {
        result.metadata.signature_type = SceSignatureType::Ecdsa160;
    } else if (signature_type == static_cast<std::uint32_t>(SceSignatureType::Rsa2048)) {
        result.metadata.signature_type = SceSignatureType::Rsa2048;
    } else {
        result.error = SceMetadataError::UnsupportedSignatureType;
        result.message = "Metadata declares an unsupported SCE signature algorithm";
        return result;
    }
    const std::uint32_t section_count = read_u32_le(header + 12U);
    const std::uint32_t key_count = read_u32_le(header + 16U);
    const std::uint32_t optional_header_size = read_u32_le(header + 20U);

    if (section_count == 0U || section_count > kMaximumSectionCount) {
        result.error = SceMetadataError::TooManySections;
        result.message = "Metadata section count is zero or exceeds the bounded maximum";
        return result;
    }
    if (key_count > kMaximumKeyCount) {
        result.error = SceMetadataError::TooManyKeys;
        result.message = "Metadata key count exceeds the bounded maximum";
        return result;
    }

    const std::uint64_t section_bytes =
        static_cast<std::uint64_t>(section_count) * MetadataSectionSize;
    if (!range_fits(kHeaderEnd, section_bytes, decrypted_metadata.size())) {
        result.error = SceMetadataError::TruncatedSectionTable;
        result.message = "Metadata section table extends past the decrypted metadata block";
        return result;
    }
    const std::uint64_t key_vault_offset = kHeaderEnd + section_bytes;
    const std::uint64_t key_vault_bytes = static_cast<std::uint64_t>(key_count) * 16U;
    if (!range_fits(key_vault_offset, key_vault_bytes, decrypted_metadata.size())) {
        result.error = SceMetadataError::TruncatedKeyVault;
        result.message = "Metadata key vault extends past the decrypted metadata block";
        return result;
    }
    const std::uint64_t optional_offset = key_vault_offset + key_vault_bytes;
    if (!range_fits(optional_offset, optional_header_size, decrypted_metadata.size())) {
        result.error = SceMetadataError::TruncatedOptionalHeaders;
        result.message = "Metadata optional headers extend past the decrypted metadata block";
        return result;
    }

    result.metadata.optional_header_size = optional_header_size;
    result.metadata.sections.reserve(section_count);
    result.metadata.key_vault.resize(key_count);

    for (std::uint32_t index = 0U; index < section_count; ++index) {
        const std::uint64_t section_offset =
            kHeaderEnd + static_cast<std::uint64_t>(index) * MetadataSectionSize;
        const std::uint8_t* raw = decrypted_metadata.data() +
            static_cast<std::size_t>(section_offset);

        SceMetadataSection section{};
        section.offset = read_u64_le(raw);
        section.size = read_u64_le(raw + 8U);
        section.type = read_u32_le(raw + 16U);
        section.segment_index = read_i32_le(raw + 20U);
        section.hash_type = static_cast<SceHashType>(read_u32_le(raw + 24U));
        section.hash_key_index = read_i32_le(raw + 28U);
        section.encryption = static_cast<SceEncryptionType>(read_u32_le(raw + 32U));
        section.encryption_key_index = read_i32_le(raw + 36U);
        section.encryption_iv_index = read_i32_le(raw + 40U);
        section.compression = static_cast<SceCompressionType>(read_u32_le(raw + 44U));

        if (section.size == 0U) {
            result.error = SceMetadataError::InvalidSectionSize;
            result.message = "Metadata section has a zero-length segment";
            return result;
        }
        if (!range_fits(section.offset, section.size, maximum_section_range)) {
            result.error = SceMetadataError::InvalidSectionRange;
            result.message = "Metadata section range escapes the containing SPKG entry";
            return result;
        }
        if (section.segment_index < 0) {
            result.error = SceMetadataError::InvalidSegmentIndex;
            result.message = "Metadata segment index is negative";
            return result;
        }
        if (section.hash_type != SceHashType::None &&
            section.hash_type != SceHashType::HmacSha1 &&
            section.hash_type != SceHashType::HmacSha256) {
            result.error = SceMetadataError::UnsupportedHashType;
            result.message = "Metadata declares an unknown hash algorithm";
            return result;
        }
        if (section.encryption != SceEncryptionType::None &&
            section.encryption != SceEncryptionType::Aes128Ctr) {
            result.error = SceMetadataError::UnsupportedEncryptionType;
            result.message = "Metadata declares an unknown encryption algorithm";
            return result;
        }
        if (section.compression != SceCompressionType::None &&
            section.compression != SceCompressionType::Deflate) {
            result.error = SceMetadataError::UnsupportedCompressionType;
            result.message = "Metadata declares an unknown compression algorithm";
            return result;
        }
        if (section.hash_type != SceHashType::None &&
            (section.hash_key_index < 0 ||
             static_cast<std::uint32_t>(section.hash_key_index) >= key_count)) {
            result.error = SceMetadataError::InvalidHashKeyIndex;
            result.message = "Metadata hash key index is outside the key vault";
            return result;
        }
        if (section.encryption == SceEncryptionType::Aes128Ctr &&
            (section.encryption_key_index < 0 ||
             static_cast<std::uint32_t>(section.encryption_key_index) >= key_count)) {
            result.error = SceMetadataError::InvalidEncryptionKeyIndex;
            result.message = "Metadata AES key index is outside the key vault";
            return result;
        }
        if (section.encryption == SceEncryptionType::Aes128Ctr &&
            (section.encryption_iv_index < 0 ||
             static_cast<std::uint32_t>(section.encryption_iv_index) >= key_count)) {
            result.error = SceMetadataError::InvalidEncryptionIvIndex;
            result.message = "Metadata AES IV index is outside the key vault";
            return result;
        }
        result.metadata.sections.push_back(section);
    }

    for (std::uint32_t index = 0U; index < key_count; ++index) {
        const std::uint64_t offset = key_vault_offset + static_cast<std::uint64_t>(index) * 16U;
        std::copy_n(decrypted_metadata.data() + static_cast<std::size_t>(offset),
                    16U, result.metadata.key_vault[index].begin());
    }

    result.metadata.optional_headers.assign(
        decrypted_metadata.begin() + static_cast<std::ptrdiff_t>(optional_offset),
        decrypted_metadata.begin() + static_cast<std::ptrdiff_t>(optional_offset + optional_header_size));

    result.error = SceMetadataError::None;
    result.message = "Parsed " + std::to_string(result.metadata.sections.size()) +
        " metadata section(s), " + std::to_string(result.metadata.key_vault.size()) +
        " key-vault entry(s) and " + std::to_string(result.metadata.optional_headers.size()) +
        " optional-header byte(s)";
    return result;
}

SceSpkgMetadataDecoder::SceSpkgMetadataDecoder(
    const ISceMetadataKeyProvider& key_provider,
    const ISceCryptoBackend& crypto_backend,
    SceSpkgDecodeLimits limits)
    : key_provider_(key_provider),
      crypto_backend_(crypto_backend),
      limits_(limits) {}

bool SceSpkgMetadataDecoder::decode_partition_chunk(
    const std::filesystem::path& pup_path,
    const PupPartition& partition,
    std::ostream& plaintext,
    std::string& error_message) const {

    std::error_code ec;
    const std::uint64_t file_size = std::filesystem::file_size(pup_path, ec);
    if (ec) {
        error_message = "Could not stat source PUP: " + ec.message();
        return false;
    }
    if (!range_fits(partition.offset, partition.size, file_size) ||
        partition.size < 0x20U) {
        error_message = "Selected SPKG entry is outside the source PUP";
        return false;
    }

    std::ifstream pup(pup_path, std::ios::binary);
    if (!pup) {
        error_message = "Could not open source PUP for SCE decoding";
        return false;
    }

    std::array<std::uint8_t, 0x20U> sce_header{};
    if (!read_file_range(pup, partition.offset, sce_header.data(), sce_header.size())) {
        error_message = "Could not read SCE header";
        return false;
    }
    const std::uint32_t magic = read_u32_le(sce_header.data());
    const std::uint32_t version = read_u32_le(sce_header.data() + 4U);
    const std::uint8_t platform = sce_header[8U];
    const std::uint8_t key_revision = sce_header[9U];
    const std::uint16_t sce_type = read_u16_le(sce_header.data() + 10U);
    const std::uint32_t metadata_offset = read_u32_le(sce_header.data() + 12U);
    const std::uint64_t header_length = read_u64_le(sce_header.data() + 16U);
    const std::uint64_t data_length = read_u64_le(sce_header.data() + 24U);

    if (magic != kSceMagic || version != kSceVersion ||
        platform != kVitaPlatform || sce_type != kSceTypeSpkg) {
        error_message = "Source entry is not a valid Vita SPKG SCE v3 object";
        return false;
    }
    if (platform != partition.sce_platform || key_revision != partition.sce_key_revision ||
        sce_type != partition.sce_type || metadata_offset != partition.sce_metadata_offset ||
        header_length != partition.sce_header_length || data_length != partition.sce_data_length) {
        error_message = "SCE header changed after PUP inspection; refusing stale partition metadata";
        return false;
    }
    if (header_length < metadata_offset ||
        header_length - metadata_offset < kSceMetadataPrefixSize +
            SceMetadataParser::MetadataInfoSize + SceMetadataParser::MetadataHeaderSize) {
        error_message = "SCE metadata block is too small";
        return false;
    }
    if (header_length > partition.size || data_length > partition.size - header_length ||
        partition.size < 0x80U || header_length > partition.size - 0x80U) {
        error_message = "SCE header/data lengths escape the PUP entry";
        return false;
    }

    // Re-read the full SPKG header before using cached partition metadata.
    const std::uint64_t spkg_absolute_offset = partition.offset + header_length;
    std::array<std::uint8_t, 0x80U> spkg_header{};
    if (!read_file_range(pup, spkg_absolute_offset, spkg_header.data(), spkg_header.size())) {
        error_message = "Could not re-read the complete SPKG header";
        return false;
    }
    const std::uint32_t spkg_package_type = read_u32_le(spkg_header.data() + 4U);
    const std::uint32_t spkg_flags = read_u32_le(spkg_header.data() + 8U);
    const std::uint64_t spkg_update_version = read_u64_le(spkg_header.data() + 16U);
    const std::uint64_t spkg_final_size = read_u64_le(spkg_header.data() + 24U);
    const std::uint64_t spkg_decrypted_size = read_u64_le(spkg_header.data() + 32U);
    const std::uint64_t spkg_package_offset = read_u64_le(spkg_header.data() + 80U);
    const std::uint64_t spkg_package_size = read_u64_le(spkg_header.data() + 88U);
    const std::uint64_t spkg_part_index = read_u64_le(spkg_header.data() + 96U);
    const std::uint64_t spkg_part_count = read_u64_le(spkg_header.data() + 104U);

    if (spkg_package_type != partition.spkg.package_type ||
        spkg_flags != partition.spkg.flags ||
        spkg_update_version != partition.spkg.update_version ||
        spkg_final_size != partition.spkg.final_size ||
        spkg_decrypted_size != partition.spkg.decrypted_size ||
        spkg_package_offset != partition.spkg.package_offset ||
        spkg_package_size != partition.spkg.package_size ||
        spkg_part_index != partition.spkg.part_index ||
        spkg_part_count != partition.spkg.part_count) {
        error_message = "SPKG header changed after PUP inspection; refusing stale partition metadata";
        return false;
    }
    if (partition.spkg.package_offset < header_length + 0x80U ||
        partition.spkg.package_size == 0U ||
        !range_fits(partition.spkg.package_offset,
                    partition.spkg.package_size, partition.size)) {
        error_message = "SPKG data area is outside the declared PUP entry";
        return false;
    }

    const std::uint64_t metadata_length =
        header_length - metadata_offset - kSceMetadataPrefixSize;
    if (metadata_length > limits_.maximum_metadata_size ||
        metadata_length > std::numeric_limits<std::size_t>::max()) {
        error_message = "SCE metadata exceeds the configured metadata-size limit";
        return false;
    }
    if (metadata_length < SceMetadataParser::MetadataInfoSize +
            SceMetadataParser::MetadataHeaderSize) {
        error_message = "SCE metadata does not contain MetadataInfo and MetadataHeader";
        return false;
    }
    const std::uint64_t metadata_absolute_offset =
        partition.offset + metadata_offset + kSceMetadataPrefixSize;
    if (!range_fits(metadata_absolute_offset, metadata_length,
                    partition.offset + header_length)) {
        error_message = "SCE metadata range escapes the declared SCE header";
        return false;
    }

    std::vector<std::uint8_t> encrypted_metadata(static_cast<std::size_t>(metadata_length));
    if (!read_file_range(pup, metadata_absolute_offset,
                         encrypted_metadata.data(), encrypted_metadata.size())) {
        error_message = "Could not read complete SCE metadata block";
        return false;
    }

    if (encrypted_metadata.size() < SceMetadataParser::MetadataInfoSize) {
        error_message = "SCE MetadataInfo is truncated";
        return false;
    }

    const std::uint64_t update_version = partition.spkg.update_version;
    if (update_version > (std::numeric_limits<std::uint64_t>::max() >> 16U)) {
        error_message = "SPKG update version overflows SCE system-version conversion";
        return false;
    }

    SceMetadataKeyContext key_context{};
    key_context.sce_type = sce_type;
    key_context.key_revision = key_revision;
    key_context.package_update_version = update_version;
    // SPKG key lookup in the reference format uses update_version << 16.
    key_context.system_version = update_version << 16U;

    SceMetadataKeyMaterial metadata_key{};
    if (!key_provider_.resolve_metadata_key(key_context, metadata_key, error_message)) {
        secure_clear(metadata_key.aes256_key);
        secure_clear(metadata_key.aes256_iv);
        if (error_message.empty())
            error_message = "Metadata key provider has no matching key for this firmware revision";
        return false;
    }

    const std::span<const std::uint8_t> encrypted_info(
        encrypted_metadata.data(), SceMetadataParser::MetadataInfoSize);
    std::vector<std::uint8_t> decrypted_info;
    const bool info_decrypted = crypto_backend_.decrypt_aes256_cbc_no_padding(
        encrypted_info, metadata_key.aes256_key, metadata_key.aes256_iv,
        decrypted_info, error_message);
    secure_clear(metadata_key.aes256_key);
    secure_clear(metadata_key.aes256_iv);
    if (!info_decrypted)
        return false;
    if (decrypted_info.size() != SceMetadataParser::MetadataInfoSize) {
        secure_clear(decrypted_info);
        error_message = "AES-256-CBC MetadataInfo output has an unexpected size";
        return false;
    }

    // MetadataInfo layout: key[16], zero padding[16], IV[16], zero padding[16].
    if (!all_zero(std::span<const std::uint8_t>(decrypted_info).subspan(16U, 16U)) ||
        !all_zero(std::span<const std::uint8_t>(decrypted_info).subspan(48U, 16U))) {
        secure_clear(decrypted_info);
        error_message = "MetadataInfo padding is invalid; key selection or decryption failed";
        return false;
    }

    std::array<std::uint8_t, 16U> metadata_aes128_key{};
    std::array<std::uint8_t, 16U> metadata_aes128_iv{};
    std::copy_n(decrypted_info.begin(), 16U, metadata_aes128_key.begin());
    std::copy_n(decrypted_info.begin() + 32, 16U, metadata_aes128_iv.begin());
    secure_clear(decrypted_info);

    const std::span<const std::uint8_t> encrypted_sections(
        encrypted_metadata.data() + SceMetadataParser::MetadataInfoSize,
        encrypted_metadata.size() - SceMetadataParser::MetadataInfoSize);
    if (encrypted_sections.empty() || encrypted_sections.size() % 16U != 0U) {
        secure_clear(metadata_aes128_key);
        secure_clear(metadata_aes128_iv);
        error_message = "Encrypted MetadataHeader/section table is not AES block aligned";
        return false;
    }

    std::vector<std::uint8_t> decrypted_sections;
    const bool sections_decrypted = crypto_backend_.decrypt_aes128_cbc_no_padding(
        encrypted_sections, metadata_aes128_key, metadata_aes128_iv,
        decrypted_sections, error_message);
    secure_clear(metadata_aes128_key);
    secure_clear(metadata_aes128_iv);
    if (!sections_decrypted)
        return false;

    const SceMetadataParseResult parsed =
        SceMetadataParser{}.parse(decrypted_sections, partition.size);
    secure_clear(decrypted_sections);
    if (!parsed) {
        error_message = "SCE metadata parse failed (" +
            std::string(sce_metadata_error_name(parsed.error)) + "): " + parsed.message;
        return false;
    }

    // Metadata segment offsets are relative to the enclosing SPKG entry. They
    // must be contained by the package-data window, not just by the PUP record.
    for (const auto& section : parsed.metadata.sections) {
        if (section.offset < partition.spkg.package_offset ||
            !range_fits(section.offset - partition.spkg.package_offset,
                        section.size, partition.spkg.package_size)) {
            error_message = "Metadata section escapes the declared SPKG package data area";
            return false;
        }
    }

    // Hash metadata is parsed and bounded, but not accepted for extraction
    // until its digest layout and verification rule are implemented.
    std::vector<const SceMetadataSection*> ordered_sections;
    ordered_sections.reserve(parsed.metadata.sections.size());
    for (const auto& section : parsed.metadata.sections)
        ordered_sections.push_back(&section);
    std::stable_sort(ordered_sections.begin(), ordered_sections.end(),
        [](const SceMetadataSection* lhs, const SceMetadataSection* rhs) {
            return lhs->segment_index < rhs->segment_index;
        });

    for (const SceMetadataSection* section : ordered_sections) {
        if (!decode_one_section(pup, partition, *section, parsed.metadata,
                                crypto_backend_, plaintext, limits_, error_message)) {
            return false;
        }
    }
    return true;
}

} // namespace vitabru::firmware
