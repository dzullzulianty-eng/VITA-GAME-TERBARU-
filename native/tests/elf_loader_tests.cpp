#include "vitabru/armv7/elf_loader.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <zlib.h>

using namespace vitabru::armv7;
namespace {
struct TestFailure : std::runtime_error { using std::runtime_error::runtime_error; };
#define REQUIRE(value) do { if (!(value)) throw TestFailure(std::string("requirement failed: ") + #value + " at line " + std::to_string(__LINE__)); } while (false)

constexpr std::uint32_t kCodeVaddr = 0x81000000U;
constexpr std::uint32_t kDataVaddr = 0x81001000U;
constexpr std::uint32_t kPhysicalPool = 0x50000000U;
constexpr std::size_t kPoolSize = 0x4000U;
constexpr std::uint32_t kMovR0_42 = 0xE3A0002AU;

void put16(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
}
void put32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0U; i < 4U; ++i)
        bytes[offset + i] = static_cast<std::uint8_t>((value >> (i * 8U)) & 0xFFU);
}
void put64(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint64_t value) {
    put32(bytes, offset, static_cast<std::uint32_t>(value));
    put32(bytes, offset + 4U, static_cast<std::uint32_t>(value >> 32U));
}
struct SegmentSpec {
    std::uint32_t offset{};
    std::uint32_t vaddr{};
    std::uint32_t file_size{4U};
    std::uint32_t memory_size{0x1000U};
    std::uint32_t flags{5U};
    std::uint32_t alignment{0x1000U};
};

void write_elf_header(std::vector<std::uint8_t>& file, std::size_t base,
                      std::uint16_t elf_type, std::uint32_t entry,
                      std::uint32_t phoff, std::uint16_t phnum) {
    file[base + 0U] = 0x7FU; file[base + 1U] = 'E'; file[base + 2U] = 'L'; file[base + 3U] = 'F';
    file[base + 4U] = 1U; file[base + 5U] = 1U; file[base + 6U] = 1U;
    put16(file, base + 0x10U, elf_type);
    put16(file, base + 0x12U, 40U); // EM_ARM
    put32(file, base + 0x14U, 1U);
    put32(file, base + 0x18U, entry);
    put32(file, base + 0x1CU, phoff);
    put32(file, base + 0x20U, 0U);
    put32(file, base + 0x24U, 0x05000000U);
    put16(file, base + 0x28U, 52U);
    put16(file, base + 0x2AU, 32U);
    put16(file, base + 0x2CU, phnum);
    put16(file, base + 0x2EU, 40U);
    put16(file, base + 0x30U, 0U);
    put16(file, base + 0x32U, 0U);
}
void write_phdr(std::vector<std::uint8_t>& file, std::size_t offset, const SegmentSpec& segment) {
    put32(file, offset + 0x00U, 1U); // PT_LOAD
    put32(file, offset + 0x04U, segment.offset);
    put32(file, offset + 0x08U, segment.vaddr);
    put32(file, offset + 0x0CU, segment.vaddr);
    put32(file, offset + 0x10U, segment.file_size);
    put32(file, offset + 0x14U, segment.memory_size);
    put32(file, offset + 0x18U, segment.flags);
    put32(file, offset + 0x1CU, segment.alignment);
}

std::vector<std::uint8_t> make_elf(std::uint16_t elf_type = 2U,
                                   std::uint32_t entry = kCodeVaddr,
                                   SegmentSpec first = {0x1000U, kCodeVaddr, 4U, 0x1000U, 5U, 0x1000U},
                                   SegmentSpec second = {0x2000U, kDataVaddr, 4U, 0x1000U, 6U, 0x1000U}) {
    std::vector<std::uint8_t> file(0x2004U, 0U);
    write_elf_header(file, 0U, elf_type, entry, 52U, 2U);
    write_phdr(file, 52U, first);
    write_phdr(file, 84U, second);
    put32(file, first.offset, kMovR0_42);
    put32(file, second.offset, 0x12345678U);
    return file;
}

