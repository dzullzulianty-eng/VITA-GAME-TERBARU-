#include "vitabru/armv7/elf_loader.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>
#include <zlib.h>

namespace vitabru::armv7 {
namespace {
constexpr std::uint32_t kSelfMagic = 0x00454353U; // bytes "SCE\0" in little-endian
constexpr std::uint16_t kElfMachineArm = 40U;
constexpr std::uint16_t kEtExec = 2U;
constexpr std::uint16_t kEtDyn = 3U;
constexpr std::uint16_t kEtSceExec = 0xFE00U;
constexpr std::uint16_t kEtSceRelExec = 0xFE04U;
constexpr std::uint32_t kPtLoad = 1U;
constexpr std::uint32_t kPtSceRela = 0x60000000U;
constexpr std::uint32_t kPfExecute = 1U;
constexpr std::uint32_t kPfWrite = 2U;
constexpr std::uint32_t kPfRead = 4U;
constexpr std::uint32_t kPageSize = kArmv7SmallPageSize;
constexpr std::uint32_t kPageMask = kPageSize - 1U;
constexpr std::uint64_t kAddressSpaceEnd = std::uint64_t{1} << 32U;
constexpr std::size_t kElf32HeaderSize = 52U;
constexpr std::size_t kElf32ProgramHeaderSize = 32U;
constexpr std::size_t kSelfHeaderSize = 0x80U;
constexpr std::size_t kSelfAppInfoSize = 0x20U;
constexpr std::size_t kSelfSegmentInfoSize = 0x20U;
constexpr std::uint32_t kSelfHeaderVersionVita = 3U;
constexpr std::uint16_t kSelfHeaderType = 1U;
constexpr std::uint32_t kSelfTypeNpdrm = 8U;
constexpr std::uint32_t kSelfTypeUser = 0xDU;

struct ParseFailure {
    LoadError error;
    std::string message;
};

struct ProgramSegment {
    std::uint32_t virtual_address{};
    std::uint32_t file_size{};
    std::uint32_t memory_size{};
    std::uint32_t flags{};
    std::uint32_t alignment{};
    std::uint8_t segment_index{};
    // Includes an initially zero-filled BSS tail so relocations can target any PT_LOAD bytes.
    std::vector<std::uint8_t> contents{};
};

struct RelocationPayload {
    std::vector<std::uint8_t> contents{};
};

struct ParsedImage {
    ExecutableFormat format{ExecutableFormat::Elf32};
    std::uint16_t elf_type{};
    std::uint32_t entry{};
    std::uint32_t module_info_address{};
    bool has_entry_point{true};
    bool relocatable{false};
    std::vector<ProgramSegment> load_segments{};
};

[[nodiscard]] bool range_valid(std::uint64_t offset, std::uint64_t length,
                               std::size_t total_size) noexcept {
    return offset <= total_size && length <= static_cast<std::uint64_t>(total_size) - offset;
}

[[nodiscard]] bool ranges_overlap(std::uint64_t first, std::uint64_t first_size,
                                  std::uint64_t second, std::uint64_t second_size) noexcept {
    return first < second + second_size && second < first + first_size;
}

[[nodiscard]] std::uint16_t read_u16(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(bytes[offset]) |
           static_cast<std::uint16_t>(static_cast<std::uint16_t>(bytes[offset + 1U]) << 8U);
}

[[nodiscard]] std::uint32_t read_u32(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1U]) << 8U) |
           (static_cast<std::uint32_t>(bytes[offset + 2U]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 3U]) << 24U);
}

[[nodiscard]] std::uint64_t read_u64(std::span<const std::uint8_t> bytes, std::size_t offset) {
    return static_cast<std::uint64_t>(read_u32(bytes, offset)) |
           (static_cast<std::uint64_t>(read_u32(bytes, offset + 4U)) << 32U);
}

[[nodiscard]] std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) {
    const std::uint64_t mask = alignment - 1U;
    if (value > std::numeric_limits<std::uint64_t>::max() - mask)
        throw ParseFailure{LoadError::ImageTooLarge, "Segment page alignment overflows"};
    return (value + mask) & ~mask;
}

[[nodiscard]] PagePermissions decode_permissions(std::uint32_t flags) {
    return PagePermissions{
        (flags & kPfRead) != 0U,
        (flags & kPfWrite) != 0U,
        (flags & kPfExecute) != 0U,
        true
    };
}


[[nodiscard]] bool zero_bytes(std::span<const std::uint8_t> bytes) noexcept {
    return std::all_of(bytes.begin(), bytes.end(), [](std::uint8_t value) { return value == 0U; });
}

[[nodiscard]] std::vector<std::uint8_t> inflate_exact(std::span<const std::uint8_t> compressed,
                                                       std::size_t expected_size) {
    if (compressed.size() > std::numeric_limits<uInt>::max() ||
        expected_size > std::numeric_limits<uInt>::max()) {
        throw ParseFailure{LoadError::ImageTooLarge, "Compressed SELF segment exceeds zlib's bounded input/output window"};
    }
    std::vector<std::uint8_t> output(expected_size);
    std::uint8_t empty_output = 0U;
    z_stream stream{};
    stream.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(compressed.data()));
    stream.avail_in = static_cast<uInt>(compressed.size());
    stream.next_out = expected_size == 0U ? &empty_output : output.data();
    stream.avail_out = expected_size == 0U ? 1U : static_cast<uInt>(expected_size);

    if (inflateInit(&stream) != Z_OK)
        throw ParseFailure{LoadError::OutOfMemory, "zlib could not initialize the FSELF decompression stream"};

    const int status = inflate(&stream, Z_FINISH);
    const uLong total_out = stream.total_out;
    const uInt remaining = stream.avail_in;
    const Bytef* remaining_data = stream.next_in;
    const bool exact_output = total_out == expected_size;
    bool padding_is_zero = remaining <= 3U;
    if (padding_is_zero) {
        for (uInt i = 0U; i < remaining; ++i) {
            if (remaining_data[i] != 0U) {
                padding_is_zero = false;
                break;
            }
        }
    }
    (void)inflateEnd(&stream);

    if (status != Z_STREAM_END || !exact_output || !padding_is_zero) {
        throw ParseFailure{LoadError::InvalidSelfHeader,
                           "Compressed FSELF segment is truncated, corrupt, has the wrong output size, or invalid alignment padding"};
    }
    return output;
}

