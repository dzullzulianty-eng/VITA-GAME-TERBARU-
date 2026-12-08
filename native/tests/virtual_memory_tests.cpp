#include "vitabru/armv7/virtual_memory.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace vitabru::armv7;
namespace {
struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
#define CHECK(x) do { if (!(x)) throw Failure(std::string("CHECK failed: ") + #x + " at line " + std::to_string(__LINE__)); } while (false)

void physical_regions_and_permissions() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x20000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWriteExecute, "main");
    pm.write8(0x10000010U, 0xABU);
    CHECK(pm.read8(0x10000010U) == 0xABU);
    CHECK(pm.contains(0x10000000U, 0x20000U));
    CHECK(pm.allocated_bytes() == 0x20000U);
    pm.add_region(0x20000000U, 0x1000U, PhysicalMemoryKind::VideoRam, PhysicalMemory::Read, "vram-ro");
    CHECK(pm.contains(0x20000000U, 0x100U, MemoryAccess::Read));
    CHECK(!pm.contains(0x20000000U, 0x100U, MemoryAccess::Write));
    bool denied = false;
    try { pm.write8(0x20000000U, 1U); }
    catch (const MemoryFault& f) { denied = f.reason() == MemoryFaultReason::PhysicalPermissionDenied; }
    CHECK(denied);
}
void physical_overlap_and_wrap_rejected() {
    PhysicalMemory pm;
    pm.add_region(0x1000U, 0x1000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite);
    bool overlap = false;
    try { pm.add_region(0x1800U, 0x1000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite); }
    catch (const std::invalid_argument&) { overlap = true; }
    CHECK(overlap);
    bool wrap = false;
    try { pm.add_region(0xFFFFFFF0U, 0x100U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite); }
    catch (const std::out_of_range&) { wrap = true; }
    CHECK(wrap);
}
void virtual_translation_and_aliases() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x4000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWriteExecute);
    VirtualMemory vm(pm);
    vm.map(0x81000000U, 0x10000000U, 0x4000U, PagePermissions::user_rw());
    vm.write8(0x81000011U, 0x5AU);
    CHECK(pm.read8(0x10000011U) == 0x5AU);
    CHECK(vm.read8(0x81000011U) == 0x5AU);
    const auto t = vm.translate(0x81000011U, MemoryAccess::Read, MemoryPrivilege::User);
    CHECK(t.physical_address == 0x10000011U);
    CHECK(t.physical_kind == PhysicalMemoryKind::MainRam);
    CHECK(vm.mapping_count() == 4U);
    CHECK(vm.mapped_bytes() == 0x4000U);
}
void user_kernel_permissions_and_execute() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x2000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWriteExecute);
    VirtualMemory vm(pm);
    vm.map(0x80000000U, 0x10000000U, 0x1000U, PagePermissions::kernel_rw());
    bool user_denied = false;
    try { (void)vm.read8(0x80000000U, MemoryPrivilege::User); }
    catch (const MemoryFault& f) { user_denied = f.reason() == MemoryFaultReason::UserAccessDenied; }
    CHECK(user_denied);
    CHECK(vm.read8(0x80000000U, MemoryPrivilege::Kernel) == 0U);
    bool execute_denied = false;
    try { (void)vm.fetch8(0x80000000U); }
    catch (const MemoryFault& f) { execute_denied = f.reason() == MemoryFaultReason::PermissionDenied; }
    CHECK(execute_denied);
}
void read_only_executable_mapping() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x1000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWriteExecute);
    VirtualMemory vm(pm);
    vm.map(0x81000000U, 0x10000000U, 0x1000U, PagePermissions::kernel_rw());
    vm.write8(0x81000000U, 0xE3U);
    vm.protect(0x81000000U, 0x1000U, PagePermissions::user_rx());
    CHECK(vm.fetch8(0x81000000U, MemoryPrivilege::User) == 0xE3U);
    bool write_denied = false;
    try { vm.write8(0x81000000U, 0x22U, MemoryPrivilege::User); }
    catch (const MemoryFault& f) { write_denied = f.reason() == MemoryFaultReason::PermissionDenied; }
    CHECK(write_denied);
}
void unmapped_and_bad_physical_map() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x1000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite);
    VirtualMemory vm(pm);
    bool unmapped = false;
    try { (void)vm.read8(0x90000000U); }
    catch (const MemoryFault& f) { unmapped = f.reason() == MemoryFaultReason::UnmappedAddress && f.address() == 0x90000000U; }
    CHECK(unmapped);
    bool invalid = false;
    try { vm.map(0x80000000U, 0x20000000U, 0x1000U, PagePermissions::kernel_rw()); }
    catch (const std::invalid_argument&) { invalid = true; }
    CHECK(invalid && vm.mapping_count() == 0U);
}
void mapping_alignment_and_overlap() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x20000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite);
    VirtualMemory vm(pm);
    bool align = false;
    try { vm.map(0x80000001U, 0x10000000U, 0x1000U, PagePermissions::kernel_rw()); }
    catch (const std::invalid_argument&) { align = true; }
    CHECK(align);
    vm.map(0x80000000U, 0x10000000U, 0x2000U, PagePermissions::kernel_rw());
    bool overlap = false;
    try { vm.map(0x80001000U, 0x10002000U, 0x1000U, PagePermissions::kernel_rw()); }
    catch (const std::invalid_argument&) { overlap = true; }
    CHECK(overlap && vm.mapping_count() == 2U);
}
void supported_mapping_granularities() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x01100000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite);
    VirtualMemory vm(pm);
    vm.map(0x80000000U, 0x10000000U, 0x10000U, PagePermissions::kernel_rw(), MappingSize::LargePage64KiB);
    vm.map(0x81000000U, 0x10100000U, 0x100000U, PagePermissions::kernel_rw(), MappingSize::Section1MiB);
    CHECK(vm.mapping_count() == 2U && vm.mapped_bytes() == 0x110000U);
    vm.write8(0x8000FFFFU, 0x55U);
    CHECK(pm.read8(0x1000FFFFU) == 0x55U);

    PhysicalMemory vram;
    vram.add_region(0x20000000U, 0x01000000U, PhysicalMemoryKind::VideoRam, PhysicalMemory::ReadWrite);
    VirtualMemory vram_vm(vram);
    vram_vm.map(0x90000000U, 0x20000000U, 0x01000000U, PagePermissions::kernel_rw(), MappingSize::Supersection16MiB);
    vram_vm.write8(0x90FFFFFFU, 0xA5U);
    CHECK(vram.read8(0x20FFFFFFU) == 0xA5U);
}
void protect_and_unmap_require_full_mapping() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x10000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWriteExecute);
    VirtualMemory vm(pm);
    vm.map(0x80000000U, 0x10000000U, 0x10000U, PagePermissions::user_rw(), MappingSize::LargePage64KiB);
    bool partial = false;
    try { vm.unmap(0x80000000U, 0x1000U); }
    catch (const std::invalid_argument&) { partial = true; }
    CHECK(partial && vm.mapping_count() == 1U);
    vm.protect(0x80000000U, 0x10000U, PagePermissions::user_ro());
    bool denied = false;
    try { vm.write8(0x80000000U, 1U, MemoryPrivilege::User); }
    catch (const MemoryFault&) { denied = true; }
    CHECK(denied && vm.read8(0x80000000U, MemoryPrivilege::User) == 0U);
    vm.unmap(0x80000000U, 0x10000U);
    CHECK(vm.mapping_count() == 0U && vm.mapped_bytes() == 0U);
}
void unmap_with_gap_is_atomic() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x3000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite);
    VirtualMemory vm(pm);
    vm.map(0x80000000U, 0x10000000U, 0x1000U, PagePermissions::kernel_rw());
    vm.map(0x80002000U, 0x10002000U, 0x1000U, PagePermissions::kernel_rw());
    bool gap = false;
    try { vm.unmap(0x80000000U, 0x3000U); }
    catch (const std::invalid_argument&) { gap = true; }
    CHECK(gap && vm.mapping_count() == 2U);
}
void protect_cannot_escalate_physical_rights() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x1000U, PhysicalMemoryKind::MainRam, PhysicalMemory::Read);
    VirtualMemory vm(pm);
    vm.map(0x80000000U, 0x10000000U, 0x1000U, PagePermissions{true, false, false, false});
    bool denied = false;
    try { vm.protect(0x80000000U, 0x1000U, PagePermissions::kernel_rw()); }
    catch (const std::invalid_argument&) { denied = true; }
    CHECK(denied && !vm.is_mapped(0x80000000U, MemoryAccess::Write));
}
void access_crosses_adjacent_pages() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x3000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite);
    VirtualMemory vm(pm);
    vm.map(0x80000000U, 0x10000000U, 0x3000U, PagePermissions::user_rw());
    vm.write32(0x80000FFEU, 0x12345678U, MemoryPrivilege::User);
    CHECK(vm.read32(0x80000FFEU, MemoryPrivilege::User) == 0x12345678U);
    CHECK(pm.read8(0x10000FFEU) == 0x78U && pm.read8(0x10001001U) == 0x12U);
}
void cross_page_store_does_not_partially_write_on_fault() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x2000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite);
    VirtualMemory vm(pm);
    vm.map(0x80000000U, 0x10000000U, 0x1000U, PagePermissions::user_rw());
    vm.map(0x80001000U, 0x10001000U, 0x1000U, PagePermissions::user_ro());
    pm.write8(0x10000FFEU, 0x11U);
    pm.write8(0x10000FFFU, 0x22U);
    bool denied = false;
    try { vm.write32(0x80000FFEU, 0xAABBCCDDU, MemoryPrivilege::User); }
    catch (const MemoryFault& f) { denied = f.reason() == MemoryFaultReason::PermissionDenied; }
    CHECK(denied);
    CHECK(pm.read8(0x10000FFEU) == 0x11U && pm.read8(0x10000FFFU) == 0x22U);
}
void virtual_address_overflow_is_reported() {
    PhysicalMemory pm;
    pm.add_region(0x10000000U, 0x1000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWrite);
    VirtualMemory vm(pm);
    vm.map(0xFFFFF000U, 0x10000000U, 0x1000U, PagePermissions::kernel_rw());
    bool wrap = false;
    try { (void)vm.read32(0xFFFFFFFEU); }
    catch (const MemoryFault& f) { wrap = f.reason() == MemoryFaultReason::AddressOverflow; }
    CHECK(wrap);
}
void allocator_coalesces_and_validates() {
    VirtualAddressAllocator allocator(0x81000000U, 0x10000U);
    const auto a = allocator.allocate(0x1000U);
    const auto b = allocator.allocate(0x2000U, 0x2000U);
    CHECK((a & 0xFFFU) == 0U && (b & 0x1FFFU) == 0U);
    allocator.release(a); allocator.release(b);
    CHECK(allocator.free_bytes() == 0x10000U && allocator.allocation_count() == 0U);

    VirtualAddressAllocator fragmented(0x10000000U, 0x8000U);
    const auto x = fragmented.allocate(0x2000U);
    const auto y = fragmented.allocate(0x2000U);
    const auto z = fragmented.allocate(0x2000U);
    fragmented.release(y);
    bool no_fit = false;
    try { (void)fragmented.allocate(0x3000U); }
    catch (const std::bad_alloc&) { no_fit = true; }
    CHECK(no_fit);
    fragmented.release(x); fragmented.release(z);
    CHECK(fragmented.free_bytes() == 0x8000U);
    bool double_free = false;
    try { fragmented.release(x); }
    catch (const std::out_of_range&) { double_free = true; }
    CHECK(double_free);
}
void allocator_rejects_bad_range_and_alignment() {
    bool bad_range = false;
    try { VirtualAddressAllocator bad(0xFFFFF000U, 0x2000U); }
    catch (const std::out_of_range&) { bad_range = true; }
    CHECK(bad_range);
    VirtualAddressAllocator allocator(0x10000000U, 0x4000U);
    bool bad_alignment = false;
    try { (void)allocator.allocate(0x1000U, 0x1800U); }
    catch (const std::invalid_argument&) { bad_alignment = true; }
    CHECK(bad_alignment);
}
void vita_reference_addresses_are_not_fake_allocations() {
    CHECK(vita_physical_layout::VramBase == 0x20000000U);
    CHECK(vita_physical_layout::VramSize == 0x08000000U);
    CHECK(vita_physical_layout::SharedDramBase == 0x40200000U);
}
}

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"physical regions and permissions", physical_regions_and_permissions},
        {"physical overlap and wrap", physical_overlap_and_wrap_rejected},
        {"virtual translation and aliasing", virtual_translation_and_aliases},
        {"user/kernel permissions and execute", user_kernel_permissions_and_execute},
        {"read-only executable mapping", read_only_executable_mapping},
        {"unmapped/invalid physical mapping", unmapped_and_bad_physical_map},
        {"mapping alignment and overlap", mapping_alignment_and_overlap},
        {"4 KiB/64 KiB/1 MiB/16 MiB mappings", supported_mapping_granularities},
        {"protect and full mapping unmap", protect_and_unmap_require_full_mapping},
        {"unmap gap atomicity", unmap_with_gap_is_atomic},
        {"no physical permission escalation", protect_cannot_escalate_physical_rights},
        {"cross-page access", access_crosses_adjacent_pages},
        {"cross-page store atomic validation", cross_page_store_does_not_partially_write_on_fault},
        {"32-bit address overflow", virtual_address_overflow_is_reported},
        {"allocator alignment/coalescing/fragmentation", allocator_coalesces_and_validates},
        {"allocator invalid range/alignment", allocator_rejects_bad_range_and_alignment},
        {"Vita reference physical addresses", vita_reference_addresses_are_not_fake_allocations},
    };
    unsigned passed = 0U;
    for (const auto& [name, test] : tests) {
        try { test(); ++passed; std::cout << "[PASS] " << name << '\n'; }
        catch (const std::exception& error) { std::cerr << "[FAIL] " << name << ": " << error.what() << '\n'; return 1; }
    }
    std::cout << passed << "/" << tests.size() << " tests passed\n";
    return 0;
}
