#include "vitabru/armv7/elf_loader.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace vitabru::armv7 {
namespace {
constexpr std::uint32_t kSelfMagic = 0x00454353U; // bytes "SCE\0" in little-endian
constexpr std::uint16_t kElfMachineArm = 40U;
constexpr std::uint16_t kEtExec = 2U;
constexpr std::uint16_t kEtDyn = 3U;
constexpr std::uint16_t kEtSceExec = 0xFE00U;
constexpr std::uint16_t kEtSceRelExec = 0xFE04U;
constexpr std::uint32_t kPtLoad = 1U;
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
    std::uint64_t file_offset{};
    std::uint32_t virtual_address{};
    std::uint32_t file_size{};
    std::uint32_t memory_size{};
    std::uint32_t flags{};
    std::uint32_t alignment{};
};

struct ParsedImage {
    ExecutableFormat format{ExecutableFormat::Elf32};
    std::uint16_t elf_type{};
    std::uint32_t entry{};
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

    if (elf_type == kEtSceRelExec || elf_type == kEtDyn) {
        throw ParseFailure{LoadError::RelocationsUnsupported,
                           "Relocatable ELF requires SCE relocation processing, which is a later loader feature"};
    }
    if (elf_type != kEtExec && elf_type != kEtSceExec) {
        throw ParseFailure{LoadError::UnsupportedElfType, "Only ET_EXEC and ET_SCE_EXEC images can be placed without relocations"};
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
    parsed.load_segments.reserve(std::min<std::uint16_t>(program_count, config.maximum_load_segments));

    for (std::uint16_t i = 0U; i < program_count; ++i) {
        const std::size_t ph = static_cast<std::size_t>(phdr_offset +
            static_cast<std::uint64_t>(i) * kElf32ProgramHeaderSize);
        const std::uint32_t p_type = read_u32(file, ph);
        if (p_type != kPtLoad) continue;

        ProgramSegment segment;
        const std::uint32_t p_offset = read_u32(file, ph + 0x04U);
        segment.virtual_address = read_u32(file, ph + 0x08U);
        segment.file_size = read_u32(file, ph + 0x10U);
        segment.memory_size = read_u32(file, ph + 0x14U);
        segment.flags = read_u32(file, ph + 0x18U);
        segment.alignment = read_u32(file, ph + 0x1CU);

        if (segment.memory_size == 0U) {
            if (segment.file_size != 0U)
                throw ParseFailure{LoadError::InvalidLoadSegment, "PT_LOAD has file data but zero memory size"};
            continue;
        }
        if (segment.file_size > segment.memory_size ||
            (segment.flags & (kPfRead | kPfWrite | kPfExecute)) == 0U ||
            (segment.flags & ~(kPfRead | kPfWrite | kPfExecute)) != 0U) {
            throw ParseFailure{LoadError::InvalidLoadSegment, "PT_LOAD size or permission flags are invalid"};
        }

        const std::uint64_t virtual_end = static_cast<std::uint64_t>(segment.virtual_address) + segment.memory_size;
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

        std::uint64_t payload_offset = p_offset;
        if (is_self) {
            const std::size_t si = static_cast<std::size_t>(segment_info_offset +
                static_cast<std::uint64_t>(i) * kSelfSegmentInfoSize);
            payload_offset = read_u64(file, si + 0x00U);
            const std::uint64_t payload_length = read_u64(file, si + 0x08U);
            const std::uint64_t compression = read_u64(file, si + 0x10U);
            const std::uint64_t encryption = read_u64(file, si + 0x18U);

            if (encryption != 2U)
                throw ParseFailure{LoadError::EncryptedSelfUnsupported,
                                   "SELF segment is encrypted; this stage will not attempt retail SELF decryption"};
            if (compression != 1U)
                throw ParseFailure{LoadError::CompressedSelfUnsupported,
                                   "SELF segment is compressed or uses an unknown compression mode"};
            if (payload_length < segment.file_size ||
                !range_valid(payload_offset, payload_length, static_cast<std::size_t>(self_file_size_bound)) ||
                payload_offset < self_header_length) {
                throw ParseFailure{LoadError::InvalidSelfHeader, "SELF segment payload offset/length is invalid"};
            }
        } else if (!range_valid(payload_offset, segment.file_size, file.size())) {
            throw ParseFailure{LoadError::InvalidLoadSegment, "PT_LOAD file range extends beyond the ELF file"};
        }
        segment.file_offset = payload_offset;
        parsed.load_segments.push_back(segment);
        if (parsed.load_segments.size() > config.maximum_load_segments)
            throw ParseFailure{LoadError::InvalidLoadSegment, "ELF has more PT_LOAD segments than the configured limit"};
    }

    if (parsed.load_segments.empty())
        throw ParseFailure{LoadError::NoLoadableSegments, "ELF contains no non-empty PT_LOAD segments"};

    std::sort(parsed.load_segments.begin(), parsed.load_segments.end(),
              [](const ProgramSegment& lhs, const ProgramSegment& rhs) {
                  return lhs.virtual_address < rhs.virtual_address;
              });

    std::uint64_t total_mapped = 0U;
    std::uint64_t previous_page_end = 0U;
    bool have_previous_page = false;
    bool entry_is_executable = false;
    const std::uint32_t entry_address = entry & ~1U;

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
        if ((segment.flags & kPfExecute) != 0U &&
            entry_address >= segment.virtual_address &&
            static_cast<std::uint64_t>(entry_address) < segment_end) {
            entry_is_executable = true;
        }
    }

