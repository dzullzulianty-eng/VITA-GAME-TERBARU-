#include "vitabru/firmware/sce_metadata.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <zlib.h>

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

std::vector<std::uint8_t> make_metadata(std::uint64_t section_offset = 0x1080U,
                                        std::uint64_t section_size = 16U,
                                        std::uint32_t encryption = 3U,
                                        std::uint32_t compression = 1U,
                                        std::int32_t key_index = 0,
                                        std::int32_t iv_index = 1,
                                        std::uint32_t hash_type = 1U,
                                        std::int32_t hash_index = -1) {
    constexpr std::size_t header_size = 32U;
    constexpr std::size_t section_size_bytes = 48U;
    constexpr std::size_t key_count = 2U;
    std::vector<std::uint8_t> bytes(header_size + section_size_bytes + key_count * 16U, 0U);
    put64(bytes, 0U, 128U);
    put32(bytes, 8U, 1U);
    put32(bytes, 12U, 1U);
    put32(bytes, 16U, key_count);
    put32(bytes, 20U, 0U);

    const std::size_t section = header_size;
    put64(bytes, section, section_offset);
    put64(bytes, section + 8U, section_size);
    put32(bytes, section + 16U, 1U);
    put32(bytes, section + 20U, 0U);
    put32(bytes, section + 24U, hash_type);
    put32(bytes, section + 28U, static_cast<std::uint32_t>(hash_index));
    put32(bytes, section + 32U, encryption);
    put32(bytes, section + 36U, static_cast<std::uint32_t>(key_index));
    put32(bytes, section + 40U, static_cast<std::uint32_t>(iv_index));
    put32(bytes, section + 44U, compression);

    for (std::size_t i = 0U; i < 16U; ++i) {
        bytes[header_size + section_size_bytes + i] = static_cast<std::uint8_t>(0x30U + i);
        bytes[header_size + section_size_bytes + 16U + i] = static_cast<std::uint8_t>(0x50U + i);
    }
    return bytes;
}

struct TempDirectory {
    std::filesystem::path path;
    TempDirectory() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = std::filesystem::temp_directory_path() /
            ("vitabru-sce-metadata-tests-" + std::to_string(stamp));
        std::filesystem::create_directories(path);
    }
    ~TempDirectory() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

void write_bytes(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!output) throw Failure("could not write test fixture");
}
std::vector<std::uint8_t> make_spkg_pup(
    const std::vector<std::uint8_t>& segment,
    std::uint32_t encryption = 3U,
    std::uint32_t compression = 1U,
    std::uint32_t hash_type = 1U) {
    constexpr std::size_t pup_header = 0x80U;
    constexpr std::size_t record_size = 0x20U;
    constexpr std::size_t table_end = pup_header + record_size;
    constexpr std::size_t payload_size = 0x1080U + 0x100U;
    constexpr std::size_t entry_offset = table_end;
    constexpr std::size_t sce_header_length = 0x1000U;
    constexpr std::size_t metadata_offset = 0x80U;
    constexpr std::size_t metadata_prefix = 48U;
    constexpr std::size_t metadata_info = 64U;
    constexpr std::size_t encrypted_metadata_size =
        sce_header_length - metadata_offset - metadata_prefix;
    constexpr std::size_t metadata_body_size =
        encrypted_metadata_size - metadata_info;

    if (segment.size() > 0x100U)
        throw Failure("segment fixture too large");

    std::vector<std::uint8_t> bytes(table_end + payload_size, 0U);
    const std::array<std::uint8_t, 5U> pup_magic{{'S','C','E','U','F'}};
    std::copy(pup_magic.begin(), pup_magic.end(), bytes.begin());
    put32(bytes, 0x08U, 1U);
    put32(bytes, 0x10U, 0x03740000U);
    put32(bytes, 0x14U, 2026U);
    put32(bytes, 0x18U, 1U);

    put64(bytes, pup_header, 0x3001U);
    put64(bytes, pup_header + 8U, entry_offset);
    put64(bytes, pup_header + 16U, payload_size);

    // Vita SCE/SPKG header
    const std::size_t entry = entry_offset;
    put32(bytes, entry, 0x00454353U);
    put32(bytes, entry + 4U, 3U);
    bytes[entry + 8U] = 0x40U;
    bytes[entry + 9U] = 0U;
    put16(bytes, entry + 10U, 3U);
    put32(bytes, entry + 12U, metadata_offset);
    put64(bytes, entry + 16U, sce_header_length);
    put64(bytes, entry + 24U, payload_size - sce_header_length);

    // MetadataInfo: content key, zero pad, IV, zero pad.
    const std::size_t metadata_start = entry + metadata_offset + metadata_prefix;
    for (std::size_t i = 0U; i < 16U; ++i) {
        bytes[metadata_start + i] = static_cast<std::uint8_t>(0xA0U + i);
        bytes[metadata_start + 32U + i] = static_cast<std::uint8_t>(0xB0U + i);
    }

    auto body = make_metadata(0x1080U, segment.size(), encryption, compression, 0, 1, hash_type, hash_type == 1U ? -1 : 0);
    if (body.size() > metadata_body_size)
        throw Failure("metadata fixture exceeds metadata block");
    std::copy(body.begin(), body.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(metadata_start + metadata_info));

    // SPKG header at SCE header_length.
    const std::size_t spkg = entry + sce_header_length;
    put32(bytes, spkg + 4U, 0x17U); // sa0
    put32(bytes, spkg + 8U, 1U);
    put64(bytes, spkg + 16U, 0x0374U);
    put64(bytes, spkg + 24U, segment.size());
    put64(bytes, spkg + 32U, segment.size());
    put64(bytes, spkg + 80U, 0x1080U);
    put64(bytes, spkg + 88U, segment.size());
    put64(bytes, spkg + 96U, 0U);
    put64(bytes, spkg + 104U, 1U);

    std::copy(segment.begin(), segment.end(),
              bytes.begin() + static_cast<std::ptrdiff_t>(entry + 0x1080U));
    return bytes;
}