[[nodiscard]] std::vector<std::uint8_t> extract_segment_payload(
    std::span<const std::uint8_t> file, bool is_self, std::uint64_t segment_info_offset,
    std::uint16_t program_header_index, std::uint32_t p_offset, std::uint32_t expected_size,
    std::uint64_t self_file_size_bound, std::uint64_t self_header_length) {
    std::uint64_t payload_offset = p_offset;
    std::uint64_t payload_length = expected_size;
    std::uint64_t compression = 1U;

    if (is_self) {
        const std::uint64_t info_offset = segment_info_offset +
            static_cast<std::uint64_t>(program_header_index) * kSelfSegmentInfoSize;
        if (!range_valid(info_offset, kSelfSegmentInfoSize, file.size()) ||
            info_offset + kSelfSegmentInfoSize > self_header_length) {
            throw ParseFailure{LoadError::InvalidSelfHeader, "SELF segment-info record is outside the metadata header"};
        }
        const std::size_t si = static_cast<std::size_t>(info_offset);
        payload_offset = read_u64(file, si + 0x00U);
        payload_length = read_u64(file, si + 0x08U);
        compression = read_u64(file, si + 0x10U);
        const std::uint64_t encryption = read_u64(file, si + 0x18U);

        if (encryption != 2U) {
            throw ParseFailure{LoadError::EncryptedSelfUnsupported,
                               "SELF segment is encrypted; this loader does not attempt retail SELF decryption"};
        }
        if (compression != 1U && compression != 2U) {
            throw ParseFailure{LoadError::CompressedSelfUnsupported,
                               "SELF segment uses an unknown compression mode"};
        }
        if (payload_offset < self_header_length ||
            !range_valid(payload_offset, payload_length, static_cast<std::size_t>(self_file_size_bound))) {
            throw ParseFailure{LoadError::InvalidSelfHeader, "SELF segment payload offset/length is outside the declared file"};
        }
    } else if (!range_valid(payload_offset, payload_length, file.size())) {
        throw ParseFailure{LoadError::InvalidLoadSegment, "ELF segment payload extends beyond the input file"};
    }

    const auto payload = file.subspan(static_cast<std::size_t>(payload_offset),
                                      static_cast<std::size_t>(payload_length));
    if (!is_self) {
        return std::vector<std::uint8_t>(payload.begin(), payload.end());
    }
    if (compression == 2U) {
        if ((payload_length & 3U) != 0U) {
            throw ParseFailure{LoadError::InvalidSelfHeader,
                               "Compressed SELF segment storage length is not four-byte aligned"};
        }
        return inflate_exact(payload, expected_size);
    }

    if ((payload_length & 3U) != 0U ||
        payload_length < expected_size || payload_length - expected_size > 3U ||
        !zero_bytes(payload.subspan(expected_size))) {
        throw ParseFailure{LoadError::InvalidSelfHeader,
                           "Uncompressed SELF segment length does not match p_filesz or has invalid alignment padding"};
    }
    return std::vector<std::uint8_t>(payload.begin(),
                                     payload.begin() + static_cast<std::ptrdiff_t>(expected_size));
}

[[nodiscard]] std::uint32_t read_segment_u32(const ProgramSegment& segment, std::uint32_t offset) {
    if (static_cast<std::uint64_t>(offset) + 4U > segment.contents.size())
        throw ParseFailure{LoadError::RelocationsUnsupported, "Relocation target reads beyond its PT_LOAD segment"};
    return read_u32(std::span<const std::uint8_t>(segment.contents.data(), segment.contents.size()), offset);
}

void write_segment_u16(ProgramSegment& segment, std::uint32_t offset, std::uint16_t value) {
    if (static_cast<std::uint64_t>(offset) + 2U > segment.contents.size())
        throw ParseFailure{LoadError::RelocationsUnsupported, "16-bit relocation target exceeds its PT_LOAD segment"};
    segment.contents[offset] = static_cast<std::uint8_t>(value & 0xFFU);
    segment.contents[offset + 1U] = static_cast<std::uint8_t>(value >> 8U);
}

void write_segment_u32(ProgramSegment& segment, std::uint32_t offset, std::uint32_t value) {
    if (static_cast<std::uint64_t>(offset) + 4U > segment.contents.size())
        throw ParseFailure{LoadError::RelocationsUnsupported, "32-bit relocation target exceeds its PT_LOAD segment"};
    for (unsigned i = 0U; i < 4U; ++i)
        segment.contents[offset + i] = static_cast<std::uint8_t>((value >> (i * 8U)) & 0xFFU);
}