std::vector<std::uint8_t> make_fself(std::uint64_t compression = 1U,
                                     std::uint64_t encryption = 2U,
                                     std::uint16_t elf_type = 0xFE00U,
                                     std::uint32_t self_type = 8U) {
    constexpr std::size_t header_size = 0x1000U;
    constexpr std::size_t elf_offset = 0xA0U;
    constexpr std::size_t phdr_offset = 0xE0U;
    constexpr std::size_t segment_info_offset = 0x120U;
    constexpr std::size_t first_data_offset = 0x1000U;
    constexpr std::size_t second_data_offset = 0x1010U;
    std::vector<std::uint8_t> file(0x1014U, 0U);

    // Vita SCE header (version 3, 0x80 bytes).
    put32(file, 0x00U, 0x00454353U);
    put32(file, 0x04U, 3U);
    put16(file, 0x08U, 0x00C0U);
    put16(file, 0x0AU, 1U);
    put32(file, 0x0CU, 0x600U);
    put64(file, 0x10U, header_size);
    put64(file, 0x18U, 0x2004U);
    put64(file, 0x20U, file.size());
    put64(file, 0x30U, 4U);
    put64(file, 0x38U, 0x80U);
    put64(file, 0x40U, elf_offset);
    put64(file, 0x48U, phdr_offset);
    put64(file, 0x50U, 0U);
    put64(file, 0x58U, segment_info_offset);
    put64(file, 0x60U, 0x160U);
    put64(file, 0x68U, 0x170U);
    put64(file, 0x70U, 0x200U);

    // SCE app-info record; self_type 8 is the normal NPDRM app profile.
    put64(file, 0x80U, 0x2F00000000000001ULL);
    put32(file, 0x88U, 0U);
    put32(file, 0x8CU, self_type);
    put64(file, 0x90U, 0x0001000000000000ULL);

    write_elf_header(file, elf_offset, elf_type, kCodeVaddr, 0x34U, 2U);
    write_phdr(file, phdr_offset, {0x1000U, kCodeVaddr, 4U, 0x1000U, 5U, 0x1000U});
    put32(file, phdr_offset + 0x0CU, 0x100U); // p_paddr is module-info offset within PT_LOAD payload
    write_phdr(file, phdr_offset + 32U, {0x2000U, kDataVaddr, 4U, 0x1000U, 6U, 0x1000U});

    // SELF segment-info records contain the actual file payload offsets.
    put64(file, segment_info_offset, first_data_offset);
    put64(file, segment_info_offset + 8U, 4U);
    put64(file, segment_info_offset + 16U, compression);
    put64(file, segment_info_offset + 24U, encryption);
    put64(file, segment_info_offset + 32U, second_data_offset);
    put64(file, segment_info_offset + 40U, 4U);
    put64(file, segment_info_offset + 48U, 1U);
    put64(file, segment_info_offset + 56U, 2U);

    put32(file, first_data_offset, kMovR0_42);
    put32(file, second_data_offset, 0x12345678U);
    return file;
}