class FakeKeyProvider final : public ISceMetadataKeyProvider {
public:
    bool available{true};
    mutable SceMetadataKeyContext last_context{};

    bool resolve_metadata_key(const SceMetadataKeyContext& context,
                              SceMetadataKeyMaterial& material,
                              std::string& error_message) const override {
        last_context = context;
        if (!available) {
            error_message = "test key provider intentionally unavailable";
            return false;
        }
        material.aes256_key.fill(0x5AU);
        material.aes256_iv.fill(0x6BU);
        return true;
    }
};

class IdentityCryptoBackend final : public ISceCryptoBackend {
public:
    bool decrypt_aes256_cbc_no_padding(
        std::span<const std::uint8_t> ciphertext,
        std::span<const std::uint8_t, 32U>,
        std::span<const std::uint8_t, 16U>,
        std::vector<std::uint8_t>& plaintext,
        std::string&) const override {
        plaintext.assign(ciphertext.begin(), ciphertext.end());
        return ciphertext.size() % 16U == 0U;
    }

    bool decrypt_aes128_cbc_no_padding(
        std::span<const std::uint8_t> ciphertext,
        std::span<const std::uint8_t, 16U>,
        std::span<const std::uint8_t, 16U>,
        std::vector<std::uint8_t>& plaintext,
        std::string&) const override {
        plaintext.assign(ciphertext.begin(), ciphertext.end());
        return ciphertext.size() % 16U == 0U;
    }

    bool decrypt_aes128_ctr_stream(
        std::istream& ciphertext,
        std::uint64_t input_size,
        std::span<const std::uint8_t, 16U>,
        std::span<const std::uint8_t, 16U>,
        std::ostream& plaintext,
        std::string& error_message) const override {
        std::array<char, 256U> buffer{};
        std::uint64_t remaining = input_size;
        while (remaining > 0U) {
            const auto count = static_cast<std::size_t>(
                std::min<std::uint64_t>(remaining, buffer.size()));
            if (!ciphertext.read(buffer.data(), static_cast<std::streamsize>(count))) {
                error_message = "fake CTR input truncated";
                return false;
            }
            plaintext.write(buffer.data(), static_cast<std::streamsize>(count));
            if (!plaintext.good()) {
                error_message = "fake CTR output failed";
                return false;
            }
            remaining -= count;
        }
        return true;
    }
};