void apply_one_relocation(std::vector<ProgramSegment>& segments, std::uint8_t code,
                          std::uint8_t symbol_segment, std::uint8_t data_segment,
                          std::uint32_t offset, std::uint32_t addend) {
    if (data_segment >= segments.size() || symbol_segment >= segments.size()) {
        throw ParseFailure{LoadError::RelocationsUnsupported,
                           "SCE relocation references a PT_LOAD segment index that does not exist"};
    }
    ProgramSegment& destination = segments[data_segment];
    const ProgramSegment& symbol = segments[symbol_segment];
    if (code == 0U || code == 40U) return; // R_ARM_NONE / R_ARM_V4BX
    if (static_cast<std::uint64_t>(offset) + 4U > destination.memory_size) {
        throw ParseFailure{LoadError::RelocationsUnsupported,
                           "SCE relocation offset and patch width exceed the selected PT_LOAD memory range"};
    }
    const std::uint32_t required_alignment =
        (code == 10U || code == 47U || code == 48U) ? 2U : 4U;
    if ((offset & (required_alignment - 1U)) != 0U) {
        throw ParseFailure{LoadError::RelocationsUnsupported,
                           "SCE relocation offset is not aligned for its ARM/Thumb patch encoding"};
    }
    if (addend > symbol.memory_size) {
        throw ParseFailure{LoadError::RelocationsUnsupported,
                           "SCE relocation addend points outside the selected symbol segment"};
    }

    const std::uint64_t symbol_address_64 =
        static_cast<std::uint64_t>(symbol.virtual_address) + addend;
    const std::uint64_t place_64 =
        static_cast<std::uint64_t>(destination.virtual_address) + offset;
    if (symbol_address_64 > std::numeric_limits<std::uint32_t>::max() ||
        place_64 > std::numeric_limits<std::uint32_t>::max()) {
        throw ParseFailure{LoadError::RelocationsUnsupported, "SCE relocation address overflows 32-bit guest memory"};
    }
    const std::int64_t symbol_address = static_cast<std::int64_t>(symbol_address_64);
    const std::int64_t place = static_cast<std::int64_t>(place_64);
    const std::int64_t relative_value = symbol_address - place;
    const auto fail_opcode = []() -> void {
        throw ParseFailure{LoadError::RelocationsUnsupported,
                           "SCE relocation opcode does not match its declared ARM/Thumb relocation type"};
    };

    switch (code) {
    case 2U: // R_ARM_ABS32
    case 38U: // R_ARM_TARGET1
        write_segment_u32(destination, offset, static_cast<std::uint32_t>(symbol_address));
        return;
    case 3U: // R_ARM_REL32
    case 41U: // R_ARM_TARGET2
        if (relative_value < std::numeric_limits<std::int32_t>::min() ||
            relative_value > std::numeric_limits<std::int32_t>::max())
            throw ParseFailure{LoadError::RelocationsUnsupported, "R_ARM_REL32 result is out of range"};
        write_segment_u32(destination, offset, static_cast<std::uint32_t>(relative_value));
        return;
    case 42U: { // R_ARM_PREL31
        if (relative_value < -(std::int64_t{1} << 30U) ||
            relative_value > ((std::int64_t{1} << 30U) - 1))
            throw ParseFailure{LoadError::RelocationsUnsupported, "R_ARM_PREL31 result is out of range"};
        const std::uint32_t original = read_segment_u32(destination, offset);
        write_segment_u32(destination, offset, (original & 0x80000000U) |
            (static_cast<std::uint32_t>(relative_value) & 0x7FFFFFFFU));
        return;
    }
    case 28U: // R_ARM_CALL
    case 29U: { // R_ARM_JUMP24
        const std::uint32_t instruction = read_segment_u32(destination, offset);
        if ((instruction & 0x0E000000U) != 0x0A000000U ||
            (instruction >> 28U) == 0x0FU) fail_opcode();
        const bool link_instruction = (instruction & 0x01000000U) != 0U;
        if ((code == 28U) != link_instruction) fail_opcode();
        if ((symbol_address & 1LL) != 0LL) {
            throw ParseFailure{LoadError::RelocationsUnsupported,
                               "ARM branch relocation to a Thumb target requires BLX interworking, which is not implemented"};
        }
        const std::int64_t displacement = symbol_address - (place + 8);
        if ((displacement & 3LL) != 0LL ||
            displacement < -(std::int64_t{1} << 25U) ||
            displacement >= (std::int64_t{1} << 25U))
            throw ParseFailure{LoadError::RelocationsUnsupported,
                               "ARM branch relocation is misaligned or outside its signed 26-bit range"};
        write_segment_u32(destination, offset, (instruction & 0xFF000000U) |
            (static_cast<std::uint32_t>(displacement >> 2U) & 0x00FFFFFFU));
        return;
    }
    case 10U: { // R_ARM_THM_CALL (Thumb-2 BL)
        if ((symbol_address & 1LL) == 0LL) {
            throw ParseFailure{LoadError::RelocationsUnsupported,
                               "Thumb BL relocation to an ARM target requires BLX interworking, which is not implemented"};
        }
        const std::int64_t thumb_target = symbol_address & ~std::int64_t{1};
        const std::uint16_t first = static_cast<std::uint16_t>(destination.contents[offset]) |
            static_cast<std::uint16_t>(destination.contents[offset + 1U] << 8U);
        const std::uint16_t second = static_cast<std::uint16_t>(destination.contents[offset + 2U]) |
            static_cast<std::uint16_t>(destination.contents[offset + 3U] << 8U);
        if ((first & 0xF800U) != 0xF000U || (second & 0xD000U) != 0xD000U) fail_opcode();
        const std::int64_t displacement = thumb_target - (place + 4);
        if ((displacement & 1LL) != 0LL ||
            displacement < -(std::int64_t{1} << 24U) ||
            displacement >= (std::int64_t{1} << 24U))
            throw ParseFailure{LoadError::RelocationsUnsupported,
                               "Thumb BL relocation is misaligned or outside its signed 25-bit range"};
        const std::uint32_t imm25 = static_cast<std::uint32_t>(displacement) & 0x01FFFFFFU;
        const std::uint32_t s = (imm25 >> 24U) & 1U;
        const std::uint32_t i1 = (imm25 >> 23U) & 1U;
        const std::uint32_t i2 = (imm25 >> 22U) & 1U;
        const std::uint32_t j1 = (~(i1 ^ s)) & 1U;
        const std::uint32_t j2 = (~(i2 ^ s)) & 1U;
        const std::uint16_t new_first = static_cast<std::uint16_t>(
            (first & 0xF800U) | (s << 10U) | ((imm25 >> 12U) & 0x03FFU));
        const std::uint16_t new_second = static_cast<std::uint16_t>(
            (second & 0xD000U) | (j1 << 13U) | (j2 << 11U) | ((imm25 >> 1U) & 0x07FFU));
        write_segment_u16(destination, offset, new_first);
        write_segment_u16(destination, offset + 2U, new_second);
        return;
    }
    case 43U: // R_ARM_MOVW_ABS_NC
    case 44U: { // R_ARM_MOVT_ABS
        const std::uint32_t instruction = read_segment_u32(destination, offset);
        const std::uint32_t opcode = instruction & 0x0FF00000U;
        if ((code == 43U && opcode != 0x03000000U) ||
            (code == 44U && opcode != 0x03400000U)) fail_opcode();
        const std::uint32_t value = static_cast<std::uint32_t>(symbol_address);
        const std::uint16_t immediate = static_cast<std::uint16_t>(
            code == 43U ? value & 0xFFFFU : value >> 16U);
        const std::uint32_t patched = (instruction & 0xFFF0F000U) |
            (static_cast<std::uint32_t>(immediate >> 12U) << 16U) |
            (static_cast<std::uint32_t>(immediate) & 0x0FFFU);
        write_segment_u32(destination, offset, patched);
        return;
    }
    case 47U: // R_ARM_THM_MOVW_ABS_NC
    case 48U: { // R_ARM_THM_MOVT_ABS
        const std::uint16_t first = static_cast<std::uint16_t>(destination.contents[offset]) |
            static_cast<std::uint16_t>(destination.contents[offset + 1U] << 8U);
        const std::uint16_t second = static_cast<std::uint16_t>(destination.contents[offset + 2U]) |
            static_cast<std::uint16_t>(destination.contents[offset + 3U] << 8U);
        const std::uint16_t expected_opcode = code == 47U ? 0xF240U : 0xF2C0U;
        if ((first & 0xFBF0U) != expected_opcode || (second & 0x8000U) != 0U) fail_opcode();
        const std::uint32_t value = static_cast<std::uint32_t>(symbol_address);
        const std::uint16_t immediate = static_cast<std::uint16_t>(
            code == 47U ? value & 0xFFFFU : value >> 16U);
        const std::uint16_t new_first = static_cast<std::uint16_t>(
            (first & 0xFBF0U) | ((immediate >> 12U) & 0x000FU) |
            (((immediate >> 11U) & 1U) << 10U));
        const std::uint16_t new_second = static_cast<std::uint16_t>(
            (second & 0x8F00U) | (((immediate >> 8U) & 0x7U) << 12U) |
            (immediate & 0x00FFU));
        write_segment_u16(destination, offset, new_first);
        write_segment_u16(destination, offset + 2U, new_second);
        return;
    }
    default:
        throw ParseFailure{LoadError::RelocationsUnsupported,
                           "SCE relocation uses an ARM relocation code not supported by this loader"};
    }
}