std::vector<std::uint8_t> make_relocatable_elf(std::uint8_t relocation_code = 2U,
                                               std::uint32_t relocation_offset = 0x1000U,
                                               std::uint32_t module_start = 0x80U) {
    constexpr std::uint32_t first_offset = 0x1000U;
    constexpr std::uint32_t second_offset = 0x2000U;
    constexpr std::uint32_t rela_offset = 0x3000U;
    constexpr std::uint32_t module_info_offset = 0U;
    std::vector<std::uint8_t> file(0x3014U, 0U);
    write_elf_header(file, 0U, 0xFE04U, module_info_offset, 52U, 3U);

    write_phdr(file, 52U, {first_offset, 0U, 0x100U, 0x1000U, 5U, 0x1000U});
    write_phdr(file, 84U, {second_offset, 0x1000U, 8U, 0x2000U, 6U, 0x1000U});
    put32(file, 116U, 0x60000000U); // PT_SCE_RELA
    put32(file, 120U, rela_offset);
    put32(file, 124U, 0U);
    put32(file, 128U, 0U);
    put32(file, 132U, 20U);
    put32(file, 136U, 20U);
    put32(file, 140U, 4U);

    // sce_module_info.module_start is an encoded PT_LOAD index + segment offset.
    put32(file, first_offset + 0x44U, module_start);
    put32(file, first_offset + 0x80U, kMovR0_42); // fixed code location; module_start is an encoded segment offset

    // Short record: R_ARM_ABS32; symseg 0, datseg 1, offset 0, addend 0x90.
    const std::uint32_t short_first = 1U | (0U << 4U) |
        (static_cast<std::uint32_t>(relocation_code) << 8U) | (1U << 16U) |
        ((relocation_offset & 0xFFFU) << 20U);
    put32(file, rela_offset, short_first);
    const std::uint32_t short_second = ((relocation_offset >> 12U) & 0x000FFFFFU) |
        (relocation_code == 10U ? 0x09100000U : 0x09000000U);
    put32(file, rela_offset + 4U, short_second);

    // Long record: R_ARM_REL32; symseg 0, datseg 1, offset 4, addend 0x90.
    const std::uint32_t long_first = (0U << 4U) | (3U << 8U) | (1U << 16U);
    put32(file, rela_offset + 8U, long_first);
    put32(file, rela_offset + 12U, 0x90U);
    put32(file, rela_offset + 16U, relocation_offset == 0x1000U ? 0x1004U : 4U);
    return file;
}

std::vector<std::uint8_t> make_compressed_fself() {
    auto file = make_fself(2U, 2U);
    const std::array<std::uint8_t, 5U> raw{
        static_cast<std::uint8_t>(kMovR0_42 & 0xFFU),
        static_cast<std::uint8_t>((kMovR0_42 >> 8U) & 0xFFU),
        static_cast<std::uint8_t>((kMovR0_42 >> 16U) & 0xFFU),
        static_cast<std::uint8_t>((kMovR0_42 >> 24U) & 0xFFU),
        0U
    };
    put32(file, 0xF0U, 5U); // exercise a three-byte compressed-segment alignment tail
    uLongf compressed_size = compressBound(static_cast<uLong>(raw.size()));
    std::vector<std::uint8_t> compressed(static_cast<std::size_t>(compressed_size));
    const int status = compress2(compressed.data(), &compressed_size, raw.data(),
                                 static_cast<uLong>(raw.size()), Z_BEST_COMPRESSION);
    REQUIRE(status == Z_OK);
    compressed.resize(static_cast<std::size_t>(compressed_size));

    const std::size_t stored_size = (compressed.size() + 3U) & ~std::size_t{3U};
    constexpr std::size_t first_offset = 0x1000U;
    const std::size_t second_offset = first_offset + stored_size;
    file.resize(second_offset + 4U, 0U);
    std::copy(compressed.begin(), compressed.end(), file.begin() + first_offset);
    put64(file, 0x120U, first_offset);
    put64(file, 0x128U, stored_size);
    put64(file, 0x130U, 2U); // zlib/DEFLATE-compressed FSELF segment
    put64(file, 0x138U, 2U); // unencrypted payload
    put64(file, 0x140U, second_offset);
    put64(file, 0x148U, 4U);
    put64(file, 0x150U, 1U);
    put64(file, 0x158U, 2U);
    put32(file, second_offset, 0x12345678U);
    put64(file, 0x20U, file.size());
    return file;
}

ExecutableLoaderConfig config(std::size_t pool_size = kPoolSize) {
    ExecutableLoaderConfig value;
    value.physical_pool_base = kPhysicalPool;
    value.physical_pool_size = pool_size;
    value.maximum_mapped_size = pool_size;
    return value;
}

