#include "vitabru/armv7/memory.hpp"

#include <algorithm>
#include <limits>
#include <sstream>

namespace vitabru::armv7 {
namespace {
const char* access_name(MemoryAccess access) noexcept {
    switch (access) {
    case MemoryAccess::Read: return "read";
    case MemoryAccess::Write: return "write";
    case MemoryAccess::Execute: return "execute";
    }
    return "access";
}
std::string fault_message(std::uint32_t address, MemoryAccess access, const std::string& why) {
    std::ostringstream stream;
    stream << "Guest memory " << access_name(access) << " fault at 0x" << std::hex
           << address << ": " << why;
    return stream.str();
}
} // namespace

MemoryFault::MemoryFault(std::uint32_t address, MemoryAccess access, const std::string& message)
    : MemoryFault(address, access, MemoryFaultReason::UnmappedAddress, message) {}

MemoryFault::MemoryFault(std::uint32_t address, MemoryAccess access, MemoryFaultReason reason,
                         const std::string& message, std::uint32_t physical_address,
                         bool has_physical_address)
    : std::runtime_error(fault_message(address, access, message)), address_(address), access_(access),
      reason_(reason), physical_address_(physical_address), has_physical_address_(has_physical_address) {}

namespace {
void check_guest_span(std::uint32_t address, std::size_t size, MemoryAccess access) {
    if (size != 0U && static_cast<std::uint64_t>(address) + size > (std::uint64_t{1} << 32U))
        throw MemoryFault(address, access, MemoryFaultReason::AddressOverflow, "access wraps the 32-bit guest address space");
}
}
std::uint8_t GuestMemory::read8(std::uint32_t address, MemoryPrivilege) const { return read8(address); }
void GuestMemory::write8(std::uint32_t address, std::uint8_t value, MemoryPrivilege) { write8(address, value); }
std::uint8_t GuestMemory::fetch8(std::uint32_t address, MemoryPrivilege) const { return fetch8(address); }

std::uint16_t GuestMemory::read16(std::uint32_t address) const { return read16(address, MemoryPrivilege::Kernel); }
std::uint32_t GuestMemory::read32(std::uint32_t address) const { return read32(address, MemoryPrivilege::Kernel); }
std::uint16_t GuestMemory::fetch16(std::uint32_t address) const { return fetch16(address, MemoryPrivilege::Kernel); }
std::uint32_t GuestMemory::fetch32(std::uint32_t address) const { return fetch32(address, MemoryPrivilege::Kernel); }
void GuestMemory::write16(std::uint32_t address, std::uint16_t value) { write16(address, value, MemoryPrivilege::Kernel); }
void GuestMemory::write32(std::uint32_t address, std::uint32_t value) { write32(address, value, MemoryPrivilege::Kernel); }

std::uint16_t GuestMemory::read16(std::uint32_t address, MemoryPrivilege privilege) const {
    check_guest_span(address, 2U, MemoryAccess::Read);
    const auto b0 = static_cast<std::uint16_t>(read8(address, privilege));
    const auto b1 = static_cast<std::uint16_t>(read8(address + 1U, privilege));
    return static_cast<std::uint16_t>(b0 | (b1 << 8U));
}
std::uint32_t GuestMemory::read32(std::uint32_t address, MemoryPrivilege privilege) const {
    check_guest_span(address, 4U, MemoryAccess::Read);
    const auto b0 = static_cast<std::uint32_t>(read8(address, privilege));
    const auto b1 = static_cast<std::uint32_t>(read8(address + 1U, privilege));
    const auto b2 = static_cast<std::uint32_t>(read8(address + 2U, privilege));
    const auto b3 = static_cast<std::uint32_t>(read8(address + 3U, privilege));
    return b0 | (b1 << 8U) | (b2 << 16U) | (b3 << 24U);
}
std::uint16_t GuestMemory::fetch16(std::uint32_t address, MemoryPrivilege privilege) const {
    check_guest_span(address, 2U, MemoryAccess::Execute);
    const auto b0 = static_cast<std::uint16_t>(fetch8(address, privilege));
    const auto b1 = static_cast<std::uint16_t>(fetch8(address + 1U, privilege));
    return static_cast<std::uint16_t>(b0 | (b1 << 8U));
}
std::uint32_t GuestMemory::fetch32(std::uint32_t address, MemoryPrivilege privilege) const {
    check_guest_span(address, 4U, MemoryAccess::Execute);
    const auto b0 = static_cast<std::uint32_t>(fetch8(address, privilege));
    const auto b1 = static_cast<std::uint32_t>(fetch8(address + 1U, privilege));
    const auto b2 = static_cast<std::uint32_t>(fetch8(address + 2U, privilege));
    const auto b3 = static_cast<std::uint32_t>(fetch8(address + 3U, privilege));
    return b0 | (b1 << 8U) | (b2 << 16U) | (b3 << 24U);
}
void GuestMemory::write16(std::uint32_t address, std::uint16_t value, MemoryPrivilege privilege) {
    check_guest_span(address, 2U, MemoryAccess::Write);
    write8(address, static_cast<std::uint8_t>(value & 0xFFU), privilege);
    write8(address + 1U, static_cast<std::uint8_t>((value >> 8U) & 0xFFU), privilege);
}
void GuestMemory::write32(std::uint32_t address, std::uint32_t value, MemoryPrivilege privilege) {
    check_guest_span(address, 4U, MemoryAccess::Write);
    write8(address, static_cast<std::uint8_t>(value & 0xFFU), privilege);
    write8(address + 1U, static_cast<std::uint8_t>((value >> 8U) & 0xFFU), privilege);
    write8(address + 2U, static_cast<std::uint8_t>((value >> 16U) & 0xFFU), privilege);
    write8(address + 3U, static_cast<std::uint8_t>((value >> 24U) & 0xFFU), privilege);
}

std::uint8_t AddressSpace::permission_for(MemoryAccess access) noexcept {
    switch (access) {
    case MemoryAccess::Read: return Read;
    case MemoryAccess::Write: return Write;
    case MemoryAccess::Execute: return Execute;
    }
    return 0;
}
void AddressSpace::map(std::uint32_t base, std::size_t size, std::uint8_t permissions) {
    if (size == 0U) throw std::invalid_argument("Cannot map a zero-sized guest memory region");
    if ((permissions & static_cast<std::uint8_t>(~ReadWriteExecute)) != 0U || permissions == 0U)
        throw std::invalid_argument("Invalid guest memory permissions");
    const std::uint64_t end = static_cast<std::uint64_t>(base) + size;
    if (end > (std::uint64_t{1} << 32U))
        throw std::out_of_range("Guest memory mapping exceeds the 32-bit address space");
    for (const Region& region : regions_) {
        const std::uint64_t other_end = static_cast<std::uint64_t>(region.base) + region.size;
        if (static_cast<std::uint64_t>(base) < other_end &&
            static_cast<std::uint64_t>(region.base) < end)
            throw std::invalid_argument("Guest memory mappings must not overlap");
    }
    Region region;
    region.base = base; region.size = size; region.permissions = permissions;
    region.bytes.resize(size, 0U);
    regions_.push_back(std::move(region));
    std::sort(regions_.begin(), regions_.end(), [](const Region& lhs, const Region& rhs) {
        return lhs.base < rhs.base;
    });
}
void AddressSpace::unmap(std::uint32_t base) {
    const auto it = std::find_if(regions_.begin(), regions_.end(), [base](const Region& region) {
        return region.base == base;
    });
    if (it == regions_.end()) throw std::out_of_range("No guest memory region starts at the requested address");
    regions_.erase(it);
}
void AddressSpace::clear() noexcept { regions_.clear(); }
const AddressSpace::Region* AddressSpace::find_region(std::uint32_t address, MemoryAccess access) const noexcept {
    const std::uint8_t required = permission_for(access);
    for (const Region& region : regions_) {
        if (address >= region.base &&
            static_cast<std::uint64_t>(address) < static_cast<std::uint64_t>(region.base) + region.size) {
            if ((region.permissions & required) == required) return &region;
            return nullptr;
        }
    }
    return nullptr;
}
AddressSpace::Region* AddressSpace::find_region(std::uint32_t address, MemoryAccess access) noexcept {
    const std::uint8_t required = permission_for(access);
    for (Region& region : regions_) {
        if (address >= region.base &&
            static_cast<std::uint64_t>(address) < static_cast<std::uint64_t>(region.base) + region.size) {
            if ((region.permissions & required) == required) return &region;
            return nullptr;
        }
    }
    return nullptr;
}
std::uint8_t AddressSpace::read8(std::uint32_t address) const {
    const Region* region = find_region(address, MemoryAccess::Read);
    if (region == nullptr) throw MemoryFault(address, MemoryAccess::Read, "unmapped address or read permission denied");
    return region->bytes[static_cast<std::size_t>(address - region->base)];
}
void AddressSpace::write8(std::uint32_t address, std::uint8_t value) {
    Region* region = find_region(address, MemoryAccess::Write);
    if (region == nullptr) throw MemoryFault(address, MemoryAccess::Write, "unmapped address or write permission denied");
    region->bytes[static_cast<std::size_t>(address - region->base)] = value;
}
std::uint8_t AddressSpace::fetch8(std::uint32_t address) const {
    const Region* region = find_region(address, MemoryAccess::Execute);
    if (region == nullptr) throw MemoryFault(address, MemoryAccess::Execute, "unmapped address or execute permission denied");
    return region->bytes[static_cast<std::size_t>(address - region->base)];
}
std::size_t AddressSpace::mapped_bytes() const noexcept {
    std::size_t total = 0;
    for (const Region& region : regions_) total += region.size;
    return total;
}
bool AddressSpace::is_mapped(std::uint32_t address, MemoryAccess access) const noexcept {
    return find_region(address, access) != nullptr;
}
} // namespace vitabru::armv7