void apply_sce_relocations(const std::vector<RelocationPayload>& relocation_segments,
                           std::vector<ProgramSegment>& load_segments,
                           std::size_t maximum_records) {
    std::size_t record_count = 0U;
    for (const RelocationPayload& payload : relocation_segments) {
        std::size_t cursor = 0U;
        while (cursor < payload.contents.size()) {
            if (++record_count > maximum_records)
                throw ParseFailure{LoadError::ImageTooLarge, "SCE relocation table exceeds the configured record limit"};
            const std::span<const std::uint8_t> bytes(payload.contents.data(), payload.contents.size());
            if (payload.contents.size() - cursor < 4U)
                throw ParseFailure{LoadError::RelocationsUnsupported, "SCE relocation table ends inside a record header"};
            const std::uint32_t first = read_u32(bytes, cursor);
            const std::uint8_t format = static_cast<std::uint8_t>(first & 0x0FU);
            const std::uint8_t symbol_segment = static_cast<std::uint8_t>((first >> 4U) & 0x0FU);
            const std::uint8_t code = static_cast<std::uint8_t>((first >> 8U) & 0xFFU);
            const std::uint8_t data_segment = static_cast<std::uint8_t>((first >> 16U) & 0x0FU);
            std::uint32_t offset = 0U;
            std::uint32_t addend = 0U;
            std::size_t record_size = 0U;

            if (format == 1U) {
                record_size = 8U;
                if (payload.contents.size() - cursor < record_size)
                    throw ParseFailure{LoadError::RelocationsUnsupported, "SCE short relocation record is truncated"};
                const std::uint32_t second = read_u32(bytes, cursor + 4U);
                offset = (((second & 0x000FFFFFU) << 12U) |
                          ((first >> 20U) & 0x00000FFFU));
                addend = (second >> 20U) & 0x00000FFFU;
            } else if (format == 0U) {
                record_size = 12U;
                if (payload.contents.size() - cursor < record_size)
                    throw ParseFailure{LoadError::RelocationsUnsupported, "SCE long relocation record is truncated"};
                const std::uint8_t code2 = static_cast<std::uint8_t>((first >> 20U) & 0xFFU);
                const std::uint8_t distance2 = static_cast<std::uint8_t>((first >> 28U) & 0x0FU);
                if (code2 != 0U || distance2 != 0U)
                    throw ParseFailure{LoadError::RelocationsUnsupported,
                                       "SCE long relocation requests a second patch; dual-patch records are rejected until separately verified"};
                addend = read_u32(bytes, cursor + 4U);
                offset = read_u32(bytes, cursor + 8U);
            } else {
                throw ParseFailure{LoadError::RelocationsUnsupported, "SCE relocation record has an unknown format nibble"};
            }
            apply_one_relocation(load_segments, code, symbol_segment, data_segment, offset, addend);
            cursor += record_size;
        }
    }
}

