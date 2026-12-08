#pragma once

#include "vitabru/armv7/cpu.hpp"
#include "vitabru/armv7/virtual_memory.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace vitabru::armv7 {

enum class ExecutableFormat : std::uint8_t { Elf32, VitaSelf };

enum class LoadError : std::uint8_t {
    None,
    AlreadyLoaded,
    InvalidConfiguration,
    FileTooLarge,
    UnsupportedFormat,
    InvalidSelfHeader,
    UnsupportedSelfVersion,
    UnsupportedSelfType,
    UnsupportedEncryptedContent,
    EncryptedSelfUnsupported = UnsupportedEncryptedContent,
    CompressedSelfUnsupported,
    InvalidElfHeader,
    UnsupportedArchitecture,
    UnsupportedElfType,
    RelocationsUnsupported,
    InvalidProgramHeaderTable,
    InvalidLoadSegment,
    NoLoadableSegments,
    EntryPointNotExecutable,
    ImageTooLarge,
    PhysicalPoolUnavailable,
    VirtualMappingConflict,
    MemoryAccessFailure,
    OutOfMemory,
};

struct ExecutableLoaderConfig {
    // Dedicated, currently unbacked physical RAM window reserved for one loaded image.
    // Set these from a platform memory profile; the loader will not guess Vita RAM addresses.
    std::uint32_t physical_pool_base{0U};
    std::size_t physical_pool_size{0U};
    std::size_t maximum_file_size{256U * 1024U * 1024U};
    std::size_t maximum_mapped_size{64U * 1024U * 1024U};
    std::uint16_t maximum_program_headers{128U};
    std::uint16_t maximum_load_segments{32U};
    std::size_t maximum_relocation_records{1U * 1024U * 1024U};
    // ET_SCE_RELEXEC p_vaddr values are offsets from this page-aligned process base.
    std::uint32_t relocatable_base{0x81000000U};
};

struct LoadedSegmentInfo {
    std::uint32_t virtual_base{};
    std::uint32_t physical_base{};
    std::uint32_t mapped_size{};
    std::uint32_t segment_virtual_address{};
    std::uint32_t memory_size{};
    std::uint32_t file_size{};
    std::uint32_t flags{};
    // Stable ordinal among PT_LOAD program headers before address sorting.
    std::uint8_t segment_index{};
};

struct UnloadResult { bool complete{true}; std::string message{}; std::size_t mappings_remaining{}; bool physical_pool_released{true}; [[nodiscard]] explicit operator bool() const noexcept { return complete; } };

struct LoadResult {
    LoadError error{LoadError::None};
    std::string message{};
    ExecutableFormat format{ExecutableFormat::Elf32};
    std::uint16_t elf_type{};
    std::uint32_t entry_point{};
    bool thumb_entry{false};
    bool has_entry_point{false};
    std::size_t loaded_segments{};
    std::size_t mapped_bytes{};
    bool rollback_complete{true};
    std::size_t residual_mappings{};
    bool physical_pool_retained{false};

    [[nodiscard]] explicit operator bool() const noexcept { return error == LoadError::None; }
};

[[nodiscard]] const char* load_error_name(LoadError error) noexcept;

// Stage 4 loader for ARM ELF32, SCE relocation records and unencrypted Vita FSELF images.
// Retail SELF decryption and Vita kernel/import services remain out of scope.
class VitaExecutableLoader final {
public:
    VitaExecutableLoader(PhysicalMemory& physical_memory, VirtualMemory& virtual_memory,
                         ExecutableLoaderConfig config);
    ~VitaExecutableLoader();

    VitaExecutableLoader(const VitaExecutableLoader&) = delete;
    VitaExecutableLoader& operator=(const VitaExecutableLoader&) = delete;

    [[nodiscard]] LoadResult load(std::span<const std::uint8_t> file);
    [[nodiscard]] UnloadResult unload_checked();
    void unload() noexcept;
    void initialize_cpu(Armv7Cpu& cpu) const;

    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] std::uint32_t entry_point() const noexcept { return entry_point_; }
    [[nodiscard]] std::uint32_t module_info_address() const noexcept { return module_info_address_; }
    [[nodiscard]] bool thumb_entry() const noexcept { return thumb_entry_; }
    [[nodiscard]] bool has_entry_point() const noexcept { return has_entry_point_; }
    [[nodiscard]] ExecutableFormat format() const noexcept { return format_; }
    [[nodiscard]] std::uint16_t elf_type() const noexcept { return elf_type_; }
    [[nodiscard]] const std::vector<LoadedSegmentInfo>& segments() const noexcept { return segments_; }
    [[nodiscard]] std::size_t mapped_bytes() const noexcept { return mapped_bytes_; }

private:
    PhysicalMemory& physical_memory_;
    VirtualMemory& virtual_memory_;
    ExecutableLoaderConfig config_;
    std::vector<LoadedSegmentInfo> segments_{};
    std::uint32_t entry_point_{0U};
    std::uint32_t module_info_address_{0U};
    std::uint32_t pool_base_{0U};
    std::size_t mapped_bytes_{0U};
    std::uint16_t elf_type_{0U};
    ExecutableFormat format_{ExecutableFormat::Elf32};
    bool thumb_entry_{false};
    bool has_entry_point_{false};
    bool pool_created_{false};
    bool loaded_{false};
};

} // namespace vitabru::armv7