    if (!entry_is_executable)
        throw ParseFailure{LoadError::EntryPointNotExecutable, "ELF entry point is not inside an executable PT_LOAD segment"};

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
    case LoadError::EncryptedSelfUnsupported: return "encrypted-self-unsupported";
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

            LoadedSegmentInfo info{
                virtual_base, physical_base, mapped_size, segment.virtual_address,
                segment.memory_size, segment.file_size, segment.flags
            };
            loaded_segments.push_back(info);

            // add_region zero-initializes the whole physical pool; copying only p_filesz
            // deliberately leaves the ELF p_memsz - p_filesz BSS tail zero-filled.
            const std::uint32_t destination = physical_base + in_page_offset;
            for (std::uint32_t byte = 0U; byte < segment.file_size; ++byte)
                physical_memory_.write8(destination + byte,
                    file[static_cast<std::size_t>(segment.file_offset) + byte]);

            physical_cursor += mapped_size_64;
        }
    } catch (const ParseFailure& error) {
        for (auto it = loaded_segments.rbegin(); it != loaded_segments.rend(); ++it) {
            try { virtual_memory_.unmap(it->virtual_base, it->mapped_size); } catch (...) {}
        }
        if (pool_created_) {
            try { physical_memory_.remove_region(config_.physical_pool_base); } catch (...) {}
            pool_created_ = false;
        }
        return failure(error.error, error.message);
    } catch (const MemoryFault& error) {
        for (auto it = loaded_segments.rbegin(); it != loaded_segments.rend(); ++it) {
            try { virtual_memory_.unmap(it->virtual_base, it->mapped_size); } catch (...) {}
        }
        if (pool_created_) {
            try { physical_memory_.remove_region(config_.physical_pool_base); } catch (...) {}
            pool_created_ = false;
        }
        return failure(LoadError::MemoryAccessFailure, error.what());
    } catch (const std::invalid_argument& error) {
        for (auto it = loaded_segments.rbegin(); it != loaded_segments.rend(); ++it) {
            try { virtual_memory_.unmap(it->virtual_base, it->mapped_size); } catch (...) {}
        }
        if (pool_created_) {
            try { physical_memory_.remove_region(config_.physical_pool_base); } catch (...) {}
            pool_created_ = false;
        }
        return failure(LoadError::VirtualMappingConflict, error.what());
    } catch (const std::bad_alloc&) {
        for (auto it = loaded_segments.rbegin(); it != loaded_segments.rend(); ++it) {
            try { virtual_memory_.unmap(it->virtual_base, it->mapped_size); } catch (...) {}
        }
        if (pool_created_) {
            try { physical_memory_.remove_region(config_.physical_pool_base); } catch (...) {}
            pool_created_ = false;
        }
        return failure(LoadError::OutOfMemory, "Host allocation failed while mapping executable segments");
    } catch (const std::exception& error) {
        for (auto it = loaded_segments.rbegin(); it != loaded_segments.rend(); ++it) {
            try { virtual_memory_.unmap(it->virtual_base, it->mapped_size); } catch (...) {}
        }
        if (pool_created_) {
            try { physical_memory_.remove_region(config_.physical_pool_base); } catch (...) {}
            pool_created_ = false;
        }
        return failure(LoadError::MemoryAccessFailure, error.what());
    }

    segments_ = std::move(loaded_segments);
    entry_point_ = parsed.entry & ~1U;
    thumb_entry_ = (parsed.entry & 1U) != 0U;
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
    result.loaded_segments = segments_.size();
    result.mapped_bytes = mapped_bytes_;
    return result;
}

void VitaExecutableLoader::unload() noexcept {
    if (loaded_ || !segments_.empty()) {
        for (auto it = segments_.rbegin(); it != segments_.rend(); ++it) {
            try { virtual_memory_.unmap(it->virtual_base, it->mapped_size); } catch (...) {}
        }
    }
    segments_.clear();
    if (pool_created_) {
        try { physical_memory_.remove_region(config_.physical_pool_base); } catch (...) {}
    }
    pool_created_ = false;
    loaded_ = false;
    entry_point_ = 0U;
    thumb_entry_ = false;
    mapped_bytes_ = 0U;
    elf_type_ = 0U;
    format_ = ExecutableFormat::Elf32;
}

void VitaExecutableLoader::initialize_cpu(Armv7Cpu& cpu) const {
    if (!loaded_) throw std::logic_error("Cannot initialize the CPU before a successful executable load");
    cpu.reset(entry_point_, thumb_entry_);
    const std::uint32_t user_cpsr =
        (cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User);
    cpu.set_cpsr_value(user_cpsr);
}

} // namespace vitabru::armv7