[[nodiscard]] ParsedImage parse_image(std::span<const std::uint8_t> file,
                                      const ExecutableLoaderConfig& config) {
    if (file.size() < 4U)
        throw ParseFailure{LoadError::UnsupportedFormat, "Input is too small to contain an ELF or SELF signature"};

    const std::uint32_t magic = read_u32(file, 0U);
    bool is_self = false;
    std::uint64_t elf_header_offset = 0U;
    std::uint64_t program_header_offset_override = 0U;
    std::uint64_t segment_info_offset = 0U;
    std::uint64_t self_header_length = 0U;
    std::uint64_t self_file_size_bound = file.size();

    if (magic == kSelfMagic) {
        is_self = true;
        if (file.size() < kSelfHeaderSize)
            throw ParseFailure{LoadError::InvalidSelfHeader, "Vita SELF header is truncated"};

        const std::uint32_t version = read_u32(file, 0x04U);
        const std::uint16_t header_type = read_u16(file, 0x0AU);
        const std::uint32_t metadata_offset = read_u32(file, 0x0CU);
        self_header_length = read_u64(file, 0x10U);
        const std::uint64_t elf_file_size = read_u64(file, 0x18U);
        const std::uint64_t self_file_size = read_u64(file, 0x20U);
        self_file_size_bound = self_file_size;
        const std::uint64_t app_info_offset = read_u64(file, 0x38U);
        elf_header_offset = read_u64(file, 0x40U);
        program_header_offset_override = read_u64(file, 0x48U);
        segment_info_offset = read_u64(file, 0x58U);

        if (version != kSelfHeaderVersionVita)
            throw ParseFailure{LoadError::UnsupportedSelfVersion, "Only Vita SELF header version 3 is supported"};
        if (header_type != kSelfHeaderType)
            throw ParseFailure{LoadError::InvalidSelfHeader, "SELF header type is not a Vita SELF container"};
        if (self_header_length < 0x1000U || self_header_length > file.size() ||
            metadata_offset < kSelfHeaderSize || metadata_offset >= self_header_length ||
            self_file_size < self_header_length || self_file_size > file.size() ||
            elf_file_size < kElf32HeaderSize || elf_file_size > config.maximum_file_size) {
            throw ParseFailure{LoadError::InvalidSelfHeader, "SELF file/header length or metadata offset is invalid"};
        }
        if (!range_valid(app_info_offset, kSelfAppInfoSize, file.size()) ||
            app_info_offset + kSelfAppInfoSize > self_header_length) {
            throw ParseFailure{LoadError::InvalidSelfHeader, "SELF app-info record is outside the header"};
        }
        const std::uint32_t self_type = read_u32(file, static_cast<std::size_t>(app_info_offset) + 0x0CU);
        if (self_type != kSelfTypeNpdrm && self_type != kSelfTypeUser)
            throw ParseFailure{LoadError::UnsupportedSelfType, "This loader accepts user application FSELF/SELF types only"};

        if (!range_valid(elf_header_offset, kElf32HeaderSize, file.size()) ||
            elf_header_offset + kElf32HeaderSize > self_header_length ||
            program_header_offset_override >= self_header_length ||
            segment_info_offset >= self_header_length ||
            (elf_header_offset & 3U) != 0U || (program_header_offset_override & 3U) != 0U ||
            (segment_info_offset & 7U) != 0U ||
            elf_header_offset < app_info_offset + kSelfAppInfoSize) {
            throw ParseFailure{LoadError::InvalidSelfHeader, "SELF embedded ELF/program/segment table offsets are invalid"};
        }
    } else if (file[0] != 0x7FU || file[1] != 'E' || file[2] != 'L' || file[3] != 'F') {
        throw ParseFailure{LoadError::UnsupportedFormat, "Input magic is neither ELF32 nor Vita SELF (SCE\\0)"};
    }

    if (!range_valid(elf_header_offset, kElf32HeaderSize, file.size()))
        throw ParseFailure{LoadError::InvalidElfHeader, "ELF32 header is truncated"};

    const std::size_t eh = static_cast<std::size_t>(elf_header_offset);
    if (file[eh] != 0x7FU || file[eh + 1U] != 'E' || file[eh + 2U] != 'L' || file[eh + 3U] != 'F')
        throw ParseFailure{LoadError::InvalidElfHeader, "Embedded payload does not contain an ELF header"};
    if (file[eh + 4U] != 1U || file[eh + 5U] != 1U || file[eh + 6U] != 1U)
        throw ParseFailure{LoadError::InvalidElfHeader, "ELF must be 32-bit, little-endian, version 1"};
    if (read_u16(file, eh + 0x28U) != kElf32HeaderSize)
        throw ParseFailure{LoadError::InvalidElfHeader, "ELF header size is not 52 bytes"};

    const std::uint16_t elf_type = read_u16(file, eh + 0x10U);
    const std::uint16_t machine = read_u16(file, eh + 0x12U);
    const std::uint32_t elf_version = read_u32(file, eh + 0x14U);
    const std::uint32_t entry = read_u32(file, eh + 0x18U);
    const std::uint32_t elf_program_offset = read_u32(file, eh + 0x1CU);
    const std::uint16_t program_entry_size = read_u16(file, eh + 0x2AU);
    const std::uint16_t program_count = read_u16(file, eh + 0x2CU);

    if (machine != kElfMachineArm)
        throw ParseFailure{LoadError::UnsupportedArchitecture, "ELF machine is not ARM (EM_ARM)"};
    if (elf_version != 1U)
        throw ParseFailure{LoadError::InvalidElfHeader, "ELF version field is invalid"};
    if (program_entry_size != kElf32ProgramHeaderSize || program_count == 0U ||
        program_count > config.maximum_program_headers || program_count == 0xFFFFU) {
        throw ParseFailure{LoadError::InvalidProgramHeaderTable, "ELF program-header size/count is unsupported"};
    }

    const bool relocatable = elf_type == kEtSceRelExec;
    if (elf_type == kEtDyn) {
        throw ParseFailure{LoadError::UnsupportedElfType,
                           "ET_DYN is not a Vita SCE relocatable executable; only ET_SCE_RELEXEC is handled here"};
    }
    if (elf_type != kEtExec && elf_type != kEtSceExec && !relocatable) {
        throw ParseFailure{LoadError::UnsupportedElfType,
                           "Only ET_EXEC, ET_SCE_EXEC and ET_SCE_RELEXEC images are accepted"};
    }
    if (elf_type == kEtSceExec && program_count > 5U) {
        throw ParseFailure{LoadError::InvalidProgramHeaderTable,
                           "Vita ET_SCE_EXEC supports at most five program headers"};
    }
    if (relocatable &&
        (program_count > 8U || (config.relocatable_base & kPageMask) != 0U ||
         config.relocatable_base == 0U)) {
        throw ParseFailure{LoadError::InvalidConfiguration,
                           "ET_SCE_RELEXEC requires at most eight program headers and a non-zero page-aligned relocation base"};
    }

    const std::uint64_t phdr_offset = is_self ? program_header_offset_override
                                              : elf_header_offset + elf_program_offset;
    const std::uint64_t phdr_bytes = static_cast<std::uint64_t>(program_count) * kElf32ProgramHeaderSize;
    if (!range_valid(phdr_offset, phdr_bytes, file.size()) ||
        (is_self && (phdr_offset + phdr_bytes > self_header_length ||
                     phdr_offset < elf_header_offset + kElf32HeaderSize))) {
        throw ParseFailure{LoadError::InvalidProgramHeaderTable, "Program-header table extends outside its containing image or overlaps the ELF header"};
    }

    if (!is_self && elf_program_offset < kElf32HeaderSize)
        throw ParseFailure{LoadError::InvalidProgramHeaderTable, "Raw ELF program-header table overlaps its ELF header"};

    if (is_self) {
        const std::uint64_t segment_table_bytes = static_cast<std::uint64_t>(program_count) * kSelfSegmentInfoSize;
        if (!range_valid(segment_info_offset, segment_table_bytes, file.size()) ||
            segment_info_offset + segment_table_bytes > self_header_length ||
            segment_info_offset < phdr_offset + phdr_bytes ||
            ranges_overlap(segment_info_offset, segment_table_bytes, elf_header_offset, kElf32HeaderSize)) {
            throw ParseFailure{LoadError::InvalidSelfHeader, "SELF segment-info table is truncated, overlaps another table, or extends outside its header"};
        }
    }

    if ((entry & 1U) == 0U && (entry & 3U) != 0U)
        throw ParseFailure{LoadError::InvalidElfHeader, "ARM-state ELF entry point is not word-aligned"};

    ParsedImage parsed;
    parsed.format = is_self ? ExecutableFormat::VitaSelf : ExecutableFormat::Elf32;
    parsed.elf_type = elf_type;
    parsed.entry = entry;
    parsed.relocatable = relocatable;
    parsed.load_segments.reserve(std::min<std::uint16_t>(program_count, config.maximum_load_segments));

    std::vector<RelocationPayload> relocation_segments;
    relocation_segments.reserve(3U);
    std::uint64_t total_segment_memory = 0U;
    std::size_t load_header_count = 0U;
    std::size_t relocation_header_count = 0U;

    for (std::uint16_t i = 0U; i < program_count; ++i) {
        const std::size_t ph = static_cast<std::size_t>(phdr_offset +
            static_cast<std::uint64_t>(i) * kElf32ProgramHeaderSize);
        const std::uint32_t p_type = read_u32(file, ph);
        const std::uint32_t p_offset = read_u32(file, ph + 0x04U);
        const std::uint32_t p_vaddr = read_u32(file, ph + 0x08U);
        const std::uint32_t p_paddr = read_u32(file, ph + 0x0CU);
        const std::uint32_t p_filesz = read_u32(file, ph + 0x10U);

        if (p_type == kPtSceRela) {
            if (!relocatable) {
                if (p_filesz != 0U) {
                    throw ParseFailure{LoadError::RelocationsUnsupported,
                                       "PT_SCE_RELA is only valid for ET_SCE_RELEXEC in this loader"};
                }
                continue;
            }
            if (++relocation_header_count > 3U) {
                throw ParseFailure{LoadError::InvalidProgramHeaderTable,
                                   "Vita ET_SCE_RELEXEC supports at most three PT_SCE_RELA segments"};
            }
            if (p_filesz == 0U) continue;
            if (p_filesz > config.maximum_file_size)
                throw ParseFailure{LoadError::ImageTooLarge, "PT_SCE_RELA exceeds the configured file-size limit"};
            RelocationPayload payload;
            payload.contents = extract_segment_payload(file, is_self, segment_info_offset, i,
                p_offset, p_filesz, self_file_size_bound, self_header_length);
            relocation_segments.push_back(std::move(payload));
            continue;
        }
        if (p_type != kPtLoad) continue;
        ++load_header_count;
        if ((relocatable || elf_type == kEtSceExec) && load_header_count > 3U) {
            throw ParseFailure{LoadError::InvalidProgramHeaderTable,
                               "Vita SCE executable formats support at most three PT_LOAD segments"};
        }

        ProgramSegment segment;
        segment.segment_index = static_cast<std::uint8_t>(load_header_count - 1U);
        const std::uint64_t relocated_vaddr = relocatable
            ? static_cast<std::uint64_t>(config.relocatable_base) + p_vaddr
            : p_vaddr;
        if (relocated_vaddr > std::numeric_limits<std::uint32_t>::max())
            throw ParseFailure{LoadError::InvalidLoadSegment,
                               "Relocatable PT_LOAD virtual address exceeds the 32-bit process address space"};
        segment.virtual_address = static_cast<std::uint32_t>(relocated_vaddr);
        segment.file_size = p_filesz;
        segment.memory_size = read_u32(file, ph + 0x14U);
        segment.flags = read_u32(file, ph + 0x18U);
        segment.alignment = read_u32(file, ph + 0x1CU);

        if (segment.memory_size == 0U) {
            if (segment.file_size != 0U)
                throw ParseFailure{LoadError::InvalidLoadSegment, "PT_LOAD has file data but zero memory size"};
            if (relocatable) {
                throw ParseFailure{LoadError::InvalidLoadSegment,
                                   "ET_SCE_RELEXEC cannot contain an empty PT_LOAD because relocation segment indices must remain stable"};
            }
            continue;
        }
        if (segment.file_size > segment.memory_size ||
            segment.memory_size > config.maximum_mapped_size ||
            (segment.flags & (kPfRead | kPfWrite | kPfExecute)) == 0U ||
            (segment.flags & ~(kPfRead | kPfWrite | kPfExecute)) != 0U) {
            throw ParseFailure{LoadError::InvalidLoadSegment,
                               "PT_LOAD sizes, configured memory budget or permission flags are invalid"};
        }

        const std::uint64_t virtual_end =
            static_cast<std::uint64_t>(segment.virtual_address) + segment.memory_size;
        if (virtual_end > kAddressSpaceEnd)
            throw ParseFailure{LoadError::InvalidLoadSegment, "PT_LOAD virtual range overflows 32-bit address space"};

        if (segment.alignment > 1U) {
            if ((segment.alignment & (segment.alignment - 1U)) != 0U ||
                segment.alignment > kPageSize ||
                (segment.virtual_address % segment.alignment) != (p_offset % segment.alignment)) {
                throw ParseFailure{LoadError::InvalidLoadSegment, "PT_LOAD alignment is invalid or unsupported"};
            }
        }
        if ((segment.virtual_address & kPageMask) != (p_offset & kPageMask))
            throw ParseFailure{LoadError::InvalidLoadSegment, "PT_LOAD virtual/file page offsets are incongruent"};

        total_segment_memory += segment.memory_size;
        if (total_segment_memory > config.maximum_mapped_size) {
            throw ParseFailure{LoadError::ImageTooLarge,
                               "Aggregate PT_LOAD memory size exceeds the configured image budget"};
        }
        segment.contents.assign(segment.memory_size, 0U);
        if (elf_type == kEtSceExec && load_header_count == 1U) {
            // vita-make-fself locates sce_module_info at input + p_offset + p_paddr.
            // Therefore p_paddr is an offset within the first PT_LOAD file payload.
            const std::uint64_t module_info_offset = p_paddr;
            if (module_info_offset + 0x5CU > segment.memory_size) {
                throw ParseFailure{LoadError::InvalidElfHeader,
                                   "ET_SCE_EXEC module-info p_paddr offset is outside the first PT_LOAD segment"};
            }
            parsed.module_info_address = static_cast<std::uint32_t>(
                static_cast<std::uint64_t>(segment.virtual_address) + module_info_offset);
        }
        const std::vector<std::uint8_t> payload = extract_segment_payload(
            file, is_self, segment_info_offset, i, p_offset, segment.file_size,
            self_file_size_bound, self_header_length);
        std::copy(payload.begin(), payload.end(), segment.contents.begin());
        parsed.load_segments.push_back(std::move(segment));
        if (parsed.load_segments.size() > config.maximum_load_segments)
            throw ParseFailure{LoadError::InvalidLoadSegment,
                               "ELF has more PT_LOAD segments than the configured limit"};
    }

    if (parsed.load_segments.empty())
        throw ParseFailure{LoadError::NoLoadableSegments, "ELF contains no non-empty PT_LOAD segments"};

    if (relocatable) {
        if (parsed.load_segments.size() > 3U || relocation_segments.empty())
            throw ParseFailure{LoadError::InvalidProgramHeaderTable,
                               "ET_SCE_RELEXEC requires one to three PT_LOAD segments and at least one PT_SCE_RELA table"};
        apply_sce_relocations(relocation_segments, parsed.load_segments,
                              config.maximum_relocation_records);

        // For ET_SCE_RELEXEC, e_entry identifies sce_module_info: high two bits select
        // the PT_LOAD ordinal and low 30 bits select its offset. module_start then
        // supplies the real process entry in the same segment-index/offset encoding.
        const std::uint32_t module_segment_index = entry >> 30U;
        const std::uint32_t module_info_offset = entry & 0x3FFFFFFFU;
        if (module_segment_index >= parsed.load_segments.size())
            throw ParseFailure{LoadError::InvalidElfHeader, "e_entry selects a missing module-info PT_LOAD segment"};
        const ProgramSegment& module_segment = parsed.load_segments[module_segment_index];
        constexpr std::uint32_t kModuleInfoSize = 0x5CU;
        constexpr std::uint32_t kModuleStartOffset = 0x44U;
        if (static_cast<std::uint64_t>(module_info_offset) + kModuleInfoSize > module_segment.memory_size ||
            static_cast<std::uint64_t>(module_info_offset) + kModuleStartOffset + 4U > module_segment.contents.size()) {
            throw ParseFailure{LoadError::InvalidElfHeader, "sce_module_info record is truncated or outside its PT_LOAD segment"};
        }
        parsed.module_info_address = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(module_segment.virtual_address) + module_info_offset);
        const std::uint32_t module_start =
            read_u32(std::span<const std::uint8_t>(module_segment.contents.data(), module_segment.contents.size()),
                     module_info_offset + kModuleStartOffset);
        if (module_start == 0U) {
            // Shared PRX modules may export libraries without a module_start entry.
            parsed.has_entry_point = false;
        } else {
        const std::uint32_t start_segment_index = module_start >> 30U;
        const std::uint32_t start_offset = module_start & 0x3FFFFFFFU;
        if (start_segment_index != module_segment_index) {
            throw ParseFailure{LoadError::EntryPointNotExecutable,
                               "module_start segment index must match the PT_LOAD segment containing sce_module_info"};
        }
        if (start_segment_index >= parsed.load_segments.size())
            throw ParseFailure{LoadError::EntryPointNotExecutable, "module_start selects a missing PT_LOAD segment"};
        const ProgramSegment& start_segment = parsed.load_segments[start_segment_index];
        if (start_offset >= start_segment.memory_size)
            throw ParseFailure{LoadError::EntryPointNotExecutable, "module_start offset lies outside its PT_LOAD segment"};
        const std::uint64_t resolved_entry =
            static_cast<std::uint64_t>(start_segment.virtual_address) + start_offset;
        if (resolved_entry > std::numeric_limits<std::uint32_t>::max())
            throw ParseFailure{LoadError::EntryPointNotExecutable, "Resolved module_start overflows the guest address space"};
        parsed.entry = static_cast<std::uint32_t>(resolved_entry);
        }
    }

    if (parsed.has_entry_point && (parsed.entry & 1U) == 0U && (parsed.entry & 3U) != 0U)
        throw ParseFailure{LoadError::InvalidElfHeader, "ARM-state ELF entry point is not word-aligned"};

    std::uint64_t total_mapped = 0U;
    std::uint64_t previous_page_end = 0U;
    bool have_previous_page = false;
    bool entry_is_executable = false;
    const std::uint32_t entry_address = parsed.entry & ~1U;

    for (const ProgramSegment& segment : parsed.load_segments) {
        const std::uint64_t page_base = static_cast<std::uint64_t>(segment.virtual_address) & ~static_cast<std::uint64_t>(kPageMask);
        const std::uint64_t page_offset = segment.virtual_address - page_base;
        const std::uint64_t mapped_size = align_up(page_offset + segment.memory_size, kPageSize);
        const std::uint64_t page_end = page_base + mapped_size;
        if (have_previous_page && page_base < previous_page_end)
            throw ParseFailure{LoadError::InvalidLoadSegment, "PT_LOAD virtual page ranges overlap"};
        have_previous_page = true;
        previous_page_end = page_end;

        total_mapped += mapped_size;
        if (total_mapped > config.maximum_mapped_size)
            throw ParseFailure{LoadError::ImageTooLarge, "Mapped PT_LOAD image exceeds configured memory budget"};

        const std::uint64_t segment_end = static_cast<std::uint64_t>(segment.virtual_address) + segment.memory_size;
        if (parsed.has_entry_point && (segment.flags & kPfExecute) != 0U &&
            entry_address >= segment.virtual_address &&
            static_cast<std::uint64_t>(entry_address) < segment_end) {
            entry_is_executable = true;
        }
    }

    if (parsed.has_entry_point && !entry_is_executable)
        throw ParseFailure{LoadError::EntryPointNotExecutable, "ELF entry point is not inside an executable PT_LOAD segment"};

    std::sort(parsed.load_segments.begin(), parsed.load_segments.end(),
              [](const ProgramSegment& lhs, const ProgramSegment& rhs) {
                  return lhs.virtual_address < rhs.virtual_address;
              });

    return parsed;
}