void test_key_table_provider_matches_exact_context_and_inclusive_bounds() {
    SceMetadataKeyRecord record{};
    record.sce_type = 3U;
    record.key_revision = 2U;
    record.minimum_system_version = 0x10000U;
    record.maximum_system_version = 0x20000U;
    record.material.aes256_key.fill(0x31U);
    record.material.aes256_iv.fill(0x42U);
    SceMetadataKeyTableProvider provider({record});

    SceMetadataKeyContext context{};
    context.sce_type = 3U;
    context.key_revision = 2U;
    context.system_version = 0x10000U;
    SceMetadataKeyMaterial material{};
    std::string error;
    CHECK(provider.resolve_metadata_key(context, material, error));
    CHECK(material.aes256_key[0] == 0x31U);
    CHECK(material.aes256_iv[0] == 0x42U);

    context.system_version = 0x20000U;
    CHECK(provider.resolve_metadata_key(context, material, error));
}

void test_key_table_provider_rejects_revision_and_version_mismatches() {
    SceMetadataKeyRecord record{};
    record.sce_type = 3U;
    record.key_revision = 1U;
    record.minimum_system_version = 0x10000U;
    record.maximum_system_version = 0x20000U;
    record.material.aes256_key.fill(0x11U);
    SceMetadataKeyTableProvider provider({record});

    SceMetadataKeyContext context{};
    context.sce_type = 3U;
    context.key_revision = 2U;
    context.system_version = 0x18000U;
    SceMetadataKeyMaterial material{};
    material.aes256_key.fill(0xFFU);
    std::string error;
    CHECK(!provider.resolve_metadata_key(context, material, error));
    CHECK(error.find("No authorized") != std::string::npos);
    CHECK(material.aes256_key[0] == 0U);

    context.key_revision = 1U;
    context.system_version = 0x30000U;
    CHECK(!provider.resolve_metadata_key(context, material, error));
}

void test_key_table_provider_rejects_overlapping_or_invalid_records() {
    SceMetadataKeyRecord first{};
    first.sce_type = 3U;
    first.key_revision = 1U;
    first.minimum_system_version = 10U;
    first.maximum_system_version = 30U;
    first.material.aes256_key.fill(0x10U);
    SceMetadataKeyRecord second = first;
    second.minimum_system_version = 20U;
    second.maximum_system_version = 40U;
    second.material.aes256_key.fill(0x20U);
    SceMetadataKeyTableProvider overlapping({first, second});

    SceMetadataKeyContext context{};
    context.sce_type = 3U;
    context.key_revision = 1U;
    context.system_version = 25U;
    SceMetadataKeyMaterial material{};
    std::string error;
    CHECK(!overlapping.resolve_metadata_key(context, material, error));
    CHECK(error.find("overlapping") != std::string::npos);

    SceMetadataKeyRecord invalid = first;
    invalid.minimum_system_version = 40U;
    invalid.maximum_system_version = 1U;
    SceMetadataKeyTableProvider invalid_table({invalid});
    CHECK(!invalid_table.resolve_metadata_key(context, material, error));
    CHECK(error.find("invalid version range") != std::string::npos);
}


void test_metadata_parser_accepts_known_signature_algorithms() {
    auto ecdsa = make_metadata();
    const auto ecdsa_result = SceMetadataParser{}.parse(ecdsa, 0x1100U);
    CHECK(ecdsa_result);
    CHECK(ecdsa_result.metadata.signature_type == SceSignatureType::Ecdsa160);

    auto rsa = make_metadata();
    put32(rsa, 8U, static_cast<std::uint32_t>(SceSignatureType::Rsa2048));
    const auto rsa_result = SceMetadataParser{}.parse(rsa, 0x1100U);
    CHECK(rsa_result);
    CHECK(rsa_result.metadata.signature_type == SceSignatureType::Rsa2048);
}

void test_metadata_parser_rejects_unknown_signature_algorithms() {
    auto metadata = make_metadata();
    put32(metadata, 8U, 0x77U);
    const auto result = SceMetadataParser{}.parse(metadata, 0x1100U);
    CHECK(!result);
    CHECK(result.error == SceMetadataError::UnsupportedSignatureType);
}