void test_raw_elf_maps_segments_bss_and_runs_cpu() {
    PhysicalMemory physical;
    VirtualMemory virtual_memory(physical);
    VitaExecutableLoader loader(physical, virtual_memory, config());
    const auto elf = make_elf();
    const LoadResult loaded = loader.load(elf);
    REQUIRE(static_cast<bool>(loaded));
    REQUIRE(loaded.format == ExecutableFormat::Elf32);
    REQUIRE(loaded.elf_type == 2U);
    REQUIRE(loaded.entry_point == kCodeVaddr);
    REQUIRE(!loaded.thumb_entry);
    REQUIRE(loaded.loaded_segments == 2U);
    REQUIRE(loaded.mapped_bytes == 0x2000U);
    REQUIRE(loader.loaded());

    REQUIRE(virtual_memory.fetch32(kCodeVaddr, MemoryPrivilege::User) == kMovR0_42);
    REQUIRE(virtual_memory.read32(kDataVaddr, MemoryPrivilege::User) == 0x12345678U);
    REQUIRE(virtual_memory.read32(kDataVaddr + 4U, MemoryPrivilege::User) == 0U); // BSS

    Armv7Cpu cpu(virtual_memory);
    loader.initialize_cpu(cpu);
    REQUIRE(cpu.mode() == CpuMode::User);
    REQUIRE(cpu.pc() == kCodeVaddr);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 42U);
}

void test_raw_elf_accepts_non_word_aligned_file_segment_size() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, config());
    const auto raw = make_elf(2U, kCodeVaddr,
        {0x1000U, kCodeVaddr, 4U, 0x1000U, 5U, 0x1000U},
        {0x2000U, kDataVaddr, 3U, 0x1000U, 6U, 0x1000U});
    const LoadResult result = loader.load(raw);
    REQUIRE(static_cast<bool>(result));
    REQUIRE(vm.fetch32(kCodeVaddr, MemoryPrivilege::User) == kMovR0_42);
}

void test_fself_uses_segment_info_payload_offsets() {
    PhysicalMemory physical;
    VirtualMemory virtual_memory(physical);
    VitaExecutableLoader loader(physical, virtual_memory, config());
    const auto self = make_fself();
    const LoadResult loaded = loader.load(self);
    REQUIRE(static_cast<bool>(loaded));
    REQUIRE(loaded.format == ExecutableFormat::VitaSelf);
    REQUIRE(loaded.elf_type == 0xFE00U);
    REQUIRE(loader.module_info_address() == kCodeVaddr + 0x100U);
    REQUIRE(virtual_memory.fetch32(kCodeVaddr, MemoryPrivilege::User) == kMovR0_42);
    REQUIRE(virtual_memory.read32(kDataVaddr, MemoryPrivilege::User) == 0x12345678U);
}

void test_thumb_entry_initializes_cpu_state() {
    PhysicalMemory physical;
    VirtualMemory virtual_memory(physical);
    VitaExecutableLoader loader(physical, virtual_memory, config());
    auto elf = make_elf(2U, kCodeVaddr | 1U);
    put16(elf, 0x1000U, 0xBF00U); // Thumb NOP / hint
    const LoadResult loaded = loader.load(elf);
    REQUIRE(static_cast<bool>(loaded));
    REQUIRE(loaded.thumb_entry);
    Armv7Cpu cpu(virtual_memory);
    loader.initialize_cpu(cpu);
    REQUIRE(cpu.thumb_state());
    REQUIRE(cpu.pc() == kCodeVaddr);
    REQUIRE(cpu.step().status == StepStatus::Executed);
}

void test_unload_releases_virtual_and_physical_image() {
    PhysicalMemory physical;
    VirtualMemory virtual_memory(physical);
    VitaExecutableLoader loader(physical, virtual_memory, config());
    const auto elf = make_elf();
    REQUIRE(static_cast<bool>(loader.load(elf)));
    REQUIRE(physical.region_count() == 1U);
    REQUIRE(virtual_memory.is_mapped(kCodeVaddr, MemoryAccess::Execute, MemoryPrivilege::User));
    const auto cleanup = loader.unload_checked();
    REQUIRE(static_cast<bool>(cleanup));
    REQUIRE(cleanup.mappings_remaining == 0U);
    REQUIRE(cleanup.physical_pool_released);
    REQUIRE(!loader.loaded());
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(!virtual_memory.is_mapped(kCodeVaddr, MemoryAccess::Read, MemoryPrivilege::User));
}

