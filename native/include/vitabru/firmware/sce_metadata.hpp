#pragma once

#include "vitabru/firmware/pup.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <span>
#include <string>
#include <vector>

namespace vitabru::firmware {

enum class SceSignatureType : std::uint32_t {
    Ecdsa160 = 1,
    Rsa2048 = 5
};

enum class SceHashType : std::uint32_t {
    None = 1,
    HmacSha1 = 2,
    HmacSha256 = 6
};

enum class SceEncryptionType : std::uint32_t {
    None = 1,
    Aes128Ctr = 3
};

enum class SceCompressionType : std::uint32_t {
    None = 1,
    Deflate = 2
};

enum class SceMetadataError : std::uint8_t {
    None,
    TooSmall,
    InvalidMetadataInfoPadding,
    InvalidMetadataHeader,
    TooManySections,
    TooManyKeys,
    TruncatedSectionTable,
    TruncatedKeyVault,
    TruncatedOptionalHeaders,
    InvalidSectionSize,
    InvalidSectionRange,
    InvalidSegmentIndex,
    UnsupportedHashType,
    UnsupportedSignatureType,
    UnsupportedEncryptionType,
    UnsupportedCompressionType,
    InvalidHashKeyIndex,
    InvalidEncryptionKeyIndex,
    InvalidEncryptionIvIndex
};

struct SceMetadataSection {
    std::uint64_t offset{};
    std::uint64_t size{};
    std::uint32_t type{};
    std::int32_t segment_index{};
    SceHashType hash_type{SceHashType::None};
    std::int32_t hash_key_index{-1};
    SceEncryptionType encryption{SceEncryptionType::None};
    std::int32_t encryption_key_index{-1};
    std::int32_t encryption_iv_index{-1};
    SceCompressionType compression{SceCompressionType::None};
};

struct SceMetadata {
    std::uint64_t signature_input_length{};
    SceSignatureType signature_type{SceSignatureType::Ecdsa160};
    std::uint32_t optional_header_size{};
    std::vector<SceMetadataSection> sections;
    std::vector<std::array<std::uint8_t, 16U>> key_vault;
    std::vector<std::uint8_t> optional_headers;
};

struct SceMetadataParseResult {
    SceMetadataError error{SceMetadataError::None};
    SceMetadata metadata;
    std::string message;

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == SceMetadataError::None;
    }
};

class SceMetadataParser final {
public:
    static constexpr std::size_t MetadataInfoSize = 64U;
    static constexpr std::size_t MetadataHeaderSize = 32U;
    static constexpr std::size_t MetadataSectionSize = 48U;

    [[nodiscard]] SceMetadataParseResult parse(
        std::span<const std::uint8_t> decrypted_metadata,
        std::uint64_t maximum_section_range) const;
};

struct SceMetadataKeyContext {
    std::uint16_t sce_type{};
    std::uint8_t key_revision{};
    std::uint64_t system_version{};
    std::uint64_t package_update_version{};
};

struct SceMetadataKeyMaterial {
    std::array<std::uint8_t, 32U> aes256_key{};
    std::array<std::uint8_t, 16U> aes256_iv{};
};

// A fail-closed in-memory table adapter. Records must be supplied by the
// application from key material the user is authorized to use; this class
// neither embeds nor persists firmware keys.
struct SceMetadataKeyRecord {
    std::uint16_t sce_type{};
    std::uint8_t key_revision{};
    std::uint64_t minimum_system_version{};
    std::uint64_t maximum_system_version{};
    SceMetadataKeyMaterial material{};
};

class ISceMetadataKeyProvider {
public:
    virtual ~ISceMetadataKeyProvider() = default;

    // Supplies a metadata key for this exact SCE type/revision/version tuple.
    // Implementations must use a source the user is authorized to use.
    [[nodiscard]] virtual bool resolve_metadata_key(
        const SceMetadataKeyContext& context,
        SceMetadataKeyMaterial& material,
        std::string& error_message) const = 0;
};

// Resolves a key only when exactly one record matches the complete
// SCE-type/revision/system-version tuple. Overlapping matches fail closed.
class SceMetadataKeyTableProvider final : public ISceMetadataKeyProvider {
public:
    explicit SceMetadataKeyTableProvider(std::vector<SceMetadataKeyRecord> records);
    ~SceMetadataKeyTableProvider() override;