void test_metadata_parser_reads_sections_and_key_vault() {
    const auto metadata = make_metadata();
    const auto result = SceMetadataParser{}.parse(metadata, 0x1100U);
    CHECK(result);
    CHECK(result.metadata.sections.size() == 1U);
    CHECK(result.metadata.sections[0].offset == 0x1080U);
    CHECK(result.metadata.sections[0].size == 16U);
    CHECK(result.metadata.sections[0].encryption == SceEncryptionType::Aes128Ctr);
    CHECK(result.metadata.sections[0].encryption_key_index == 0);
    CHECK(result.metadata.sections[0].encryption_iv_index == 1);
    CHECK(result.metadata.key_vault.size() == 2U);
    CHECK(result.metadata.key_vault[0][0] == 0x30U);
    CHECK(result.metadata.optional_headers.empty());
}

void test_metadata_parser_rejects_truncated_sections_and_keys() {
    auto truncated_sections = make_metadata();
    truncated_sections.resize(32U);
    const auto sections = SceMetadataParser{}.parse(truncated_sections, 0x1100U);
    CHECK(!sections);
    CHECK(sections.error == SceMetadataError::TruncatedSectionTable);

    auto truncated_keys = make_metadata();
    truncated_keys.resize(32U + 48U + 16U);
    const auto keys = SceMetadataParser{}.parse(truncated_keys, 0x1100U);
    CHECK(!keys);
    CHECK(keys.error == SceMetadataError::TruncatedKeyVault);
}

void test_metadata_parser_rejects_invalid_ranges_and_key_indices() {
    auto bad_range = make_metadata(0x10F8U, 16U);
    const auto range = SceMetadataParser{}.parse(bad_range, 0x1100U);
    CHECK(!range);
    CHECK(range.error == SceMetadataError::InvalidSectionRange);

    auto bad_key = make_metadata(0x1080U, 16U, 3U, 1U, 9, 1);
    const auto key = SceMetadataParser{}.parse(bad_key, 0x1100U);
    CHECK(!key);
    CHECK(key.error == SceMetadataError::InvalidEncryptionKeyIndex);

    auto bad_iv = make_metadata(0x1080U, 16U, 3U, 1U, 0, 12);
    const auto iv = SceMetadataParser{}.parse(bad_iv, 0x1100U);
    CHECK(!iv);
    CHECK(iv.error == SceMetadataError::InvalidEncryptionIvIndex);
}

void test_metadata_parser_rejects_unknown_algorithms() {
    auto bad_encryption = make_metadata(0x1080U, 16U, 0x99U);
    const auto encryption = SceMetadataParser{}.parse(bad_encryption, 0x1100U);
    CHECK(!encryption);
    CHECK(encryption.error == SceMetadataError::UnsupportedEncryptionType);

    auto bad_compression = make_metadata(0x1080U, 16U, 3U, 0x77U);
    const auto compression = SceMetadataParser{}.parse(bad_compression, 0x1100U);
    CHECK(!compression);
    CHECK(compression.error == SceMetadataError::UnsupportedCompressionType);
}

void test_metadata_parser_validates_optional_header_bounds() {
    auto metadata = make_metadata();
    // Optional header size lives at MetadataHeader + 0x14.
    put32(metadata, 20U, 0x10000U);
    const auto result = SceMetadataParser{}.parse(metadata, 0x1100U);
    CHECK(!result);
    CHECK(result.error == SceMetadataError::TruncatedOptionalHeaders);
}

void test_spkg_decoder_decrypts_and_streams_plain_segment() {
    TempDirectory temp;
    std::vector<std::uint8_t> segment(16U);
    for (std::size_t i = 0U; i < segment.size(); ++i)
        segment[i] = static_cast<std::uint8_t>(0xD0U + i);
    const auto pup_path = temp.path / "sa0.pup";
    write_bytes(pup_path, make_spkg_pup(segment));

    const PupInspection inspection = PupPackageInspector{}.inspect(pup_path);
    CHECK(inspection);
    CHECK(inspection.partitions.size() == 1U);
    CHECK(inspection.partitions[0].type_id == 0x17U);

    FakeKeyProvider keys;
    IdentityCryptoBackend crypto;
    SceSpkgMetadataDecoder decoder(keys, crypto);

    std::ostringstream output(std::ios::out | std::ios::binary);
    std::string error;
    CHECK(decoder.decode_partition_chunk(pup_path, inspection.partitions[0], output, error));
    const std::string text = output.str();
    CHECK(text.size() == segment.size());
    CHECK(std::equal(segment.begin(), segment.end(), text.begin(),
        [](std::uint8_t a, char b) { return a == static_cast<std::uint8_t>(b); }));
    CHECK(keys.last_context.sce_type == 3U);
    CHECK(keys.last_context.key_revision == 0U);
    CHECK(keys.last_context.system_version == 0x03740000ULL);
}

