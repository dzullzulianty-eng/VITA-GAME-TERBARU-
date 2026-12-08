#include "vitabru/armv7/virtual_memory.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace vitabru::armv7 {
namespace {
constexpr std::uint64_t kAddressSpaceEnd = std::uint64_t{1} << 32U;

[[nodiscard]] std::uint64_t checked_end(std::uint32_t base, std::uint64_t size, const char* what) {
    if (size == 0U) throw std::invalid_argument(std::string(what) + " size must be greater than zero");
    const std::uint64_t end = static_cast<std::uint64_t>(base) + size;
    if (end > kAddressSpaceEnd) throw std::out_of_range(std::string(what) + " exceeds the 32-bit address space");
    return end;
}

[[nodiscard]] const char* access_text(MemoryAccess access) noexcept {
    switch (access) {
    case MemoryAccess::Read: return "read";
    case MemoryAccess::Write: return "write";
    case MemoryAccess::Execute: return "execute";
    }
    return "access";
}

[[nodiscard]] std::uint32_t mapping_size_value(MappingSize size) {
    const auto value = static_cast<std::uint32_t>(size);
    switch (size) {
    case MappingSize::SmallPage4KiB:
    case MappingSize::LargePage64KiB:
    case MappingSize::Section1MiB:
    case MappingSize::Supersection16MiB: return value;
    }
    throw std::invalid_argument("Unsupported ARM mapping size");
}

[[nodiscard]] bool is_power_of_two(std::uint64_t value) noexcept {
    return value != 0U && (value & (value - 1U)) == 0U;
}

[[nodiscard]] std::uint64_t align_up(std::uint64_t value, std::uint64_t alignment) {
    const std::uint64_t mask = alignment - 1U;
    if (value > std::numeric_limits<std::uint64_t>::max() - mask)
        throw std::overflow_error("Virtual address alignment overflow");
    return (value + mask) & ~mask;
}
} // namespace

std::uint8_t PhysicalMemory::permission_for(MemoryAccess access) noexcept {
    switch (access) {
    case MemoryAccess::Read: return Read;
    case MemoryAccess::Write: return Write;
    case MemoryAccess::Execute: return Execute;
    }
    return 0U;
}

void PhysicalMemory::add_region(std::uint32_t base, std::size_t size, PhysicalMemoryKind kind,
                                std::uint8_t permissions, std::string name) {
    if (size == 0U) throw std::invalid_argument("Physical memory region cannot be empty");
    if (permissions == 0U || (permissions & static_cast<std::uint8_t>(~ReadWriteExecute)) != 0U)
        throw std::invalid_argument("Invalid physical memory permissions");
    const std::uint64_t end = checked_end(base, size, "Physical memory region");
    for (const Region& region : regions_) {
        const std::uint64_t other_end = static_cast<std::uint64_t>(region.info.base) + region.info.size;
        if (static_cast<std::uint64_t>(base) < other_end &&
            static_cast<std::uint64_t>(region.info.base) < end)
            throw std::invalid_argument("Physical memory regions must not overlap");
    }

    Region region;
    region.info = {base, static_cast<std::uint64_t>(size), kind, permissions, std::move(name)};
    region.bytes.resize(size, 0U);
    regions_.push_back(std::move(region));
    std::sort(regions_.begin(), regions_.end(), [](const Region& lhs, const Region& rhs) {
        return lhs.info.base < rhs.info.base;
    });
}

void PhysicalMemory::remove_region(std::uint32_t base) {
    const auto it = std::find_if(regions_.begin(), regions_.end(), [base](const Region& region) {
        return region.info.base == base;
    });
    if (it == regions_.end()) throw std::out_of_range("No physical memory region starts at this address");
    regions_.erase(it);
}

void PhysicalMemory::clear() noexcept { regions_.clear(); }

const PhysicalMemory::Region* PhysicalMemory::find_region(std::uint32_t address, MemoryAccess access) const noexcept {
    const std::uint8_t required = permission_for(access);
    for (const Region& region : regions_) {
        const std::uint64_t end = static_cast<std::uint64_t>(region.info.base) + region.info.size;
        if (address >= region.info.base && static_cast<std::uint64_t>(address) < end)
            return (region.info.permissions & required) == required ? &region : nullptr;
    }
    return nullptr;
}

