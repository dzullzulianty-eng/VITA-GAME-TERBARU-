#include "vitabru/armv7/module_linker.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace vitabru::armv7 {
namespace {

constexpr std::uint32_t kModuleInfoSize = 0x5CU;
constexpr std::uint16_t kExportRecordSize = 0x20U;
constexpr std::uint16_t kImportRecordSizeLegacy = 0x34U;
constexpr std::uint16_t kImportRecordSizeCompact = 0x24U;
constexpr std::uint16_t kImportVersion = 1U;
constexpr std::uint64_t kAddressSpaceEnd = std::uint64_t{1} << 32U;

struct ParseFailure {
    ModuleLinkError error;
    std::string message;
};

[[nodiscard]] const LoadedSegmentInfo* find_segment(
    std::span<const LoadedSegmentInfo> segments, std::uint8_t index) noexcept {
    const auto it = std::find_if(segments.begin(), segments.end(),
        [index](const LoadedSegmentInfo& segment) { return segment.segment_index == index; });
    return it == segments.end() ? nullptr : &*it;
}

[[nodiscard]] const LoadedSegmentInfo* find_segment_for_address(
    std::span<const LoadedSegmentInfo> segments, std::uint32_t address,
    std::size_t size) noexcept {
    const std::uint64_t end = static_cast<std::uint64_t>(address) + size;
    if (end > kAddressSpaceEnd || size == 0U) return nullptr;

    for (const LoadedSegmentInfo& segment : segments) {
        const std::uint64_t segment_start = segment.segment_virtual_address;
        const std::uint64_t segment_end = segment_start + segment.memory_size;
        if (address >= segment_start && end <= segment_end) return &segment;
    }
    return nullptr;
}

[[nodiscard]] std::uint32_t read_u16(VirtualMemory& memory, std::uint32_t address) {
    if (!memory.is_mapped(address, MemoryAccess::Read, MemoryPrivilege::Kernel) ||
        static_cast<std::uint64_t>(address) + 2U > kAddressSpaceEnd) {
        throw ParseFailure{ModuleLinkError::UnmappedMemory, "16-bit module metadata read is outside mapped guest memory"};
    }
    return memory.read16(address, MemoryPrivilege::Kernel);
}

[[nodiscard]] std::uint32_t read_u32(VirtualMemory& memory, std::uint32_t address) {
    if (static_cast<std::uint64_t>(address) + 4U > kAddressSpaceEnd ||
        !memory.is_mapped(address, MemoryAccess::Read, MemoryPrivilege::Kernel) ||
        !memory.is_mapped(address + 3U, MemoryAccess::Read, MemoryPrivilege::Kernel)) {
        throw ParseFailure{ModuleLinkError::UnmappedMemory, "32-bit module metadata read is outside mapped guest memory"};
    }
    return memory.read32(address, MemoryPrivilege::Kernel);
}

[[nodiscard]] std::uint32_t decode_segment_offset(
    std::uint32_t encoded, std::span<const LoadedSegmentInfo> segments,
    std::size_t required_size, const char* description) {
    const std::uint8_t segment_index = static_cast<std::uint8_t>(encoded >> 30U);
    const std::uint32_t offset = encoded & 0x3FFFFFFFU;
    const LoadedSegmentInfo* segment = find_segment(segments, segment_index);
    if (segment == nullptr ||
        static_cast<std::uint64_t>(offset) + required_size > segment->memory_size) {
        throw ParseFailure{ModuleLinkError::InvalidTableRange,
                           std::string(description) + " points outside its PT_LOAD segment"};
    }
    const std::uint64_t address =
        static_cast<std::uint64_t>(segment->segment_virtual_address) + offset;
    if (address + required_size > kAddressSpaceEnd) {
        throw ParseFailure{ModuleLinkError::InvalidTableRange,
                           std::string(description) + " overflows the guest address space"};
    }
    return static_cast<std::uint32_t>(address);
}

[[nodiscard]] std::string read_string(
    VirtualMemory& memory, std::uint32_t address,
    std::span<const LoadedSegmentInfo> segments, const ModuleParserConfig& config) {
    if (address == 0U) return {};
    const LoadedSegmentInfo* segment = find_segment_for_address(segments, address, 1U);
    if (segment == nullptr) {
        throw ParseFailure{ModuleLinkError::InvalidPointer, "Library name pointer does not reference a loaded PT_LOAD segment"};
    }

    const std::uint64_t maximum =
        std::min<std::uint64_t>(config.maximum_string_bytes,
            static_cast<std::uint64_t>(segment->segment_virtual_address) +
            segment->memory_size - address);
    std::string value;
    value.reserve(static_cast<std::size_t>(maximum));
    for (std::uint64_t i = 0U; i < maximum; ++i) {
        const std::uint64_t current = static_cast<std::uint64_t>(address) + i;
        if (current > std::numeric_limits<std::uint32_t>::max())
            throw ParseFailure{ModuleLinkError::InvalidPointer, "Library name pointer wraps the address space"};
        if (!memory.is_mapped(static_cast<std::uint32_t>(current),
                              MemoryAccess::Read, MemoryPrivilege::Kernel)) {
            throw ParseFailure{ModuleLinkError::UnmappedMemory, "Library name string crosses an unmapped guest address"};
        }
        const std::uint8_t byte = memory.read8(static_cast<std::uint32_t>(current),
                                               MemoryPrivilege::Kernel);
        if (byte == 0U) return value;
        value.push_back(static_cast<char>(byte));
    }
    throw ParseFailure{ModuleLinkError::InvalidPointer,
                       "Library name is not NUL-terminated within the configured string limit"};
}

void validate_pointer_array(
    std::uint32_t address, std::size_t count, std::span<const LoadedSegmentInfo> segments,
    const char* description) {
    if (count == 0U) return;
    if (address == 0U || count > std::numeric_limits<std::size_t>::max() / 4U ||
        find_segment_for_address(segments, address, count * 4U) == nullptr) {
        throw ParseFailure{ModuleLinkError::InvalidPointer,
                           std::string(description) + " does not fit inside one loaded PT_LOAD segment"};
    }
}

[[nodiscard]] std::vector<SceSymbolExport> parse_export_symbols(
    VirtualMemory& memory, std::uint32_t nid_table, std::uint32_t entry_table,
    std::size_t count, std::span<const LoadedSegmentInfo> segments,
    const ModuleParserConfig& config, const char* description) {
    if (count > config.maximum_symbols_per_library) {
        throw ParseFailure{ModuleLinkError::ImageTooLarge,
                           std::string(description) + " count exceeds the configured limit"};
    }
    validate_pointer_array(nid_table, count, segments, "Export NID table");
    validate_pointer_array(entry_table, count, segments, "Export entry table");

    std::vector<SceSymbolExport> symbols;
    symbols.reserve(count);
    for (std::size_t i = 0U; i < count; ++i) {
        const std::uint64_t nid_address =
            static_cast<std::uint64_t>(nid_table) + i * 4U;
        const std::uint64_t entry_address =
            static_cast<std::uint64_t>(entry_table) + i * 4U;
        if (nid_address > std::numeric_limits<std::uint32_t>::max() ||
            entry_address > std::numeric_limits<std::uint32_t>::max()) {
            throw ParseFailure{ModuleLinkError::InvalidPointer, "Export table address overflows"};
        }
        const std::uint32_t nid = read_u32(memory, static_cast<std::uint32_t>(nid_address));
        const std::uint32_t address = read_u32(memory, static_cast<std::uint32_t>(entry_address));
        if (address == 0U || find_segment_for_address(segments, address & ~1U, 1U) == nullptr) {
            throw ParseFailure{ModuleLinkError::InvalidPointer,
                               std::string(description) + " points to an address outside loaded PT_LOAD memory"};
        }
        symbols.push_back({nid, address});
    }
    return symbols;
}

[[nodiscard]] std::vector<SceSymbolImport> parse_import_symbols(
    VirtualMemory& memory, std::uint32_t nid_table, std::uint32_t entry_table,
    std::size_t count, std::size_t required_entry_size,
    std::span<const LoadedSegmentInfo> segments,
    const ModuleParserConfig& config, const char* description) {
    if (count > config.maximum_symbols_per_library) {
        throw ParseFailure{ModuleLinkError::ImageTooLarge,
                           std::string(description) + " count exceeds the configured limit"};
    }
    validate_pointer_array(nid_table, count, segments, "Import NID table");
    validate_pointer_array(entry_table, count, segments, "Import entry table");

    std::vector<SceSymbolImport> symbols;
    symbols.reserve(count);
    for (std::size_t i = 0U; i < count; ++i) {
        const std::uint64_t nid_address = static_cast<std::uint64_t>(nid_table) + i * 4U;
        const std::uint64_t entry_address = static_cast<std::uint64_t>(entry_table) + i * 4U;
        if (nid_address > std::numeric_limits<std::uint32_t>::max() ||
            entry_address > std::numeric_limits<std::uint32_t>::max()) {
            throw ParseFailure{ModuleLinkError::InvalidPointer, "Import table address overflows"};
        }

        const std::uint32_t nid = read_u32(memory, static_cast<std::uint32_t>(nid_address));
        const std::uint32_t address = read_u32(memory, static_cast<std::uint32_t>(entry_address));
        if (address == 0U || (address & 3U) != 0U ||
            find_segment_for_address(segments, address, required_entry_size) == nullptr) {
            throw ParseFailure{ModuleLinkError::InvalidPointer,
                               std::string(description) + " entry does not fit inside one loaded PT_LOAD segment"};
        }
        for (std::size_t byte = 0U; byte < required_entry_size; ++byte) {
            const std::uint64_t current = static_cast<std::uint64_t>(address) + byte;
            if (current > std::numeric_limits<std::uint32_t>::max() ||
                !memory.is_mapped(static_cast<std::uint32_t>(current),
                                  MemoryAccess::Read, MemoryPrivilege::User)) {
                throw ParseFailure{ModuleLinkError::UnmappedMemory,
                                   std::string(description) + " entry is not readable by the user process"};
            }
        }
        symbols.push_back({nid, address, {}});
    }
    return symbols;
}

[[nodiscard]] std::uint8_t variable_relocation_width(std::uint8_t code) {
    switch (code) {
    case 0U:   // R_ARM_NONE
    case 40U:  // R_ARM_V4BX (no data patch on ARMv7)
    case 255U: // SCE R_BASE marker
        return 0U;
    case 8U:   // R_ARM_ABS8
        return 1U;
    case 2U:   // R_ARM_ABS32
    case 3U:   // R_ARM_REL32
    case 38U:  // R_ARM_TARGET1
    case 41U:  // R_ARM_TARGET2
    case 42U:  // R_ARM_PREL31
        return 4U;
    default:
        throw ParseFailure{ModuleLinkError::UnsupportedVariableRelocation,
                           "Variable import uses a relocation code that is not implemented"};
    }
}

[[nodiscard]] std::vector<SceSymbolImport> parse_variable_import_symbols(
    VirtualMemory& memory, std::uint32_t nid_table, std::uint32_t entry_table,
    std::size_t count, std::span<const LoadedSegmentInfo> segments,
    const ModuleParserConfig& config) {
    if (count > config.maximum_symbols_per_library) {
        throw ParseFailure{ModuleLinkError::ImageTooLarge,
                           "Variable import count exceeds the configured limit"};
    }
    validate_pointer_array(nid_table, count, segments, "Variable import NID table");
    validate_pointer_array(entry_table, count, segments, "Variable import reference table");

    std::vector<SceSymbolImport> symbols;
    symbols.reserve(count);
    for (std::size_t i = 0U; i < count; ++i) {
        const std::uint64_t nid_address = static_cast<std::uint64_t>(nid_table) + i * 4U;
        const std::uint64_t pointer_address = static_cast<std::uint64_t>(entry_table) + i * 4U;
        if (nid_address > std::numeric_limits<std::uint32_t>::max() ||
            pointer_address > std::numeric_limits<std::uint32_t>::max()) {
            throw ParseFailure{ModuleLinkError::InvalidPointer,
                               "Variable import array address overflows"};
        }

        const std::uint32_t nid = read_u32(memory, static_cast<std::uint32_t>(nid_address));
        const std::uint32_t reference_address =
            read_u32(memory, static_cast<std::uint32_t>(pointer_address));
        if (reference_address == 0U || (reference_address & 3U) != 0U ||
            find_segment_for_address(segments, reference_address, 4U) == nullptr) {
            throw ParseFailure{ModuleLinkError::InvalidVariableRelocation,
                               "Variable import reference header is not inside a loaded PT_LOAD segment"};
        }

        const std::uint32_t header = read_u32(memory, reference_address);
        if ((header & 0xF000000FU) != 0U) {
            throw ParseFailure{ModuleLinkError::InvalidVariableRelocation,
                               "Variable import reference header has non-zero reserved bits"};
        }
        const std::uint32_t total_size = (header >> 4U) & 0x00FFFFFFU;
        if (total_size < 4U || total_size > config.maximum_table_bytes ||
            find_segment_for_address(segments, reference_address, total_size) == nullptr) {
            throw ParseFailure{ModuleLinkError::InvalidVariableRelocation,
                               "Variable import reference block has an invalid or out-of-range size"};
        }

        SceSymbolImport symbol;
        symbol.nid = nid;
        symbol.entry_address = reference_address;

        std::uint64_t cursor = static_cast<std::uint64_t>(reference_address) + 4U;
        const std::uint64_t end = static_cast<std::uint64_t>(reference_address) + total_size;
        while (cursor < end) {
            if (end - cursor < 4U || cursor > std::numeric_limits<std::uint32_t>::max()) {
                throw ParseFailure{ModuleLinkError::InvalidVariableRelocation,
                                   "Variable import relocation record is truncated"};
            }
            const std::uint32_t first =
                read_u32(memory, static_cast<std::uint32_t>(cursor));
            const std::uint8_t format = static_cast<std::uint8_t>(first & 0x0FU);
            const std::uint8_t patch_segment = static_cast<std::uint8_t>((first >> 4U) & 0x0FU);
            const std::uint8_t code = static_cast<std::uint8_t>((first >> 8U) & 0xFFU);
            std::uint32_t addend = 0U;
            std::uint32_t offset = 0U;
            std::uint32_t record_size = 0U;

            if (format == 1U) {
                record_size = 8U;
                if (end - cursor < record_size) {
                    throw ParseFailure{ModuleLinkError::InvalidVariableRelocation,
                                       "Format-1 variable relocation is truncated"};
                }
                addend = (first >> 16U) & 0xFFFFU;
                offset = read_u32(memory, static_cast<std::uint32_t>(cursor + 4U));
            } else if (format == 2U) {
                record_size = 12U;
                if (end - cursor < record_size || (first & 0xFFFF0000U) != 0U) {
                    throw ParseFailure{ModuleLinkError::InvalidVariableRelocation,
                                       "Format-2 variable relocation is truncated or has non-zero reserved bits"};
                }
                offset = read_u32(memory, static_cast<std::uint32_t>(cursor + 4U));
                addend = read_u32(memory, static_cast<std::uint32_t>(cursor + 8U));
            } else {
                throw ParseFailure{ModuleLinkError::UnsupportedVariableRelocation,
                                   "Variable import reference blocks support only SCE formats 1 and 2"};
            }

            const std::uint8_t width = variable_relocation_width(code);
            const LoadedSegmentInfo* segment = find_segment(segments, patch_segment);
            if (segment == nullptr ||
                static_cast<std::uint64_t>(offset) + std::max<std::uint8_t>(width, 1U) >
                    segment->memory_size) {
                throw ParseFailure{ModuleLinkError::InvalidVariableRelocation,
                                   "Variable relocation patch offset exceeds its selected PT_LOAD segment"};
            }
            if (width == 4U && (offset & 3U) != 0U) {
                throw ParseFailure{ModuleLinkError::InvalidVariableRelocation,
                                   "32-bit variable relocation target is not word-aligned"};
            }
            const std::uint64_t patch_address =
                static_cast<std::uint64_t>(segment->segment_virtual_address) + offset;
            if (patch_address + std::max<std::uint8_t>(width, 1U) >
                    (std::uint64_t{1} << 32U)) {
                throw ParseFailure{ModuleLinkError::InvalidVariableRelocation,
                                   "Variable relocation target overflows guest address space"};
            }
            for (std::uint8_t byte = 0U; byte < width; ++byte) {
                const std::uint32_t address =
                    static_cast<std::uint32_t>(patch_address + byte);
                if (!memory.is_mapped(address, MemoryAccess::Read, MemoryPrivilege::User)) {
                    throw ParseFailure{ModuleLinkError::UnmappedMemory,
                                       "Variable relocation target is not readable by the user process"};
                }
            }

            symbol.variable_relocations.push_back({
                static_cast<std::uint32_t>(patch_address), code, addend
            });
            cursor += record_size;
        }
        symbols.push_back(std::move(symbol));
    }
    return symbols;
}

[[nodiscard]] SceModuleInfo parse_module_info(
    VirtualMemory& memory, std::uint32_t address,
    std::span<const LoadedSegmentInfo> segments) {
    if (find_segment_for_address(segments, address, kModuleInfoSize) == nullptr) {
        throw ParseFailure{ModuleLinkError::InvalidModuleInfo,
                           "sce_module_info does not fit inside a loaded PT_LOAD segment"};
    }

    SceModuleInfo info;
    info.address = address;
    info.type = static_cast<std::uint8_t>(memory.read8(address + 0x1FU, MemoryPrivilege::Kernel));
    info.module_nid = read_u32(memory, address + 0x34U);
    info.export_top = read_u32(memory, address + 0x24U);
    info.export_end = read_u32(memory, address + 0x28U);
    info.import_top = read_u32(memory, address + 0x2CU);
    info.import_end = read_u32(memory, address + 0x30U);
    info.module_start = read_u32(memory, address + 0x44U);
    info.module_stop = read_u32(memory, address + 0x48U);

    for (std::size_t i = 0U; i < 27U; ++i) {
        const std::uint64_t current = static_cast<std::uint64_t>(address) + 4U + i;
        if (current > std::numeric_limits<std::uint32_t>::max()) {
            throw ParseFailure{ModuleLinkError::InvalidModuleInfo, "sce_module_info name field overflows"};
        }
        const std::uint8_t byte = memory.read8(static_cast<std::uint32_t>(current),
                                               MemoryPrivilege::Kernel);
        if (byte == 0U) break;
        info.name.push_back(static_cast<char>(byte));
    }

    return info;
}

[[nodiscard]] std::pair<std::uint32_t, std::uint32_t> decode_table_range(
    std::uint32_t top, std::uint32_t end, std::span<const LoadedSegmentInfo> segments,
    const char* description) {
    if (top == 0U && end == 0U) return {0U, 0U};
    if (top == 0U || end == 0U) {
        throw ParseFailure{ModuleLinkError::InvalidTableRange,
                           std::string(description) + " has only one boundary set"};
    }
    const std::uint8_t top_index = static_cast<std::uint8_t>(top >> 30U);
    const std::uint8_t end_index = static_cast<std::uint8_t>(end >> 30U);
    if (top_index != end_index) {
        throw ParseFailure{ModuleLinkError::InvalidTableRange,
                           std::string(description) + " starts and ends in different PT_LOAD segments"};
    }
    const std::uint32_t top_address = decode_segment_offset(
        top, segments, 0U, description);
    const std::uint32_t end_address = decode_segment_offset(
        end, segments, 0U, description);
    if (end_address < top_address) {
        throw ParseFailure{ModuleLinkError::InvalidTableRange,
                           std::string(description) + " end precedes its start"};
    }
    return {top_address, end_address};
}

[[nodiscard]] std::vector<SceLibraryExport> parse_exports(
    VirtualMemory& memory, const SceModuleInfo& info,
    std::span<const LoadedSegmentInfo> segments, const ModuleParserConfig& config) {
    const auto [begin, end] =
        decode_table_range(info.export_top, info.export_end, segments, "Module export table");
    if (begin == end) return {};
    const std::uint64_t table_size = static_cast<std::uint64_t>(end) - begin;
    if (table_size > config.maximum_table_bytes) {
        throw ParseFailure{ModuleLinkError::ImageTooLarge, "Module export table exceeds the configured byte limit"};
    }
    std::vector<SceLibraryExport> result;
    std::uint64_t cursor = begin;
    while (cursor < end) {
        if (result.size() >= config.maximum_library_records ||
            cursor + kExportRecordSize > end) {
            throw ParseFailure{ModuleLinkError::InvalidTableRange,
                               "Module export table is truncated or contains too many records"};
        }
        const auto address = static_cast<std::uint32_t>(cursor);
        const std::uint16_t size = static_cast<std::uint16_t>(read_u16(memory, address));
        const std::uint16_t version = static_cast<std::uint16_t>(read_u16(memory, address + 2U));
        const std::uint16_t flags = static_cast<std::uint16_t>(read_u16(memory, address + 4U));
        const std::uint16_t function_count = static_cast<std::uint16_t>(read_u16(memory, address + 6U));
        const std::uint16_t variable_count = static_cast<std::uint16_t>(read_u16(memory, address + 8U));
        const std::uint16_t unknown_count = static_cast<std::uint16_t>(read_u16(memory, address + 10U));
        const std::uint32_t unknown = read_u32(memory, address + 12U);
        const std::uint32_t library_nid = read_u32(memory, address + 16U);
        const std::uint32_t name_pointer = read_u32(memory, address + 20U);
        const std::uint32_t nid_table = read_u32(memory, address + 24U);
        const std::uint32_t entry_table = read_u32(memory, address + 28U);

        if (size != kExportRecordSize || version > 1U ||
            unknown_count != 0U || unknown != 0U) {
            throw ParseFailure{ModuleLinkError::UnsupportedExportRecord,
                               "Unsupported SCE export record size, version or unknown-symbol fields"};
        }
        const std::size_t total = static_cast<std::size_t>(function_count) + variable_count;
        SceLibraryExport library;
        library.library_nid = library_nid;
        library.version = version;
        library.flags = flags;
        library.name = read_string(memory, name_pointer, segments, config);
        const std::vector<SceSymbolExport> symbols = parse_export_symbols(
            memory, nid_table, entry_table, total, segments, config, "SCE library export");
        library.functions.assign(symbols.begin(), symbols.begin() + function_count);
        library.variables.assign(symbols.begin() + function_count, symbols.end());
        result.push_back(std::move(library));
        cursor += size;
        (void)flags;
    }
    return result;
}

[[nodiscard]] std::vector<SceLibraryImport> parse_imports(
    VirtualMemory& memory, const SceModuleInfo& info,
    std::span<const LoadedSegmentInfo> segments, const ModuleParserConfig& config) {
    const auto [begin, end] =
        decode_table_range(info.import_top, info.import_end, segments, "Module import table");
    if (begin == end) return {};
    const std::uint64_t table_size = static_cast<std::uint64_t>(end) - begin;
    if (table_size > config.maximum_table_bytes) {
        throw ParseFailure{ModuleLinkError::ImageTooLarge, "Module import table exceeds the configured byte limit"};
    }

    std::vector<SceLibraryImport> result;
    std::uint64_t cursor = begin;
    std::uint16_t expected_record_size = 0U;
    while (cursor < end) {
        if (result.size() >= config.maximum_library_records || cursor + 2U > end) {
            throw ParseFailure{ModuleLinkError::InvalidTableRange,
                               "Module import table is truncated or contains too many records"};
        }
        const auto address = static_cast<std::uint32_t>(cursor);
        const std::uint16_t size = static_cast<std::uint16_t>(read_u16(memory, address));
        if (expected_record_size == 0U) expected_record_size = size;
        if (size != expected_record_size ||
            (size != kImportRecordSizeLegacy && size != kImportRecordSizeCompact) ||
            cursor + size > end) {
            throw ParseFailure{ModuleLinkError::UnsupportedImportRecord,
                               "SCE import records must use one consistent supported size (0x34 or 0x24)"};
        }

        SceLibraryImport library;
        library.record_size = size;
        std::uint16_t version = 0U;
        std::uint16_t flags = 0U;
        std::uint16_t function_count = 0U;
        std::uint16_t variable_count = 0U;
        std::uint32_t library_nid = 0U;
        std::uint32_t name_pointer = 0U;
        std::uint32_t function_nids = 0U;
        std::uint32_t function_entries = 0U;
        std::uint32_t variable_nids = 0U;
        std::uint32_t variable_entries = 0U;

        if (size == kImportRecordSizeLegacy) {
            version = static_cast<std::uint16_t>(read_u16(memory, address + 2U));
            flags = static_cast<std::uint16_t>(read_u16(memory, address + 4U));
            function_count = static_cast<std::uint16_t>(read_u16(memory, address + 6U));
            variable_count = static_cast<std::uint16_t>(read_u16(memory, address + 8U));
            const std::uint16_t unknown_count = static_cast<std::uint16_t>(read_u16(memory, address + 10U));
            const std::uint32_t reserved1 = read_u32(memory, address + 12U);
            library_nid = read_u32(memory, address + 16U);
            name_pointer = read_u32(memory, address + 20U);
            const std::uint32_t reserved2 = read_u32(memory, address + 24U);
            function_nids = read_u32(memory, address + 28U);
            function_entries = read_u32(memory, address + 32U);
            variable_nids = read_u32(memory, address + 36U);
            variable_entries = read_u32(memory, address + 40U);
            const std::uint32_t unknown_nids = read_u32(memory, address + 44U);
            const std::uint32_t unknown_entries = read_u32(memory, address + 48U);
            if (unknown_count != 0U || reserved1 != 0U || reserved2 != 0U ||
                unknown_nids != 0U || unknown_entries != 0U) {
                throw ParseFailure{ModuleLinkError::UnsupportedImportRecord,
                                   "SCE legacy import record uses unknown symbol or reserved fields"};
            }
        } else {
            version = static_cast<std::uint16_t>(read_u16(memory, address + 2U));
            flags = static_cast<std::uint16_t>(read_u16(memory, address + 4U));
            function_count = static_cast<std::uint16_t>(read_u16(memory, address + 6U));
            const std::uint32_t reserved = read_u32(memory, address + 8U);
            library_nid = read_u32(memory, address + 12U);
            name_pointer = read_u32(memory, address + 16U);
            function_nids = read_u32(memory, address + 20U);
            function_entries = read_u32(memory, address + 24U);
            const std::uint32_t unknown1 = read_u32(memory, address + 28U);
            const std::uint32_t unknown2 = read_u32(memory, address + 32U);
            if (reserved != 0U || unknown1 != 0U || unknown2 != 0U) {
                throw ParseFailure{ModuleLinkError::UnsupportedImportRecord,
                                   "SCE compact import record uses unsupported reserved fields"};
            }
        }
        if (version < kImportVersion || (flags & ~0x0008U) != 0U) {
            throw ParseFailure{ModuleLinkError::UnsupportedImportRecord,
                               "SCE import record version or flags are unsupported"};
        }
        library.library_nid = library_nid;
        library.version = version;
        library.flags = flags;
        library.weak = (flags & 0x0008U) != 0U;
        library.name = read_string(memory, name_pointer, segments, config);
        library.functions = parse_import_symbols(
            memory, function_nids, function_entries, function_count, 12U,
            segments, config, "SCE function import");
        if (size == kImportRecordSizeLegacy) {
            library.variables = parse_variable_import_symbols(
                memory, variable_nids, variable_entries, variable_count,
                segments, config);
        }
        result.push_back(std::move(library));
        cursor += size;
    }
    return result;
}

} // namespace