void test_spkg_decoder_requires_matching_metadata_key() {
    TempDirectory temp;
    const std::vector<std::uint8_t> segment(16U, 0x71U);
    const auto pup_path = temp.path / "sa0.pup";
    write_bytes(pup_path, make_spkg_pup(segment));
    const auto inspection = PupPackageInspector{}.inspect(pup_path);
    CHECK(inspection);

    FakeKeyProvider keys;
    keys.available = false;
    IdentityCryptoBackend crypto;
    SceSpkgMetadataDecoder decoder(keys, crypto);
    std::ostringstream output(std::ios::out | std::ios::binary);
    std::string error;
    CHECK(!decoder.decode_partition_chunk(pup_path, inspection.partitions[0], output, error));
    CHECK(error.find("intentionally unavailable") != std::string::npos);
}

void test_spkg_decoder_rejects_bad_metadata_padding_and_hmac_section() {
    TempDirectory temp;
    const std::vector<std::uint8_t> segment(16U, 0x51U);
    const auto path_padding = temp.path / "bad-padding.pup";
    auto bad_padding = make_spkg_pup(segment);
    // SCE entry offset is 0xA0; MetadataInfo starts at entry + 0x80 + 48.
    bad_padding[0xA0U + 0x80U + 48U + 16U] = 0xFFU;
    write_bytes(path_padding, bad_padding);

    const auto padding_inspection = PupPackageInspector{}.inspect(path_padding);
    CHECK(padding_inspection);
    FakeKeyProvider keys;
    IdentityCryptoBackend crypto;
    SceSpkgMetadataDecoder decoder(keys, crypto);
    std::ostringstream padding_output(std::ios::out | std::ios::binary);
    std::string error;
    CHECK(!decoder.decode_partition_chunk(
        path_padding, padding_inspection.partitions[0], padding_output, error));
    CHECK(error.find("padding is invalid") != std::string::npos);

    const auto path_hmac = temp.path / "hmac.pup";
    write_bytes(path_hmac, make_spkg_pup(segment, 3U, 1U, 2U));
    const auto hmac_inspection = PupPackageInspector{}.inspect(path_hmac);
    CHECK(hmac_inspection);
    std::ostringstream hmac_output(std::ios::out | std::ios::binary);
    error.clear();
    CHECK(!decoder.decode_partition_chunk(
        path_hmac, hmac_inspection.partitions[0], hmac_output, error));
    CHECK(error.find("HMAC-protected") != std::string::npos);
}

void test_spkg_decoder_supports_deflate_segments() {
    TempDirectory temp;
    std::vector<std::uint8_t> original(256U, 0x4BU);
    uLongf compressed_size = compressBound(static_cast<uLong>(original.size()));
    std::vector<std::uint8_t> compressed(static_cast<std::size_t>(compressed_size));
    CHECK(compress2(compressed.data(), &compressed_size, original.data(),
                    static_cast<uLong>(original.size()), Z_BEST_COMPRESSION) == Z_OK);
    compressed.resize(static_cast<std::size_t>(compressed_size));

    const auto pup_path = temp.path / "compressed.pup";
    write_bytes(pup_path, make_spkg_pup(compressed, 1U, 2U));
    const auto inspection = PupPackageInspector{}.inspect(pup_path);
    CHECK(inspection);

    FakeKeyProvider keys;
    IdentityCryptoBackend crypto;
    SceSpkgDecodeLimits limits{};
    limits.maximum_decompressed_segment_size = 1024U;
    SceSpkgMetadataDecoder decoder(keys, crypto, limits);

    std::ostringstream output(std::ios::out | std::ios::binary);
    std::string error;
    CHECK(decoder.decode_partition_chunk(pup_path, inspection.partitions[0], output, error));
    const std::string decoded = output.str();
    CHECK(decoded.size() == original.size());
    CHECK(std::equal(original.begin(), original.end(), decoded.begin(),
        [](std::uint8_t a, char b) { return a == static_cast<std::uint8_t>(b); }));
}