void test_encrypted_self_is_rejected_without_allocating_memory() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, config());
    const auto self = make_fself(1U, 1U);
    const LoadResult result = loader.load(self);
    REQUIRE(result.error == LoadError::EncryptedSelfUnsupported);
    REQUIRE(physical.region_count() == 0U);
}

void test_compressed_fself_decompresses_to_expected_segment_bytes() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, config());
    const auto self = make_compressed_fself();
    const LoadResult result = loader.load(self);
    REQUIRE(static_cast<bool>(result));
    REQUIRE(vm.fetch32(kCodeVaddr, MemoryPrivilege::User) == kMovR0_42);
    REQUIRE(vm.read32(kDataVaddr, MemoryPrivilege::User) == 0x12345678U);
}

void test_compressed_fself_rejects_wrong_decompressed_size() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, config());
    auto self = make_compressed_fself();
    put32(self, 0xF0U, 4U); // declared output is one byte shorter than the zlib stream
    const LoadResult result = loader.load(self);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == LoadError::InvalidSelfHeader);
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(vm.mapping_count() == 0U);
}

void test_corrupt_compressed_fself_rolls_back_all_resources() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, config());
    auto self = make_compressed_fself();
    const std::size_t compressed_length = static_cast<std::size_t>(
        self[0x128U] | (static_cast<std::uint64_t>(self[0x129U]) << 8U));
    self[0x1000U + compressed_length - 4U] ^= 0xFFU; // corrupt the zlib Adler-32 trailer
    const LoadResult result = loader.load(self);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == LoadError::InvalidSelfHeader);
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(vm.mapping_count() == 0U);
}

void test_truncated_compressed_fself_stream_rolls_back() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, config());
    auto self = make_compressed_fself();
    put64(self, 0x128U, 12U); // truncate the 13-byte DEFLATE stream while keeping 4-byte storage alignment
    const LoadResult result = loader.load(self);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == LoadError::InvalidSelfHeader);
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(vm.mapping_count() == 0U);
}

void test_compressed_fself_rejects_nonzero_alignment_padding() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, config());
    auto self = make_compressed_fself();
    const std::uint64_t payload_length = [&] { return static_cast<std::size_t>(
        self[0x128U] | (static_cast<std::uint64_t>(self[0x129U]) << 8U)); }();
    const std::size_t padding_offset = 0x1000U + static_cast<std::size_t>(payload_length) - 1U;
    // At least one alignment byte is needed by this fixture; force a malformed non-zero byte.
    self[padding_offset] = 0x7FU;
    const LoadResult result = loader.load(self);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(vm.mapping_count() == 0U);
}

void test_relocatable_vita_elf_applies_short_and_long_records() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    auto cfg = config();
    cfg.relocatable_base = 0x81000000U;
    VitaExecutableLoader loader(physical, vm, cfg);
    const auto velf = make_relocatable_elf();
    const LoadResult result = loader.load(velf);
    REQUIRE(static_cast<bool>(result));
    REQUIRE(result.elf_type == 0xFE04U);
    REQUIRE(result.entry_point == 0x81000080U);
    REQUIRE(vm.read32(0x81002000U, MemoryPrivilege::User) == 0x81000090U);
    REQUIRE(vm.read32(0x81002004U, MemoryPrivilege::User) ==
            static_cast<std::uint32_t>(-0x1F74));
    REQUIRE(vm.fetch32(result.entry_point, MemoryPrivilege::User) == kMovR0_42);
}

void test_module_start_must_match_module_info_segment() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    auto cfg = config(); cfg.relocatable_base = 0x81000000U;
    VitaExecutableLoader loader(physical, vm, cfg);
    auto velf = make_relocatable_elf(2U, 0x1000U, 0x40000080U);
    const LoadResult result = loader.load(velf);
    REQUIRE(result.error == LoadError::EntryPointNotExecutable);
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(vm.mapping_count() == 0U);
}

void test_relocation_target_bounds_fail_transactionally() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    auto cfg = config(); cfg.relocatable_base = 0x81000000U;
    VitaExecutableLoader loader(physical, vm, cfg);
    auto velf = make_relocatable_elf();
    put32(velf, 0x3000U + 16U, 0x2000U); // long-record destination offset leaves no room for a word
    const LoadResult result = loader.load(velf);
    REQUIRE(result.error == LoadError::RelocationsUnsupported);
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(vm.mapping_count() == 0U);
}