PhysicalMemory::Region* PhysicalMemory::find_region(std::uint32_t address, MemoryAccess access) noexcept {
    const std::uint8_t required = permission_for(access);
    for (Region& region : regions_) {
        const std::uint64_t end = static_cast<std::uint64_t>(region.info.base) + region.info.size;
        if (address >= region.info.base && static_cast<std::uint64_t>(address) < end)
            return (region.info.permissions & required) == required ? &region : nullptr;
    }
    return nullptr;
}

std::uint8_t PhysicalMemory::read8(std::uint32_t address) const {
    const Region* region = find_region(address, MemoryAccess::Read);
    if (region == nullptr) {
        const bool in_region = region_info(address) != nullptr;
        throw MemoryFault(address, MemoryAccess::Read,
                          in_region ? MemoryFaultReason::PhysicalPermissionDenied : MemoryFaultReason::PhysicalAddressUnmapped,
                          in_region ? "physical region denies reads" : "physical address is not backed by a memory region");
    }
    return region->bytes[static_cast<std::size_t>(address - region->info.base)];
}

void PhysicalMemory::write8(std::uint32_t address, std::uint8_t value) {
    Region* region = find_region(address, MemoryAccess::Write);
    if (region == nullptr) {
        const bool in_region = region_info(address) != nullptr;
        throw MemoryFault(address, MemoryAccess::Write,
                          in_region ? MemoryFaultReason::PhysicalPermissionDenied : MemoryFaultReason::PhysicalAddressUnmapped,
                          in_region ? "physical region denies writes" : "physical address is not backed by a memory region");
    }
    region->bytes[static_cast<std::size_t>(address - region->info.base)] = value;
}

std::uint8_t PhysicalMemory::fetch8(std::uint32_t address) const {
    const Region* region = find_region(address, MemoryAccess::Execute);
    if (region == nullptr) {
        const bool in_region = region_info(address) != nullptr;
        throw MemoryFault(address, MemoryAccess::Execute,
                          in_region ? MemoryFaultReason::PhysicalPermissionDenied : MemoryFaultReason::PhysicalAddressUnmapped,
                          in_region ? "physical region denies instruction fetch" : "physical address is not backed by a memory region");
    }
    return region->bytes[static_cast<std::size_t>(address - region->info.base)];
}

bool PhysicalMemory::contains(std::uint32_t address, std::size_t size, MemoryAccess access) const noexcept {
    if (size == 0U) return false;
    const std::uint64_t end = static_cast<std::uint64_t>(address) + size;
    if (end > kAddressSpaceEnd) return false;
    const std::uint8_t required = permission_for(access);
    for (const Region& region : regions_) {
        const std::uint64_t region_end = static_cast<std::uint64_t>(region.info.base) + region.info.size;
        if (address >= region.info.base && end <= region_end)
            return (region.info.permissions & required) == required;
    }
    return false;
}

bool PhysicalMemory::contains(std::uint32_t address, std::size_t size) const noexcept {
    if (size == 0U) return false;
    const std::uint64_t end = static_cast<std::uint64_t>(address) + size;
    if (end > kAddressSpaceEnd) return false;
    for (const Region& region : regions_) {
        const std::uint64_t region_end = static_cast<std::uint64_t>(region.info.base) + region.info.size;
        if (address >= region.info.base && end <= region_end) return true;
    }
    return false;
}

const PhysicalRegionInfo* PhysicalMemory::region_info(std::uint32_t address) const noexcept {
    for (const Region& region : regions_) {
        const std::uint64_t end = static_cast<std::uint64_t>(region.info.base) + region.info.size;
        if (address >= region.info.base && static_cast<std::uint64_t>(address) < end) return &region.info;
    }
    return nullptr;
}

std::uint64_t PhysicalMemory::allocated_bytes() const noexcept {
    std::uint64_t total = 0U;
    for (const Region& region : regions_) total += region.info.size;
    return total;
}

std::uint8_t VirtualMemory::physical_permission_mask(const PagePermissions& permissions) noexcept {
    std::uint8_t result = 0U;
    if (permissions.read) result |= PhysicalMemory::Read;
    if (permissions.write) result |= PhysicalMemory::Write;
    if (permissions.execute) result |= PhysicalMemory::Execute;
    return result;
}

bool VirtualMemory::access_allowed(const PagePermissions& permissions, MemoryAccess access,
                                   MemoryPrivilege privilege) noexcept {
    if (privilege == MemoryPrivilege::User && !permissions.user_accessible) return false;
    switch (access) {
    case MemoryAccess::Read: return permissions.read;
    case MemoryAccess::Write: return permissions.write;
    case MemoryAccess::Execute: return permissions.execute;
    }
    return false;
}