void test_spkg_decoder_rejects_modified_sce_header() {
    TempDirectory temp;
    const std::vector<std::uint8_t> segment(16U, 0x33U);
    const auto pup_path = temp.path / "modified.pup";
    write_bytes(pup_path, make_spkg_pup(segment));
    auto inspection = PupPackageInspector{}.inspect(pup_path);
    CHECK(inspection);

    inspection.partitions[0].sce_key_revision = 1U;
    FakeKeyProvider keys;
    IdentityCryptoBackend crypto;
    SceSpkgMetadataDecoder decoder(keys, crypto);
    std::ostringstream output(std::ios::out | std::ios::binary);
    std::string error;
    CHECK(!decoder.decode_partition_chunk(pup_path, inspection.partitions[0], output, error));
    CHECK(error.find("changed after PUP inspection") != std::string::npos);
}

void test_spkg_decoder_rejects_modified_spkg_header_cache() {
    TempDirectory temp;
    const std::vector<std::uint8_t> segment(16U, 0x62U);
    const auto pup_path = temp.path / "modified-spkg.pup";
    write_bytes(pup_path, make_spkg_pup(segment));
    auto inspection = PupPackageInspector{}.inspect(pup_path);
    CHECK(inspection);

    inspection.partitions[0].spkg.flags ^= 1U;
    FakeKeyProvider keys;
    IdentityCryptoBackend crypto;
    SceSpkgMetadataDecoder decoder(keys, crypto);
    std::ostringstream output(std::ios::out | std::ios::binary);
    std::string error;
    CHECK(!decoder.decode_partition_chunk(pup_path, inspection.partitions[0], output, error));
    CHECK(error.find("SPKG header changed after PUP inspection") != std::string::npos);
}

void test_spkg_decoder_rejects_segments_outside_package_data_area() {
    TempDirectory temp;
    const std::vector<std::uint8_t> segment(16U, 0x63U);
    auto bytes = make_spkg_pup(segment);
    const std::size_t metadata_section_offset = 0xA0U + 0x80U + 48U + 64U + 32U;
    put64(bytes, metadata_section_offset, 0x1000U);
    const auto pup_path = temp.path / "bad-segment-range.pup";
    write_bytes(pup_path, bytes);
    const auto inspection = PupPackageInspector{}.inspect(pup_path);
    CHECK(inspection);

    FakeKeyProvider keys;
    IdentityCryptoBackend crypto;
    SceSpkgMetadataDecoder decoder(keys, crypto);
    std::ostringstream output(std::ios::out | std::ios::binary);
    std::string error;
    CHECK(!decoder.decode_partition_chunk(pup_path, inspection.partitions[0], output, error));
    CHECK(error.find("declared SPKG package data area") != std::string::npos);
}

#if defined(VITABRU_HAS_OPENSSL) && VITABRU_HAS_OPENSSL
std::vector<std::uint8_t> from_hex(const std::string& hex) {
    if ((hex.size() & 1U) != 0U) throw Failure("hex fixture length is odd");
    std::vector<std::uint8_t> bytes;
    for (std::size_t i = 0U; i < hex.size(); i += 2U)
        bytes.push_back(static_cast<std::uint8_t>(std::stoul(hex.substr(i, 2U), nullptr, 16)));
    return bytes;
}

void test_openssl_backend_matches_aes_cbc_known_answer() {
    OpenSslSceCryptoBackend crypto;
    const auto ciphertext = from_hex("7649abac8119b246cee98e9b12e9197d");
    const auto expected = from_hex("6bc1bee22e409f96e93d7e117393172a");
    const auto key_vec = from_hex("2b7e151628aed2a6abf7158809cf4f3c");
    const auto iv_vec = from_hex("000102030405060708090a0b0c0d0e0f");
    std::array<std::uint8_t,16U> key{}, iv{};
    std::copy(key_vec.begin(), key_vec.end(), key.begin());
    std::copy(iv_vec.begin(), iv_vec.end(), iv.begin());
    std::vector<std::uint8_t> plaintext;
    std::string error;
    CHECK(crypto.decrypt_aes128_cbc_no_padding(ciphertext, key, iv, plaintext, error));
    CHECK(plaintext == expected);
}