void test_relocatable_vita_elf_patches_arm_branch() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    auto cfg = config(); cfg.relocatable_base = 0x81000000U;
    VitaExecutableLoader loader(physical, vm, cfg);
    auto velf = make_relocatable_elf(28U, 0U);
    put32(velf, 0x2000U, 0xEB000000U); // valid ARM BL instruction to be patched
    const LoadResult result = loader.load(velf);
    REQUIRE(static_cast<bool>(result));
    const std::uint32_t patched = vm.read32(0x81001000U, MemoryPrivilege::User);
    REQUIRE((patched & 0xFF000000U) == 0xEB000000U);
    REQUIRE((patched & 0x00FFFFFFU) != 0U);
}

void test_relocatable_vita_elf_patches_thumb_bl() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    auto cfg = config(); cfg.relocatable_base = 0x81000000U;
    VitaExecutableLoader loader(physical, vm, cfg);
    auto velf = make_relocatable_elf(10U, 0U);
    put16(velf, 0x2000U, 0xF000U);
    put16(velf, 0x2002U, 0xF800U); // valid Thumb-2 BL instruction
    const LoadResult result = loader.load(velf);
    REQUIRE(static_cast<bool>(result));
    const std::uint16_t first = vm.read16(0x81001000U, MemoryPrivilege::User);
    const std::uint16_t second = vm.read16(0x81001002U, MemoryPrivilege::User);
    REQUIRE((first & 0xF800U) == 0xF000U);
    REQUIRE((second & 0xD000U) == 0xD000U);
    REQUIRE(first != 0xF000U || second != 0xF800U);
}

void test_relocation_rejects_bad_arm_opcode_and_rolls_back() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    auto cfg = config(); cfg.relocatable_base = 0x81000000U;
    VitaExecutableLoader loader(physical, vm, cfg);
    auto velf = make_relocatable_elf(28U, 0U); // R_ARM_CALL, but target contains no branch opcode
    const LoadResult result = loader.load(velf);
    REQUIRE(result.error == LoadError::RelocationsUnsupported);
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(vm.mapping_count() == 0U);
}

void test_relocation_rejects_bad_thumb_opcode() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    auto cfg = config(); cfg.relocatable_base = 0x81000000U;
    VitaExecutableLoader loader(physical, vm, cfg);
    // The helper's short record is a Thumb-2 BL relocation, but the patch bytes remain ARM MOV.
    auto velf = make_relocatable_elf(10U, 0U);
    const LoadResult result = loader.load(velf);
    REQUIRE(result.error == LoadError::RelocationsUnsupported);
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(vm.mapping_count() == 0U);
}


void test_relocatable_module_without_start_can_be_loaded_as_library() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    auto cfg = config(); cfg.relocatable_base = 0x81000000U;
    VitaExecutableLoader loader(physical, vm, cfg);
    auto velf = make_relocatable_elf();
    put32(velf, 0x1000U + 0x44U, 0U); // PRX exports libraries but has no module_start
    const LoadResult result = loader.load(velf);
    REQUIRE(static_cast<bool>(result));
    REQUIRE(!result.has_entry_point);
    REQUIRE(result.entry_point == 0U);
    REQUIRE(loader.module_info_address() == 0x81000000U);
    bool rejected_cpu_start = false;
    Armv7Cpu cpu(vm);
    try { loader.initialize_cpu(cpu); }
    catch (const std::logic_error&) { rejected_cpu_start = true; }
    REQUIRE(rejected_cpu_start);
}

void test_truncated_and_non_arm_elf_rejected() {
    {
        PhysicalMemory physical; VirtualMemory vm(physical);
        VitaExecutableLoader loader(physical, vm, config());
        const std::vector<std::uint8_t> truncated{0x7FU, 'E', 'L', 'F', 1U};
        REQUIRE(loader.load(truncated).error == LoadError::InvalidElfHeader);
    }
    {
        PhysicalMemory physical; VirtualMemory vm(physical);
        VitaExecutableLoader loader(physical, vm, config());
        auto elf = make_elf();
        put16(elf, 18U, 3U); // EM_386, not ARM
        REQUIRE(loader.load(elf).error == LoadError::UnsupportedArchitecture);
    }
}