VirtualMemory::MappingMap::const_iterator VirtualMemory::find_mapping(std::uint32_t address) const noexcept {
    auto it = mappings_.upper_bound(address);
    if (it == mappings_.begin()) return mappings_.end();
    --it;
    const std::uint64_t end = static_cast<std::uint64_t>(it->second.virtual_base) + it->second.size;
    return static_cast<std::uint64_t>(address) < end ? it : mappings_.end();
}

VirtualMemory::MappingMap::iterator VirtualMemory::find_mapping(std::uint32_t address) noexcept {
    auto it = mappings_.upper_bound(address);
    if (it == mappings_.begin()) return mappings_.end();
    --it;
    const std::uint64_t end = static_cast<std::uint64_t>(it->second.virtual_base) + it->second.size;
    return static_cast<std::uint64_t>(address) < end ? it : mappings_.end();
}

void VirtualMemory::map(std::uint32_t virtual_base, std::uint32_t physical_base, std::size_t size,
                        PagePermissions permissions, MappingSize mapping_size) {
    const std::uint32_t granularity = mapping_size_value(mapping_size);
    const std::uint64_t virtual_end = checked_end(virtual_base, size, "Virtual mapping");
    (void)checked_end(physical_base, size, "Physical mapping");
    if (!permissions.valid()) throw std::invalid_argument("A mapping must grant at least one access permission");
    if ((virtual_base % granularity) != 0U || (physical_base % granularity) != 0U ||
        (size % granularity) != 0U)
        throw std::invalid_argument("Virtual base, physical base, and mapping size must align to mapping granularity");

    const auto next = mappings_.lower_bound(virtual_base);
    if (next != mappings_.end() && static_cast<std::uint64_t>(next->second.virtual_base) < virtual_end)
        throw std::invalid_argument("Virtual mapping overlaps an existing mapping");
    if (next != mappings_.begin()) {
        const auto previous = std::prev(next);
        const std::uint64_t previous_end = static_cast<std::uint64_t>(previous->second.virtual_base) + previous->second.size;
        if (previous_end > virtual_base) throw std::invalid_argument("Virtual mapping overlaps an existing mapping");
    }

    const std::uint8_t required = physical_permission_mask(permissions);
    if ((required & PhysicalMemory::Read) != 0U && !physical_memory_.contains(physical_base, size, MemoryAccess::Read))
        throw std::invalid_argument("Physical range is not fully backed by readable memory");
    if ((required & PhysicalMemory::Write) != 0U && !physical_memory_.contains(physical_base, size, MemoryAccess::Write))
        throw std::invalid_argument("Physical range is not fully backed by writable memory");
    if ((required & PhysicalMemory::Execute) != 0U && !physical_memory_.contains(physical_base, size, MemoryAccess::Execute))
        throw std::invalid_argument("Physical range is not fully backed by executable memory");

    // Copy-then-swap ensures no partial page-table update if allocation of a map node fails.
    MappingMap updated = mappings_;
    for (std::uint64_t offset = 0U; offset < size; offset += granularity) {
        const auto va = static_cast<std::uint32_t>(static_cast<std::uint64_t>(virtual_base) + offset);
        const auto pa = static_cast<std::uint32_t>(static_cast<std::uint64_t>(physical_base) + offset);
        updated.emplace(va, Mapping{va, pa, granularity, permissions});
    }
    mappings_.swap(updated);
}

VirtualMemory::MappingMap::const_iterator VirtualMemory::validate_complete_range(
    std::uint32_t virtual_base, std::size_t size) const {
    const std::uint64_t end = checked_end(virtual_base, size, "Virtual mapping range");
    auto it = mappings_.find(virtual_base);
    if (it == mappings_.end()) throw std::out_of_range("Virtual range does not start at a mapping boundary");
    std::uint64_t cursor = virtual_base;
    auto first = it;
    while (cursor < end) {
        if (it == mappings_.end() || it->second.virtual_base != cursor)
            throw std::invalid_argument("Virtual range contains a gap or cuts through a mapping");
        cursor += it->second.size;
        if (cursor > end) throw std::invalid_argument("Virtual range cuts through a mapping entry");
        ++it;
    }
    if (cursor != end) throw std::invalid_argument("Virtual range does not end on a mapping boundary");
    return first;
}

void VirtualMemory::unmap(std::uint32_t virtual_base, std::size_t size) {
    (void)validate_complete_range(virtual_base, size);
    const std::uint64_t end = static_cast<std::uint64_t>(virtual_base) + size;
    MappingMap updated = mappings_;
    auto erase_it = updated.find(virtual_base);
    while (erase_it != updated.end() && erase_it->first < end) erase_it = updated.erase(erase_it);
    mappings_.swap(updated);
}