    SceMetadataKeyTableProvider(const SceMetadataKeyTableProvider&) = delete;
    SceMetadataKeyTableProvider& operator=(const SceMetadataKeyTableProvider&) = delete;
    SceMetadataKeyTableProvider(SceMetadataKeyTableProvider&&) = delete;
    SceMetadataKeyTableProvider& operator=(SceMetadataKeyTableProvider&&) = delete;

    [[nodiscard]] bool resolve_metadata_key(
        const SceMetadataKeyContext& context,
        SceMetadataKeyMaterial& material,
        std::string& error_message) const override;

private:
    std::vector<SceMetadataKeyRecord> records_;
    bool valid_{true};
};

class ISceCryptoBackend {
public:
    virtual ~ISceCryptoBackend() = default;

    [[nodiscard]] virtual bool decrypt_aes256_cbc_no_padding(
        std::span<const std::uint8_t> ciphertext,
        std::span<const std::uint8_t, 32U> key,
        std::span<const std::uint8_t, 16U> iv,
        std::vector<std::uint8_t>& plaintext,
        std::string& error_message) const = 0;

    [[nodiscard]] virtual bool decrypt_aes128_cbc_no_padding(
        std::span<const std::uint8_t> ciphertext,
        std::span<const std::uint8_t, 16U> key,
        std::span<const std::uint8_t, 16U> iv,
        std::vector<std::uint8_t>& plaintext,
        std::string& error_message) const = 0;

    // Decrypt exactly input_size bytes from ciphertext to plaintext. AES-CTR
    // preserves length; implementations must not buffer the complete segment.
    [[nodiscard]] virtual bool decrypt_aes128_ctr_stream(
        std::istream& ciphertext,
        std::uint64_t input_size,
        std::span<const std::uint8_t, 16U> key,
        std::span<const std::uint8_t, 16U> iv,
        std::ostream& plaintext,
        std::string& error_message) const = 0;
};

#if defined(VITABRU_HAS_OPENSSL) && VITABRU_HAS_OPENSSL
class OpenSslSceCryptoBackend final : public ISceCryptoBackend {
public:
    [[nodiscard]] bool decrypt_aes256_cbc_no_padding(
        std::span<const std::uint8_t> ciphertext,
        std::span<const std::uint8_t, 32U> key,
        std::span<const std::uint8_t, 16U> iv,
        std::vector<std::uint8_t>& plaintext,
        std::string& error_message) const override;

    [[nodiscard]] bool decrypt_aes128_cbc_no_padding(
        std::span<const std::uint8_t> ciphertext,
        std::span<const std::uint8_t, 16U> key,
        std::span<const std::uint8_t, 16U> iv,
        std::vector<std::uint8_t>& plaintext,
        std::string& error_message) const override;

    [[nodiscard]] bool decrypt_aes128_ctr_stream(
        std::istream& ciphertext,
        std::uint64_t input_size,
        std::span<const std::uint8_t, 16U> key,
        std::span<const std::uint8_t, 16U> iv,
        std::ostream& plaintext,
        std::string& error_message) const override;
};
#endif

struct SceSpkgDecodeLimits {
    std::uint64_t maximum_metadata_size{4ULL * 1024ULL * 1024ULL};
    std::uint64_t maximum_compressed_segment_size{512ULL * 1024ULL * 1024ULL};
    std::uint64_t maximum_decompressed_segment_size{2ULL * 1024ULL * 1024ULL * 1024ULL};
};

class SceSpkgMetadataDecoder final : public ISceSpkgDecoder {
public:
    SceSpkgMetadataDecoder(
        const ISceMetadataKeyProvider& key_provider,
        const ISceCryptoBackend& crypto_backend,
        SceSpkgDecodeLimits limits = {});

    [[nodiscard]] bool decode_partition_chunk(
        const std::filesystem::path& pup_path,
        const PupPartition& partition,
        std::ostream& plaintext,
        std::string& error_message) const override;

private:
    const ISceMetadataKeyProvider& key_provider_;
    const ISceCryptoBackend& crypto_backend_;
    SceSpkgDecodeLimits limits_;
};

[[nodiscard]] const char* sce_metadata_error_name(SceMetadataError error) noexcept;

} // namespace vitabru::firmware
