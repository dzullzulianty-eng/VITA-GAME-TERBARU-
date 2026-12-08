#pragma once

#include "vitabru/armv7/memory.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace vitabru::armv7 {

inline constexpr std::uint32_t kArmv7SmallPageSize = 0x00001000U;

enum class PhysicalMemoryKind : std::uint8_t { MainRam, VideoRam, ScratchRam, DeviceMemory };

struct PhysicalRegionInfo {
    std::uint32_t base{};
    std::uint64_t size{};
    PhysicalMemoryKind kind{PhysicalMemoryKind::MainRam};
    std::uint8_t permissions{};
    std::string name{};
};

class PhysicalMemory final {
public:
    enum Permission : std::uint8_t {
        Read = 1U << 0U,
        Write = 1U << 1U,
        Execute = 1U << 2U,
        ReadWrite = Read | Write,
        ReadExecute = Read | Execute,
        ReadWriteExecute = Read | Write | Execute,
    };

    void add_region(std::uint32_t base, std::size_t size, PhysicalMemoryKind kind,
                    std::uint8_t permissions, std::string name = {});
    void remove_region(std::uint32_t base);
    void clear() noexcept;

    [[nodiscard]] std::uint8_t read8(std::uint32_t address) const;
    void write8(std::uint32_t address, std::uint8_t value);
    [[nodiscard]] std::uint8_t fetch8(std::uint32_t address) const;

    [[nodiscard]] bool contains(std::uint32_t address, std::size_t size,
                                MemoryAccess access) const noexcept;
    [[nodiscard]] bool contains(std::uint32_t address, std::size_t size) const noexcept;
    [[nodiscard]] const PhysicalRegionInfo* region_info(std::uint32_t address) const noexcept;
    [[nodiscard]] std::size_t region_count() const noexcept { return regions_.size(); }
    [[nodiscard]] std::uint64_t allocated_bytes() const noexcept;

private:
    struct Region {
        PhysicalRegionInfo info;
        std::vector<std::uint8_t> bytes;
    };
    [[nodiscard]] const Region* find_region(std::uint32_t address, MemoryAccess access) const noexcept;
    [[nodiscard]] Region* find_region(std::uint32_t address, MemoryAccess access) noexcept;
    [[nodiscard]] static std::uint8_t permission_for(MemoryAccess access) noexcept;
    std::vector<Region> regions_{};
};

// Software mapping granularities matching the ARM short-descriptor size classes.
// CP15 descriptor bits, TLB behavior, and hardware page-table walks are not implemented yet.
enum class MappingSize : std::uint32_t {
    SmallPage4KiB = 0x00001000U,
    LargePage64KiB = 0x00010000U,
    Section1MiB = 0x00100000U,
    Supersection16MiB = 0x01000000U,
};

struct PagePermissions {
    bool read{true};
    bool write{true};
    bool execute{false};
    bool user_accessible{false};

    [[nodiscard]] constexpr bool valid() const noexcept { return read || write || execute; }
    [[nodiscard]] static constexpr PagePermissions kernel_rw() noexcept { return {true, true, false, false}; }
    [[nodiscard]] static constexpr PagePermissions kernel_rx() noexcept { return {true, false, true, false}; }
    [[nodiscard]] static constexpr PagePermissions user_ro() noexcept { return {true, false, false, true}; }
    [[nodiscard]] static constexpr PagePermissions user_rw() noexcept { return {true, true, false, true}; }
    [[nodiscard]] static constexpr PagePermissions user_rx() noexcept { return {true, false, true, true}; }
};

struct AddressTranslation {
    std::uint32_t virtual_address{};
    std::uint32_t physical_address{};
    std::uint32_t virtual_mapping_base{};
    std::uint32_t physical_mapping_base{};
    std::uint32_t mapping_size{};
    PhysicalMemoryKind physical_kind{PhysicalMemoryKind::MainRam};
    PagePermissions permissions{};
};

class VirtualMemory final : public GuestMemory {
public:
    using GuestMemory::read16;
    using GuestMemory::read32;
    using GuestMemory::fetch16;
    using GuestMemory::fetch32;
    using GuestMemory::write16;
    using GuestMemory::write32;

    explicit VirtualMemory(PhysicalMemory& physical_memory) noexcept : physical_memory_(physical_memory) {}