void test_openssl_backend_matches_aes256_cbc_known_answer() {
    OpenSslSceCryptoBackend crypto;
    const auto ciphertext = from_hex("f58c4c04d6e5f1ba779eabfb5f7bfbd6");
    const auto expected = from_hex("6bc1bee22e409f96e93d7e117393172a");
    const auto key_vec = from_hex("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4");
    const auto iv_vec = from_hex("000102030405060708090a0b0c0d0e0f");
    std::array<std::uint8_t,32U> key{};
    std::array<std::uint8_t,16U> iv{};
    std::copy(key_vec.begin(), key_vec.end(), key.begin());
    std::copy(iv_vec.begin(), iv_vec.end(), iv.begin());
    std::vector<std::uint8_t> plaintext;
    std::string error;
    CHECK(crypto.decrypt_aes256_cbc_no_padding(ciphertext, key, iv, plaintext, error));
    CHECK(plaintext == expected);
}

void test_openssl_backend_matches_aes_ctr_known_answer() {
    OpenSslSceCryptoBackend crypto;
    const auto ciphertext = from_hex("874d6191b620e3261bef6864990db6ce");
    const auto expected = from_hex("6bc1bee22e409f96e93d7e117393172a");
    const auto key_vec = from_hex("2b7e151628aed2a6abf7158809cf4f3c");
    const auto iv_vec = from_hex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
    std::array<std::uint8_t,16U> key{}, iv{};
    std::copy(key_vec.begin(), key_vec.end(), key.begin());
    std::copy(iv_vec.begin(), iv_vec.end(), iv.begin());
    std::string cipher_string(ciphertext.begin(), ciphertext.end());
    std::istringstream input(cipher_string, std::ios::in | std::ios::binary);
    std::ostringstream output(std::ios::out | std::ios::binary);
    std::string error;
    CHECK(crypto.decrypt_aes128_ctr_stream(input, ciphertext.size(), key, iv, output, error));
    const std::string actual = output.str();
    CHECK(actual.size() == expected.size());
    CHECK(std::equal(expected.begin(), expected.end(), actual.begin(),
        [](std::uint8_t a, char b) { return a == static_cast<std::uint8_t>(b); }));
}
#endif

} // namespace

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"metadata section and key-vault parsing", test_metadata_parser_reads_sections_and_key_vault},
        {"metadata table/key-vault bounds", test_metadata_parser_rejects_truncated_sections_and_keys},
        {"metadata range and key-index validation", test_metadata_parser_rejects_invalid_ranges_and_key_indices},
        {"metadata algorithm validation", test_metadata_parser_rejects_unknown_algorithms},
        {"metadata optional-header bounds", test_metadata_parser_validates_optional_header_bounds},
        {"known SCE signature algorithm identifiers", test_metadata_parser_accepts_known_signature_algorithms},
        {"unknown SCE signature algorithm rejection", test_metadata_parser_rejects_unknown_signature_algorithms},
        {"exact in-memory metadata key-table resolution", test_key_table_provider_matches_exact_context_and_inclusive_bounds},
        {"metadata key-table mismatch rejection", test_key_table_provider_rejects_revision_and_version_mismatches},
        {"overlapping/invalid metadata key-table rejection", test_key_table_provider_rejects_overlapping_or_invalid_records},
        {"SCE/SPKG AES metadata and segment pipeline", test_spkg_decoder_decrypts_and_streams_plain_segment},
        {"firmware key-provider requirement", test_spkg_decoder_requires_matching_metadata_key},
        {"metadata padding and HMAC rejection", test_spkg_decoder_rejects_bad_metadata_padding_and_hmac_section},
        {"DEFLATE segment decoding", test_spkg_decoder_supports_deflate_segments},
        {"SCE header stale-data rejection", test_spkg_decoder_rejects_modified_sce_header},
        {"SPKG header stale-data rejection", test_spkg_decoder_rejects_modified_spkg_header_cache},
        {"SPKG package-data segment range", test_spkg_decoder_rejects_segments_outside_package_data_area},
#if defined(VITABRU_HAS_OPENSSL) && VITABRU_HAS_OPENSSL
        {"OpenSSL AES-CBC known-answer", test_openssl_backend_matches_aes_cbc_known_answer},
        {"OpenSSL AES-256-CBC known-answer", test_openssl_backend_matches_aes256_cbc_known_answer},
        {"OpenSSL AES-CTR known-answer", test_openssl_backend_matches_aes_ctr_known_answer},
#endif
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
    std::cout << passed << " SCE metadata tests passed\n";
    return 0;
}