[[nodiscard]] LoadResult failure(LoadError error, std::string message) {
    LoadResult result;
    result.error = error;
    result.message = std::move(message);
    return result;
}

} // namespace

const char* load_error_name(LoadError error) noexcept {
    switch (error) {
    case LoadError::None: return "none";
    case LoadError::AlreadyLoaded: return "already-loaded";
    case LoadError::InvalidConfiguration: return "invalid-configuration";
    case LoadError::FileTooLarge: return "file-too-large";
    case LoadError::UnsupportedFormat: return "unsupported-format";
    case LoadError::InvalidSelfHeader: return "invalid-self-header";
    case LoadError::UnsupportedSelfVersion: return "unsupported-self-version";
    case LoadError::UnsupportedSelfType: return "unsupported-self-type";
    case LoadError::UnsupportedEncryptedContent: return "unsupported-encrypted-content";
    case LoadError::CompressedSelfUnsupported: return "compressed-self-unsupported";
    case LoadError::InvalidElfHeader: return "invalid-elf-header";
    case LoadError::UnsupportedArchitecture: return "unsupported-architecture";
    case LoadError::UnsupportedElfType: return "unsupported-elf-type";
    case LoadError::RelocationsUnsupported: return "relocations-unsupported";
    case LoadError::InvalidProgramHeaderTable: return "invalid-program-header-table";
    case LoadError::InvalidLoadSegment: return "invalid-load-segment";
    case LoadError::NoLoadableSegments: return "no-loadable-segments";
    case LoadError::EntryPointNotExecutable: return "entry-point-not-executable";
    case LoadError::ImageTooLarge: return "image-too-large";
    case LoadError::PhysicalPoolUnavailable: return "physical-pool-unavailable";
    case LoadError::VirtualMappingConflict: return "virtual-mapping-conflict";
    case LoadError::MemoryAccessFailure: return "memory-access-failure";
    case LoadError::OutOfMemory: return "out-of-memory";
    }
    return "unknown";
}