void test_bad_program_header_and_segment_ranges_rejected() {
    {
        PhysicalMemory physical; VirtualMemory vm(physical);
        VitaExecutableLoader loader(physical, vm, config());
        auto elf = make_elf();
        put32(elf, 28U, 0xFFFFFFF0U);
        REQUIRE(loader.load(elf).error == LoadError::InvalidProgramHeaderTable);
    }
    {
        PhysicalMemory physical; VirtualMemory vm(physical);
        VitaExecutableLoader loader(physical, vm, config());
        auto elf = make_elf();
        put32(elf, 52U + 0x10U, 0x2000U); // p_filesz > p_memsz
        REQUIRE(loader.load(elf).error == LoadError::InvalidLoadSegment);
    }
    {
        PhysicalMemory physical; VirtualMemory vm(physical);
        VitaExecutableLoader loader(physical, vm, config());
        auto elf = make_elf();
        put32(elf, 52U + 0x08U, 0xFFFFFFF0U);
        put32(elf, 52U + 0x14U, 0x1000U);
        REQUIRE(loader.load(elf).error == LoadError::InvalidLoadSegment);
    }
}

void test_non_executable_entry_and_overlapping_pages_rejected() {
    {
        PhysicalMemory physical; VirtualMemory vm(physical);
        VitaExecutableLoader loader(physical, vm, config());
        REQUIRE(loader.load(make_elf(2U, kDataVaddr)).error == LoadError::EntryPointNotExecutable);
    }
    {
        PhysicalMemory physical; VirtualMemory vm(physical);
        VitaExecutableLoader loader(physical, vm, config());
        auto elf = make_elf();
        put32(elf, 84U + 0x08U, kCodeVaddr + 0x1000U);
        put32(elf, 84U + 0x14U, 0x1000U);
        // First segment starts 16 bytes into a page and consumes 0x1000 bytes.
        put32(elf, 52U + 0x08U, kCodeVaddr + 0x10U);
        put32(elf, 52U + 0x04U, 0x1010U);
        REQUIRE(loader.load(elf).error == LoadError::InvalidLoadSegment);
    }
}

void test_mapping_failure_rolls_back_only_loader_resources() {
    PhysicalMemory physical;
    physical.add_region(0x40000000U, 0x1000U, PhysicalMemoryKind::MainRam,
                        PhysicalMemory::ReadWriteExecute, "existing mapping");
    VirtualMemory virtual_memory(physical);
    virtual_memory.map(kDataVaddr, 0x40000000U, 0x1000U, PagePermissions::user_rx());
    VitaExecutableLoader loader(physical, virtual_memory, config());
    const LoadResult result = loader.load(make_elf());
    REQUIRE(result.error == LoadError::VirtualMappingConflict);
    REQUIRE(physical.region_count() == 1U); // original region remains; image pool was rolled back
    REQUIRE(!virtual_memory.is_mapped(kCodeVaddr, MemoryAccess::Execute, MemoryPrivilege::User));
    REQUIRE(virtual_memory.is_mapped(kDataVaddr, MemoryAccess::Read, MemoryPrivilege::User));
}

void test_physical_pool_overlap_is_reported() {
    PhysicalMemory physical;
    physical.add_region(kPhysicalPool, 0x1000U, PhysicalMemoryKind::MainRam,
                        PhysicalMemory::ReadWriteExecute, "already reserved");
    VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, config());
    REQUIRE(loader.load(make_elf()).error == LoadError::PhysicalPoolUnavailable);
    REQUIRE(physical.region_count() == 1U);
}

void test_image_larger_than_pool_rolls_back() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, config(0x1000U));
    const LoadResult result = loader.load(make_elf());
    REQUIRE(result.error == LoadError::ImageTooLarge);
    REQUIRE(physical.region_count() == 0U);
    REQUIRE(vm.mapping_count() == 0U);
}