const char* module_link_error_name(ModuleLinkError error) noexcept {
    switch (error) {
    case ModuleLinkError::None: return "none";
    case ModuleLinkError::InvalidConfiguration: return "invalid-configuration";
    case ModuleLinkError::InvalidModuleInfo: return "invalid-module-info";
    case ModuleLinkError::InvalidTableRange: return "invalid-table-range";
    case ModuleLinkError::UnsupportedExportRecord: return "unsupported-export-record";
    case ModuleLinkError::UnsupportedImportRecord: return "unsupported-import-record";
    case ModuleLinkError::InvalidLibraryRecord: return "invalid-library-record";
    case ModuleLinkError::InvalidPointer: return "invalid-pointer";
    case ModuleLinkError::UnmappedMemory: return "unmapped-memory";
    case ModuleLinkError::InvalidVariableRelocation: return "invalid-variable-relocation";
    case ModuleLinkError::UnsupportedVariableRelocation: return "unsupported-variable-relocation";
    case ModuleLinkError::ImageTooLarge: return "image-too-large";
    case ModuleLinkError::OutOfMemory: return "out-of-memory";
    }
    return "unknown";
}

ModuleParseResult SceModuleLinker::parse(
    VirtualMemory& memory, std::uint32_t module_info_address,
    std::span<const LoadedSegmentInfo> segments, ModuleParserConfig config) {
    ModuleParseResult result;
    if (segments.empty() || config.maximum_table_bytes == 0U ||
        config.maximum_library_records == 0U ||
        config.maximum_symbols_per_library == 0U || config.maximum_string_bytes == 0U) {
        result.error = ModuleLinkError::InvalidConfiguration;
        result.message = "Module parser requires loaded segments and non-zero limits";
        return result;
    }

    try {
        result.image.info = parse_module_info(memory, module_info_address, segments);
        result.image.exports = parse_exports(memory, result.image.info, segments, config);
        result.image.imports = parse_imports(memory, result.image.info, segments, config);
    } catch (const ParseFailure& error) {
        result.error = error.error;
        result.message = error.message;
        result.image = {};
    } catch (const MemoryFault& error) {
        result.error = ModuleLinkError::UnmappedMemory;
        result.message = error.what();
        result.image = {};
    } catch (const std::bad_alloc&) {
        result.error = ModuleLinkError::OutOfMemory;
        result.message = "Host allocation failed while parsing SCE module metadata";
        result.image = {};
    } catch (const std::exception& error) {
        result.error = ModuleLinkError::InvalidModuleInfo;
        result.message = error.what();
        result.image = {};
    }
    return result;
}