VitaExecutableLoader::VitaExecutableLoader(PhysicalMemory& physical_memory, VirtualMemory& virtual_memory,
                                           ExecutableLoaderConfig config)
    : physical_memory_(physical_memory), virtual_memory_(virtual_memory), config_(config) {}

VitaExecutableLoader::~VitaExecutableLoader() { unload(); }

LoadResult VitaExecutableLoader::load(std::span<const std::uint8_t> file) {
    if (loaded_) return failure(LoadError::AlreadyLoaded, "An executable is already loaded; unload it before loading another image");
    if (config_.physical_pool_size == 0U ||
        (config_.physical_pool_base & kPageMask) != 0U ||
        (config_.physical_pool_size & kPageMask) != 0U ||
        config_.maximum_file_size == 0U || config_.maximum_mapped_size == 0U ||
        config_.maximum_program_headers == 0U || config_.maximum_load_segments == 0U ||
        config_.maximum_relocation_records == 0U ||
        static_cast<std::uint64_t>(config_.physical_pool_base) + config_.physical_pool_size > kAddressSpaceEnd) {
        return failure(LoadError::InvalidConfiguration, "Physical pool and loader limits must be non-zero, page-aligned and fit the 32-bit physical address space");
    }
    if (file.empty() || file.size() > config_.maximum_file_size)
        return failure(LoadError::FileTooLarge, "Input image is empty or exceeds the configured file-size limit");

    ParsedImage parsed;
    try {
        parsed = parse_image(file, config_);
    } catch (const ParseFailure& error) {
        return failure(error.error, error.message);
    } catch (const std::bad_alloc&) {
        return failure(LoadError::OutOfMemory, "Host allocation failed while parsing executable metadata");
    }

    try {
        physical_memory_.add_region(config_.physical_pool_base, config_.physical_pool_size,
                                    PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWriteExecute,
                                    "VITA BRU executable image pool");
        pool_created_ = true;
    } catch (const std::bad_alloc&) {
        return failure(LoadError::OutOfMemory, "Host allocation failed while reserving the physical image pool");
    } catch (const std::exception& error) {
        return failure(LoadError::PhysicalPoolUnavailable,
                       std::string("Could not reserve the configured physical image pool: ") + error.what());
    }

    std::vector<LoadedSegmentInfo> loaded_segments;
    auto rollback_load = [&](LoadError error, std::string message) -> LoadResult {
        bool rollback_complete = true;
        for (std::size_t index = loaded_segments.size(); index > 0U; --index) {
            const std::size_t segment_index = index - 1U;
            const auto& segment = loaded_segments[segment_index];
            try {
                virtual_memory_.unmap(segment.virtual_base, segment.mapped_size);
                loaded_segments.erase(loaded_segments.begin() + static_cast<std::ptrdiff_t>(segment_index));
            } catch (const std::exception& cleanup_error) {
                rollback_complete = false;
                message += "; VM rollback failed: ";
                message += cleanup_error.what();
            } catch (...) {
                rollback_complete = false;
                message += "; VM rollback failed with an unknown error";
            }
        }
        segments_ = std::move(loaded_segments);
        mapped_bytes_ = 0U;
        for (const auto& segment : segments_) mapped_bytes_ += segment.mapped_size;
        if (segments_.empty() && pool_created_) {
            try {
                physical_memory_.remove_region(config_.physical_pool_base);
                pool_created_ = false;
            } catch (const std::exception& cleanup_error) {
                rollback_complete = false;
                message += "; physical pool rollback failed: ";
                message += cleanup_error.what();
            } catch (...) {
                rollback_complete = false;
                message += "; physical pool rollback failed with an unknown error";
            }
        }
        loaded_ = !rollback_complete || pool_created_ || !segments_.empty();
        LoadResult result = failure(error, std::move(message));
        result.rollback_complete = rollback_complete;
        result.residual_mappings = segments_.size();
        result.physical_pool_retained = pool_created_;
        result.mapped_bytes = mapped_bytes_;
        return result;
    };
    try {
        loaded_segments.reserve(parsed.load_segments.size());
        std::uint64_t physical_cursor = 0U;
        for (const ProgramSegment& segment : parsed.load_segments) {
            const std::uint32_t virtual_base = segment.virtual_address & ~kPageMask;
            const std::uint32_t in_page_offset = segment.virtual_address - virtual_base;
            const std::uint64_t requested_size = static_cast<std::uint64_t>(in_page_offset) + segment.memory_size;
            const std::uint64_t mapped_size_64 = align_up(requested_size, kPageSize);
            if (mapped_size_64 > std::numeric_limits<std::uint32_t>::max() ||
                physical_cursor + mapped_size_64 > config_.physical_pool_size) {
                throw ParseFailure{LoadError::ImageTooLarge, "PT_LOAD segments do not fit the configured physical pool"};
            }
            const auto mapped_size = static_cast<std::uint32_t>(mapped_size_64);
            const auto physical_base = static_cast<std::uint32_t>(
                static_cast<std::uint64_t>(config_.physical_pool_base) + physical_cursor);
            const PagePermissions permissions = decode_permissions(segment.flags);
            virtual_memory_.map(virtual_base, physical_base, mapped_size, permissions,
                                MappingSize::SmallPage4KiB);
            loaded_segments.push_back(LoadedSegmentInfo{
                virtual_base, physical_base, mapped_size, segment.virtual_address,
                segment.memory_size, segment.file_size, segment.flags, segment.segment_index
            });
            const std::uint32_t destination = physical_base + in_page_offset;
            if (segment.contents.size() != segment.memory_size) {
                throw ParseFailure{LoadError::InvalidLoadSegment,
                                   "Materialized PT_LOAD contents do not match p_memsz"};
            }
            for (std::uint32_t byte = 0U; byte < segment.memory_size; ++byte) {
                physical_memory_.write8(destination + byte, segment.contents[byte]);
            }
            physical_cursor += mapped_size_64;
        }
    } catch (const ParseFailure& error) {
        return rollback_load(error.error, error.message);
    } catch (const MemoryFault& error) {
        return rollback_load(LoadError::MemoryAccessFailure, error.what());
    } catch (const std::invalid_argument& error) {
        return rollback_load(LoadError::VirtualMappingConflict, error.what());
    } catch (const std::bad_alloc&) {
        return rollback_load(LoadError::OutOfMemory, "Host allocation failed while mapping executable segments");
    } catch (const std::exception& error) {
        return rollback_load(LoadError::MemoryAccessFailure, error.what());
    } catch (...) {
        return rollback_load(LoadError::MemoryAccessFailure, "Unknown failure while mapping executable segments");
    }

    segments_ = std::move(loaded_segments);
    entry_point_ = parsed.has_entry_point ? (parsed.entry & ~1U) : 0U;
    module_info_address_ = parsed.module_info_address;
    thumb_entry_ = parsed.has_entry_point && (parsed.entry & 1U) != 0U;
    has_entry_point_ = parsed.has_entry_point;
    format_ = parsed.format;
    elf_type_ = parsed.elf_type;
    mapped_bytes_ = 0U;
    for (const LoadedSegmentInfo& segment : segments_) mapped_bytes_ += segment.mapped_size;
    loaded_ = true;

    LoadResult result;
    result.format = format_;
    result.elf_type = elf_type_;
    result.entry_point = entry_point_;
    result.thumb_entry = thumb_entry_;
    result.has_entry_point = has_entry_point_;
    result.loaded_segments = segments_.size();
    result.mapped_bytes = mapped_bytes_;
    return result;
}