void test_invalid_self_metadata_and_type_rejected() {
    {
        PhysicalMemory physical; VirtualMemory vm(physical);
        VitaExecutableLoader loader(physical, vm, config());
        auto self = make_fself();
        put64(self, 0x48U, 0xFFFFFFF0ULL);
        REQUIRE(loader.load(self).error == LoadError::InvalidSelfHeader);
    }
    {
        PhysicalMemory physical; VirtualMemory vm(physical);
        VitaExecutableLoader loader(physical, vm, config());
        REQUIRE(loader.load(make_fself(1U, 2U, 0xFE00U, 7U)).error == LoadError::UnsupportedSelfType);
    }
}

void test_loader_requires_explicit_physical_pool_configuration() {
    PhysicalMemory physical; VirtualMemory vm(physical);
    VitaExecutableLoader loader(physical, vm, ExecutableLoaderConfig{});
    REQUIRE(loader.load(make_elf()).error == LoadError::InvalidConfiguration);
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"raw ELF32 mapping, BSS and CPU handoff", test_raw_elf_maps_segments_bss_and_runs_cpu},
        {"raw ELF non-word payload size", test_raw_elf_accepts_non_word_aligned_file_segment_size},
        {"Vita FSELF segment-info offsets", test_fself_uses_segment_info_payload_offsets},
        {"Thumb entry CPU state", test_thumb_entry_initializes_cpu_state},
        {"unload releases image mappings", test_unload_releases_virtual_and_physical_image},
        {"encrypted SELF rejection", test_encrypted_self_is_rejected_without_allocating_memory},
        {"compressed FSELF decompression", test_compressed_fself_decompresses_to_expected_segment_bytes},
        {"compressed FSELF output size validation", test_compressed_fself_rejects_wrong_decompressed_size},
        {"corrupt compressed FSELF rollback", test_corrupt_compressed_fself_rolls_back_all_resources},
        {"truncated compressed FSELF rollback", test_truncated_compressed_fself_stream_rolls_back},
        {"compressed FSELF padding validation", test_compressed_fself_rejects_nonzero_alignment_padding},
        {"short and long SCE relocations", test_relocatable_vita_elf_applies_short_and_long_records},
        {"module_start segment consistency", test_module_start_must_match_module_info_segment},
        {"relocation target bounds rollback", test_relocation_target_bounds_fail_transactionally},
        {"ARM branch relocation", test_relocatable_vita_elf_patches_arm_branch},
        {"Thumb BL relocation", test_relocatable_vita_elf_patches_thumb_bl},
        {"ARM relocation opcode validation", test_relocation_rejects_bad_arm_opcode_and_rolls_back},
        {"Thumb relocation opcode validation", test_relocation_rejects_bad_thumb_opcode},
        {"load PRX without module_start", test_relocatable_module_without_start_can_be_loaded_as_library},
        {"truncated/non-ARM ELF rejection", test_truncated_and_non_arm_elf_rejected},
        {"program-header/segment bounds", test_bad_program_header_and_segment_ranges_rejected},
        {"entrypoint/overlapping page rejection", test_non_executable_entry_and_overlapping_pages_rejected},
        {"mapping failure rollback", test_mapping_failure_rolls_back_only_loader_resources},
        {"physical pool collision", test_physical_pool_overlap_is_reported},
        {"image exceeds pool rollback", test_image_larger_than_pool_rolls_back},
        {"SELF metadata and app type validation", test_invalid_self_metadata_and_type_rejected},
        {"explicit pool configuration", test_loader_requires_explicit_physical_pool_configuration},
    };
    unsigned passed = 0U;
    for (const auto& [name, test] : tests) {
        try { test(); ++passed; std::cout << "[PASS] " << name << '\n'; }
        catch (const std::exception& error) { std::cerr << "[FAIL] " << name << ": " << error.what() << '\n'; return 1; }
    }
    std::cout << passed << "/" << tests.size() << " tests passed\n";
    return 0;
}