    // A map call validates the full range before publishing any new page-table entries.
    void map(std::uint32_t virtual_base, std::uint32_t physical_base, std::size_t size,
             PagePermissions permissions, MappingSize mapping_size = MappingSize::SmallPage4KiB);
    // Range operations must cover complete mapping entries. Partial large-page operations fail
    // rather than silently changing translation granularity.
    void unmap(std::uint32_t virtual_base, std::size_t size);
    void protect(std::uint32_t virtual_base, std::size_t size, PagePermissions permissions);
    [[nodiscard]] AddressTranslation translate(std::uint32_t virtual_address, MemoryAccess access,
                                               MemoryPrivilege privilege = MemoryPrivilege::Kernel) const;

    [[nodiscard]] std::uint8_t read8(std::uint32_t address) const override;
    void write8(std::uint32_t address, std::uint8_t value) override;
    [[nodiscard]] std::uint8_t fetch8(std::uint32_t address) const override;
    [[nodiscard]] std::uint8_t read8(std::uint32_t address, MemoryPrivilege privilege) const override;
    void write8(std::uint32_t address, std::uint8_t value, MemoryPrivilege privilege) override;
    [[nodiscard]] std::uint8_t fetch8(std::uint32_t address, MemoryPrivilege privilege) const override;
    [[nodiscard]] std::uint16_t read16(std::uint32_t address, MemoryPrivilege privilege) const override;
    [[nodiscard]] std::uint32_t read32(std::uint32_t address, MemoryPrivilege privilege) const override;
    [[nodiscard]] std::uint16_t fetch16(std::uint32_t address, MemoryPrivilege privilege) const override;
    [[nodiscard]] std::uint32_t fetch32(std::uint32_t address, MemoryPrivilege privilege) const override;
    void write16(std::uint32_t address, std::uint16_t value, MemoryPrivilege privilege) override;
    void write32(std::uint32_t address, std::uint32_t value, MemoryPrivilege privilege) override;

    [[nodiscard]] bool is_mapped(std::uint32_t virtual_address, MemoryAccess access,
                                 MemoryPrivilege privilege = MemoryPrivilege::Kernel) const noexcept;
    [[nodiscard]] std::size_t mapping_count() const noexcept { return mappings_.size(); }
    [[nodiscard]] std::uint64_t mapped_bytes() const noexcept;
    void clear() noexcept { mappings_.clear(); }

private:
    struct Mapping {
        std::uint32_t virtual_base{};
        std::uint32_t physical_base{};
        std::uint32_t size{};
        PagePermissions permissions{};
    };
    using MappingMap = std::map<std::uint32_t, Mapping>;

    [[nodiscard]] MappingMap::const_iterator find_mapping(std::uint32_t address) const noexcept;
    [[nodiscard]] MappingMap::iterator find_mapping(std::uint32_t address) noexcept;
    [[nodiscard]] static bool access_allowed(const PagePermissions& permissions, MemoryAccess access,
                                             MemoryPrivilege privilege) noexcept;
    [[nodiscard]] static std::uint8_t physical_permission_mask(const PagePermissions& permissions) noexcept;
    [[nodiscard]] MappingMap::const_iterator validate_complete_range(std::uint32_t virtual_base,
                                                                       std::size_t size) const;

    PhysicalMemory& physical_memory_;
    MappingMap mappings_{};
};

// First-fit address reservation for loaders and future kernel memory-block HLE.
// It manages virtual ranges only; it does not allocate physical memory or create mappings.
class VirtualAddressAllocator final {
public:
    VirtualAddressAllocator(std::uint32_t base, std::uint64_t size);
    [[nodiscard]] std::uint32_t allocate(std::uint64_t size, std::uint32_t alignment = kArmv7SmallPageSize);
    void release(std::uint32_t base);
    [[nodiscard]] bool is_allocated(std::uint32_t base) const noexcept;
    [[nodiscard]] std::uint64_t free_bytes() const noexcept;
    [[nodiscard]] std::size_t allocation_count() const noexcept { return allocations_.size(); }
private:
    std::map<std::uint64_t, std::uint64_t> free_ranges_{};
    std::map<std::uint32_t, std::uint64_t> allocations_{};
};

namespace vita_physical_layout {
// Reference interval documented by Vita Developer wiki; no 128 MiB host allocation is implied.
inline constexpr std::uint32_t VramBase = 0x20000000U;
inline constexpr std::uint32_t VramSize = 0x08000000U;
// Shared DRAM start listed for retail firmware 3.52+; configure the usable size per target profile.
inline constexpr std::uint32_t SharedDramBase = 0x40200000U;
} // namespace vita_physical_layout

} // namespace vitabru::armv7