ModuleResolveResult SceModuleLinker::resolve_imports(
    const SceModuleImage& importer, std::span<const SceModuleImage> providers) {
    ModuleResolveResult result;
    try {
        for (const SceLibraryImport& library : importer.imports) {
            const SceLibraryExport* provider_library = nullptr;
            for (const SceModuleImage& provider : providers) {
                for (const SceLibraryExport& exported : provider.exports) {
                    if (exported.library_nid != library.library_nid ||
                        exported.name != library.name ||
                        (exported.flags & 0x0001U) == 0U ||
                        exported.version < library.version) {
                        continue;
                    }
                    if (provider_library == nullptr ||
                        exported.version > provider_library->version) {
                        provider_library = &exported;
                        continue;
                    }
                    if (exported.version == provider_library->version) {
                        result.error = ModuleLinkError::InvalidLibraryRecord;
                        result.message =
                            "Multiple loaded providers export the same library name, NID and compatible version";
                        return result;
                    }
                }
            }

            for (const SceSymbolImport& symbol : library.functions) {
                const SceSymbolExport* match = nullptr;
                if (provider_library != nullptr) {
                    for (const SceSymbolExport& candidate : provider_library->functions) {
                        if (candidate.nid == symbol.nid) {
                            if (match != nullptr) {
                                result.error = ModuleLinkError::InvalidLibraryRecord;
                                result.message = "Provider contains duplicate function NIDs in one library";
                                return result;
                            }
                            match = &candidate;
                        }
                    }
                }
                if (match == nullptr) {
                    result.unresolved.push_back({library.library_nid, symbol.nid,
                                                 ImportedSymbolKind::Function, symbol.entry_address,
                                                 library.weak, library.name, library.version, {}});
                } else {
                    result.resolved.push_back({library.library_nid, symbol.nid,
                                               ImportedSymbolKind::Function, symbol.entry_address,
                                               match->address, library.name, library.version, {}});
                }
            }

            for (const SceSymbolImport& symbol : library.variables) {
                const SceSymbolExport* match = nullptr;
                if (provider_library != nullptr) {
                    for (const SceSymbolExport& candidate : provider_library->variables) {
                        if (candidate.nid == symbol.nid) {
                            if (match != nullptr) {
                                result.error = ModuleLinkError::InvalidLibraryRecord;
                                result.message = "Provider contains duplicate variable NIDs in one library";
                                return result;
                            }
                            match = &candidate;
                        }
                    }
                }
                if (match == nullptr) {
                    result.unresolved.push_back({library.library_nid, symbol.nid,
                                                 ImportedSymbolKind::Variable, symbol.entry_address,
                                                 library.weak, library.name, library.version,
                                                 symbol.variable_relocations});
                } else {
                    result.resolved.push_back({library.library_nid, symbol.nid,
                                               ImportedSymbolKind::Variable, symbol.entry_address,
                                               match->address, library.name, library.version,
                                               symbol.variable_relocations});
                }
            }
        }
    } catch (const std::bad_alloc&) {
        result = {};
        result.error = ModuleLinkError::OutOfMemory;
        result.message = "Host allocation failed while resolving SCE NID imports";
    } catch (const std::exception& error) {
        result = {};
        result.error = ModuleLinkError::InvalidLibraryRecord;
        result.message = error.what();
    }
    return result;
}

} // namespace vitabru::armv7