void VirtualMemory::protect(std::uint32_t virtual_base, std::size_t size, PagePermissions permissions) {
    if (!permissions.valid()) throw std::invalid_argument("A mapping must grant at least one access permission");
    const auto first = validate_complete_range(virtual_base, size);
    const std::uint64_t end = static_cast<std::uint64_t>(virtual_base) + size;
    const std::uint8_t required = physical_permission_mask(permissions);
    for (auto it = first; it != mappings_.end() && it->second.virtual_base < end; ++it) {
        const auto& mapping = it->second;
        if ((required & PhysicalMemory::Read) != 0U && !physical_memory_.contains(mapping.physical_base, mapping.size, MemoryAccess::Read))
            throw std::invalid_argument("Physical mapping does not permit read access");
        if ((required & PhysicalMemory::Write) != 0U && !physical_memory_.contains(mapping.physical_base, mapping.size, MemoryAccess::Write))
            throw std::invalid_argument("Physical mapping does not permit write access");
        if ((required & PhysicalMemory::Execute) != 0U && !physical_memory_.contains(mapping.physical_base, mapping.size, MemoryAccess::Execute))
            throw std::invalid_argument("Physical mapping does not permit execute access");
    }
    MappingMap updated = mappings_;
    auto it = updated.find(virtual_base);
    while (it != updated.end() && it->second.virtual_base < end) {
        it->second.permissions = permissions;
        ++it;
    }
    mappings_.swap(updated);
}

AddressTranslation VirtualMemory::translate(std::uint32_t virtual_address, MemoryAccess access,
                                            MemoryPrivilege privilege) const {
    const auto it = find_mapping(virtual_address);
    if (it == mappings_.end())
        throw MemoryFault(virtual_address, access, MemoryFaultReason::UnmappedAddress,
                          "virtual address has no page-table mapping");
    const Mapping& mapping = it->second;
    if (privilege == MemoryPrivilege::User && !mapping.permissions.user_accessible)
        throw MemoryFault(virtual_address, access, MemoryFaultReason::UserAccessDenied,
                          "mapping is restricted to privileged code");
    if (!access_allowed(mapping.permissions, access, privilege))
        throw MemoryFault(virtual_address, access, MemoryFaultReason::PermissionDenied,
                          std::string("virtual mapping denies ") + access_text(access));
    const std::uint32_t offset = virtual_address - mapping.virtual_base;
    const std::uint32_t physical_address = mapping.physical_base + offset;
    if (!physical_memory_.contains(physical_address, 1U, access))
        throw MemoryFault(virtual_address, access, MemoryFaultReason::PhysicalPermissionDenied,
                          "mapped physical byte is no longer accessible", physical_address, true);
    const PhysicalRegionInfo* region = physical_memory_.region_info(physical_address);
    if (region == nullptr)
        throw MemoryFault(virtual_address, access, MemoryFaultReason::PhysicalAddressUnmapped,
                          "mapped physical byte is no longer backed", physical_address, true);
    return {virtual_address, physical_address, mapping.virtual_base, mapping.physical_base,
            mapping.size, region->kind, mapping.permissions};
}

std::uint8_t VirtualMemory::read8(std::uint32_t address) const { return read8(address, MemoryPrivilege::Kernel); }
void VirtualMemory::write8(std::uint32_t address, std::uint8_t value) { write8(address, value, MemoryPrivilege::Kernel); }
std::uint8_t VirtualMemory::fetch8(std::uint32_t address) const { return fetch8(address, MemoryPrivilege::Kernel); }
std::uint8_t VirtualMemory::read8(std::uint32_t address, MemoryPrivilege privilege) const {
    const auto translated = translate(address, MemoryAccess::Read, privilege);
    return physical_memory_.read8(translated.physical_address);
}
void VirtualMemory::write8(std::uint32_t address, std::uint8_t value, MemoryPrivilege privilege) {
    const auto translated = translate(address, MemoryAccess::Write, privilege);
    physical_memory_.write8(translated.physical_address, value);
}
std::uint8_t VirtualMemory::fetch8(std::uint32_t address, MemoryPrivilege privilege) const {
    const auto translated = translate(address, MemoryAccess::Execute, privilege);
    return physical_memory_.fetch8(translated.physical_address);
}