UnloadResult VitaExecutableLoader::unload_checked() {
    UnloadResult result;
    result.physical_pool_released = !pool_created_;
    std::vector<LoadedSegmentInfo> remaining;
    try {
        remaining.reserve(segments_.size());
    } catch (const std::bad_alloc&) {
        result.complete = false;
        result.message = "Could not allocate cleanup bookkeeping; mappings were left untouched";
        result.mappings_remaining = segments_.size();
        return result;
    }
    for (auto it = segments_.rbegin(); it != segments_.rend(); ++it) {
        try {
            virtual_memory_.unmap(it->virtual_base, it->mapped_size);
        } catch (const std::exception& error) {
            remaining.push_back(*it);
            if (result.message.empty()) result.message = error.what();
            result.complete = false;
        } catch (...) {
            remaining.push_back(*it);
            if (result.message.empty()) result.message = "Unknown VM unmap failure";
            result.complete = false;
        }
    }
    std::reverse(remaining.begin(), remaining.end());
    segments_ = std::move(remaining);
    result.mappings_remaining = segments_.size();
    mapped_bytes_ = 0U;
    for (const auto& segment : segments_) mapped_bytes_ += segment.mapped_size;
    if (segments_.empty() && pool_created_) {
        try {
            physical_memory_.remove_region(config_.physical_pool_base);
            pool_created_ = false;
            result.physical_pool_released = true;
        } catch (const std::exception& error) {
            result.complete = false;
            result.message += result.message.empty() ? error.what() :
                std::string("; physical pool release failed: ") + error.what();
        } catch (...) {
            result.complete = false;
            result.message += "; physical pool release failed with an unknown error";
        }
    } else if (pool_created_) {
        result.physical_pool_released = false;
        result.complete = false;
    }
    if (result.complete) {
        loaded_ = false;
        entry_point_ = 0U;
        module_info_address_ = 0U;
        thumb_entry_ = false;
        has_entry_point_ = false;
        mapped_bytes_ = 0U;
        elf_type_ = 0U;
        format_ = ExecutableFormat::Elf32;
    } else {
        loaded_ = true;
    }
    return result;
}

void VitaExecutableLoader::unload() noexcept {
    try { (void)unload_checked(); } catch (...) {}
}

void VitaExecutableLoader::initialize_cpu(Armv7Cpu& cpu) const {
    if (!loaded_) throw std::logic_error("Cannot initialize the CPU before a successful executable load");
    if (!has_entry_point_) {
        throw std::logic_error("This loaded SCE module has no module_start entrypoint and cannot be started as a process image");
    }
    cpu.reset(entry_point_, thumb_entry_);
    const std::uint32_t user_cpsr =
        (cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User);
    cpu.set_cpsr_value(user_cpsr);
}

} // namespace vitabru::armv7