std::uint16_t VirtualMemory::read16(std::uint32_t address, MemoryPrivilege privilege) const {
    if (address > std::numeric_limits<std::uint32_t>::max() - 1U)
        throw MemoryFault(address, MemoryAccess::Read, MemoryFaultReason::AddressOverflow, "16-bit read wraps the virtual address space");
    const auto t0 = translate(address, MemoryAccess::Read, privilege);
    const auto t1 = translate(address + 1U, MemoryAccess::Read, privilege);
    const auto b0 = static_cast<std::uint16_t>(physical_memory_.read8(t0.physical_address));
    const auto b1 = static_cast<std::uint16_t>(physical_memory_.read8(t1.physical_address));
    return static_cast<std::uint16_t>(b0 | (b1 << 8U));
}

std::uint32_t VirtualMemory::read32(std::uint32_t address, MemoryPrivilege privilege) const {
    if (address > std::numeric_limits<std::uint32_t>::max() - 3U)
        throw MemoryFault(address, MemoryAccess::Read, MemoryFaultReason::AddressOverflow, "32-bit read wraps the virtual address space");
    const auto t0 = translate(address, MemoryAccess::Read, privilege);
    const auto t1 = translate(address + 1U, MemoryAccess::Read, privilege);
    const auto t2 = translate(address + 2U, MemoryAccess::Read, privilege);
    const auto t3 = translate(address + 3U, MemoryAccess::Read, privilege);
    const auto b0 = static_cast<std::uint32_t>(physical_memory_.read8(t0.physical_address));
    const auto b1 = static_cast<std::uint32_t>(physical_memory_.read8(t1.physical_address));
    const auto b2 = static_cast<std::uint32_t>(physical_memory_.read8(t2.physical_address));
    const auto b3 = static_cast<std::uint32_t>(physical_memory_.read8(t3.physical_address));
    return b0 | (b1 << 8U) | (b2 << 16U) | (b3 << 24U);
}

std::uint16_t VirtualMemory::fetch16(std::uint32_t address, MemoryPrivilege privilege) const {
    if (address > std::numeric_limits<std::uint32_t>::max() - 1U)
        throw MemoryFault(address, MemoryAccess::Execute, MemoryFaultReason::AddressOverflow, "16-bit fetch wraps the virtual address space");
    const auto t0 = translate(address, MemoryAccess::Execute, privilege);
    const auto t1 = translate(address + 1U, MemoryAccess::Execute, privilege);
    const auto b0 = static_cast<std::uint16_t>(physical_memory_.fetch8(t0.physical_address));
    const auto b1 = static_cast<std::uint16_t>(physical_memory_.fetch8(t1.physical_address));
    return static_cast<std::uint16_t>(b0 | (b1 << 8U));
}

std::uint32_t VirtualMemory::fetch32(std::uint32_t address, MemoryPrivilege privilege) const {
    if (address > std::numeric_limits<std::uint32_t>::max() - 3U)
        throw MemoryFault(address, MemoryAccess::Execute, MemoryFaultReason::AddressOverflow, "32-bit fetch wraps the virtual address space");
    const auto t0 = translate(address, MemoryAccess::Execute, privilege);
    const auto t1 = translate(address + 1U, MemoryAccess::Execute, privilege);
    const auto t2 = translate(address + 2U, MemoryAccess::Execute, privilege);
    const auto t3 = translate(address + 3U, MemoryAccess::Execute, privilege);
    const auto b0 = static_cast<std::uint32_t>(physical_memory_.fetch8(t0.physical_address));
    const auto b1 = static_cast<std::uint32_t>(physical_memory_.fetch8(t1.physical_address));
    const auto b2 = static_cast<std::uint32_t>(physical_memory_.fetch8(t2.physical_address));
    const auto b3 = static_cast<std::uint32_t>(physical_memory_.fetch8(t3.physical_address));
    return b0 | (b1 << 8U) | (b2 << 16U) | (b3 << 24U);
}

void VirtualMemory::write16(std::uint32_t address, std::uint16_t value, MemoryPrivilege privilege) {
    if (address > std::numeric_limits<std::uint32_t>::max() - 1U)
        throw MemoryFault(address, MemoryAccess::Write, MemoryFaultReason::AddressOverflow, "16-bit write wraps the virtual address space");
    const auto t0 = translate(address, MemoryAccess::Write, privilege);
    const auto t1 = translate(address + 1U, MemoryAccess::Write, privilege);
    physical_memory_.write8(t0.physical_address, static_cast<std::uint8_t>(value & 0xFFU));
    physical_memory_.write8(t1.physical_address, static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
}

void VirtualMemory::write32(std::uint32_t address, std::uint32_t value, MemoryPrivilege privilege) {
    if (address > std::numeric_limits<std::uint32_t>::max() - 3U)
        throw MemoryFault(address, MemoryAccess::Write, MemoryFaultReason::AddressOverflow, "32-bit write wraps the virtual address space");
    const auto t0 = translate(address, MemoryAccess::Write, privilege);
    const auto t1 = translate(address + 1U, MemoryAccess::Write, privilege);
    const auto t2 = translate(address + 2U, MemoryAccess::Write, privilege);
    const auto t3 = translate(address + 3U, MemoryAccess::Write, privilege);
    physical_memory_.write8(t0.physical_address, static_cast<std::uint8_t>(value & 0xFFU));
    physical_memory_.write8(t1.physical_address, static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    physical_memory_.write8(t2.physical_address, static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
    physical_memory_.write8(t3.physical_address, static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
}

bool VirtualMemory::is_mapped(std::uint32_t virtual_address, MemoryAccess access,
                              MemoryPrivilege privilege) const noexcept {
    try { (void)translate(virtual_address, access, privilege); return true; }
    catch (...) { return false; }
}

std::uint64_t VirtualMemory::mapped_bytes() const noexcept {
    std::uint64_t total = 0U;
    for (const auto& [base, mapping] : mappings_) { (void)base; total += mapping.size; }
    return total;
}

VirtualAddressAllocator::VirtualAddressAllocator(std::uint32_t base, std::uint64_t size) {
    (void)checked_end(base, size, "Virtual address allocator range");
    free_ranges_.emplace(base, size);
}

std::uint32_t VirtualAddressAllocator::allocate(std::uint64_t size, std::uint32_t alignment) {
    if (size == 0U) throw std::invalid_argument("Virtual allocation size must be greater than zero");
    if (!is_power_of_two(alignment)) throw std::invalid_argument("Virtual allocation alignment must be a power of two");
    for (auto it = free_ranges_.begin(); it != free_ranges_.end(); ++it) {
        const std::uint64_t range_base = it->first, range_size = it->second;
        const std::uint64_t aligned_base = align_up(range_base, alignment);
        const std::uint64_t range_end = range_base + range_size;
        if (aligned_base > range_end || size > range_end - aligned_base) continue;
        const std::uint64_t allocation_end = aligned_base + size;
        const auto guest_base = static_cast<std::uint32_t>(aligned_base);
        auto updated_free = free_ranges_;
        auto updated_allocations = allocations_;
        updated_free.erase(range_base);
        if (aligned_base > range_base) updated_free.emplace(range_base, aligned_base - range_base);
        if (allocation_end < range_end) updated_free.emplace(allocation_end, range_end - allocation_end);
        updated_allocations.emplace(guest_base, size);
        free_ranges_.swap(updated_free);
        allocations_.swap(updated_allocations);
        return guest_base;
    }
    throw std::bad_alloc();
}

void VirtualAddressAllocator::release(std::uint32_t base) {
    auto updated_free = free_ranges_;
    auto updated_allocations = allocations_;
    const auto allocation = updated_allocations.find(base);
    if (allocation == updated_allocations.end()) throw std::out_of_range("Virtual allocation base is not currently allocated");
    std::uint64_t free_base = base;
    std::uint64_t free_size = allocation->second;
    updated_allocations.erase(allocation);

    auto next = updated_free.lower_bound(free_base);
    if (next != updated_free.begin()) {
        auto previous = std::prev(next);
        const std::uint64_t previous_end = previous->first + previous->second;
        if (previous_end == free_base) {
            free_base = previous->first;
            free_size += previous->second;
            updated_free.erase(previous);
        }
    }
    next = updated_free.lower_bound(free_base);
    if (next != updated_free.end() && free_base + free_size == next->first) {
        free_size += next->second;
        updated_free.erase(next);
    }
    updated_free.emplace(free_base, free_size);
    free_ranges_.swap(updated_free);
    allocations_.swap(updated_allocations);
}

bool VirtualAddressAllocator::is_allocated(std::uint32_t base) const noexcept {
    return allocations_.find(base) != allocations_.end();
}

std::uint64_t VirtualAddressAllocator::free_bytes() const noexcept {
    std::uint64_t total = 0U;
    for (const auto& [base, size] : free_ranges_) { (void)base; total += size; }
    return total;
}

} // namespace vitabru::armv7
