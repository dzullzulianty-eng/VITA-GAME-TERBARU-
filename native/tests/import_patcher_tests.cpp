#include "vitabru/armv7/import_patcher.hpp"
#include "vitabru/armv7/cpu.hpp"
#include "vitabru/armv7/hle_registry.hpp"

#include <array>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace vitabru::armv7;
namespace {
struct TestFailure : std::runtime_error { using std::runtime_error::runtime_error; };
#define REQUIRE(value) do { if (!(value)) throw TestFailure(std::string("requirement failed: ") + #value + " at line " + std::to_string(__LINE__)); } while (false)

constexpr std::uint32_t kVirtualBase = 0x81000000U;
constexpr std::uint32_t kPhysicalBase = 0x18000000U;
constexpr std::size_t kMemorySize = 0x4000U;
constexpr std::uint32_t kStub = kVirtualBase + 0x100U;
constexpr std::uint32_t kTarget = kVirtualBase + 0x2001U;
constexpr std::uint32_t kLibraryNid = 0x12345678U;
constexpr std::uint32_t kFunctionNid = 0xAABBCCDDU;
constexpr std::uint32_t kVariableNid = 0x10203040U;

struct TestMemory {
    PhysicalMemory physical;
    VirtualMemory virtual_memory;
    TestMemory() : virtual_memory(physical) {
        physical.add_region(kPhysicalBase, kMemorySize, PhysicalMemoryKind::MainRam,
                            PhysicalMemory::ReadWriteExecute, "import patch fixture");
        virtual_memory.map(kVirtualBase, kPhysicalBase, kMemorySize,
                           PagePermissions::user_rx(), MappingSize::SmallPage4KiB);
    }
    void write_physical32(std::uint32_t address, std::uint32_t value) {
        const std::uint32_t physical_address = kPhysicalBase + (address - kVirtualBase);
        for (unsigned i = 0U; i < 4U; ++i) {
            physical.write8(physical_address + i,
                            static_cast<std::uint8_t>((value >> (i * 8U)) & 0xFFU));
        }
    }
    void write_physical16(std::uint32_t address, std::uint16_t value) {
        const std::uint32_t physical_address = kPhysicalBase + (address - kVirtualBase);
        physical.write8(physical_address, static_cast<std::uint8_t>(value & 0xFFU));
        physical.write8(physical_address + 1U, static_cast<std::uint8_t>(value >> 8U));
    }
};

ModuleResolveResult resolved_function(std::uint32_t stub = kStub, std::uint32_t target = kTarget) {
    ModuleResolveResult plan;
    plan.resolved.push_back({kLibraryNid, kFunctionNid, ImportedSymbolKind::Function,
                             stub, target});
    return plan;
}

void test_function_stub_is_patched_and_executes_thumb_target() {
    TestMemory memory;
    memory.write_physical32(kStub, 0xE3A00000U);
    memory.write_physical32(kStub + 4U, 0xE3A01000U);
    memory.write_physical32(kStub + 8U, 0xE1A00000U);
    memory.write_physical16(kVirtualBase + 0x2000U, 0x202AU);

    const ImportPatchResult patched =
        SceImportPatcher::apply(memory.virtual_memory, resolved_function());
    REQUIRE(static_cast<bool>(patched));
    REQUIRE(patched.patched_functions == 1U);
    REQUIRE(memory.virtual_memory.read32(kStub, MemoryPrivilege::Kernel) ==
            (0xE300C000U | ((0x2001U & 0xF000U) << 4U) | (0x2001U & 0x0FFFU)));
    REQUIRE(memory.virtual_memory.read32(kStub + 4U, MemoryPrivilege::Kernel) ==
            (0xE340C000U | ((0x8100U & 0xF000U) << 4U) | (0x8100U & 0x0FFFU)));
    REQUIRE(memory.virtual_memory.read32(kStub + 8U, MemoryPrivilege::Kernel) == 0xE12FFF1CU);
    REQUIRE(!memory.virtual_memory.is_mapped(kStub, MemoryAccess::Write, MemoryPrivilege::Kernel));
    REQUIRE(memory.virtual_memory.is_mapped(kStub, MemoryAccess::Execute, MemoryPrivilege::Kernel));

    Armv7Cpu cpu(memory.virtual_memory);
    cpu.reset(kStub, false);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.pc() == (kTarget & ~1U));
    REQUIRE(cpu.thumb_state());
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 42U);
}

void test_variable_abs32_rel32_prel31_and_abs8_are_applied_atomically() {
    TestMemory memory;
    constexpr std::uint32_t target = kVirtualBase + 0x800U;
    constexpr std::uint32_t abs32_site = kVirtualBase + 0x300U;
    constexpr std::uint32_t rel32_site = kVirtualBase + 0x304U;
    constexpr std::uint32_t prel31_site = kVirtualBase + 0x308U;
    constexpr std::uint32_t abs8_site = kVirtualBase + 0x30CU;
    memory.write_physical32(abs32_site, 0x11111111U);
    memory.write_physical32(rel32_site, 0x22222222U);
    memory.write_physical32(prel31_site, 0x80000000U);
    memory.write_physical32(abs8_site, 0x44444444U);

    ResolvedSymbolImport binding;
    binding.library_nid = kLibraryNid;
    binding.symbol_nid = kVariableNid;
    binding.kind = ImportedSymbolKind::Variable;
    binding.importing_entry_address = kVirtualBase + 0xB20U;
    binding.target_address = target;
    binding.variable_relocations = {
        {abs32_site, 2U, 0x10U},
        {rel32_site, 3U, 0x20U},
        {prel31_site, 42U, 0x30U},
        {abs8_site, 8U, 0x40U},
    };
    ModuleResolveResult plan;
    plan.resolved.push_back(binding);

    const ImportPatchResult result = SceImportPatcher::apply(memory.virtual_memory, plan);
    REQUIRE(static_cast<bool>(result));
    REQUIRE(result.patched_variables == 4U);
    REQUIRE(memory.virtual_memory.read32(abs32_site, MemoryPrivilege::Kernel) == target + 0x10U);
    REQUIRE(memory.virtual_memory.read32(rel32_site, MemoryPrivilege::Kernel) ==
            target + 0x20U - rel32_site);
    REQUIRE(memory.virtual_memory.read32(prel31_site, MemoryPrivilege::Kernel) ==
            (0x80000000U | ((target + 0x30U - prel31_site) & 0x7FFFFFFFU)));
    REQUIRE(memory.virtual_memory.read8(abs8_site, MemoryPrivilege::Kernel) ==
            static_cast<std::uint8_t>((target + 0x40U) & 0xFFU));
    REQUIRE(!memory.virtual_memory.is_mapped(abs32_site, MemoryAccess::Write, MemoryPrivilege::Kernel));
}

void test_unresolved_strong_function_import_fails_without_mutation() {
    TestMemory memory;
    memory.write_physical32(kStub, 0x11111111U);
    ModuleResolveResult plan;
    plan.unresolved.push_back({kLibraryNid, kFunctionNid, ImportedSymbolKind::Function,
                               kStub, false, "SceFixtureLib", 1U, {}});
    const ImportPatchResult result = SceImportPatcher::apply(memory.virtual_memory, plan);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ImportPatchError::UnresolvedStrongImport);
    REQUIRE(memory.virtual_memory.read32(kStub, MemoryPrivilege::Kernel) == 0x11111111U);
    REQUIRE(!memory.virtual_memory.is_mapped(kStub, MemoryAccess::Write, MemoryPrivilege::Kernel));
}

void test_unresolved_weak_function_without_hle_is_left_untouched() {
    TestMemory memory;
    memory.write_physical32(kStub, 0x22222222U);
    ModuleResolveResult plan;
    plan.unresolved.push_back({kLibraryNid, kFunctionNid, ImportedSymbolKind::Function,
                               kStub, true, "SceFixtureLib", 1U, {}});
    const ImportPatchResult result = SceImportPatcher::apply(memory.virtual_memory, plan);
    REQUIRE(static_cast<bool>(result));
    REQUIRE(result.patched_functions == 0U);
    REQUIRE(result.skipped_weak_functions == 1U);
    REQUIRE(memory.virtual_memory.read32(kStub, MemoryPrivilege::Kernel) == 0x22222222U);
}

void test_hle_function_trap_dispatches_and_returns_to_guest_stub() {
    TestMemory memory;
    memory.write_physical32(kStub, 0xAAAAAAAAU);
    memory.write_physical32(kStub + 4U, 0xBBBBBBBBU);
    memory.write_physical32(kStub + 8U, 0xCCCCCCCCU);

    SceHleRegistry registry;
    const auto registered = registry.register_function(
        kLibraryNid, "SceFixtureLib", 2U, kFunctionNid,
        [](const std::array<std::uint32_t, 4U>& args, VirtualMemory&) {
            return static_cast<std::int32_t>(args[0] + args[1]);
        });
    REQUIRE(static_cast<bool>(registered));
    REQUIRE(registered.dispatch_token != 0U);

    ModuleResolveResult plan;
    plan.unresolved.push_back({kLibraryNid, kFunctionNid, ImportedSymbolKind::Function,
                               kStub, false, "SceFixtureLib", 1U, {}});
    const ImportPatchResult patched =
        SceImportPatcher::apply(memory.virtual_memory, plan, {}, &registry);
    REQUIRE(static_cast<bool>(patched));
    REQUIRE(patched.patched_hle_functions == 1U);
    REQUIRE(memory.virtual_memory.read32(kStub, MemoryPrivilege::Kernel) ==
            (0xEF000000U | registered.dispatch_token));
    REQUIRE(memory.virtual_memory.read32(kStub + 4U, MemoryPrivilege::Kernel) == 0xE1A0F00EU);
    REQUIRE(memory.virtual_memory.read32(kStub + 8U, MemoryPrivilege::Kernel) == kFunctionNid);

    Armv7Cpu cpu(memory.virtual_memory);
    cpu.reset(kStub, false);
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User));
    cpu.set_register(0U, 19U);
    cpu.set_register(1U, 23U);
    cpu.set_register(14U, kVirtualBase + 0x180U);
    const StepResult trap = cpu.step();
    REQUIRE(trap.status == StepStatus::ExceptionTaken);
    REQUIRE(trap.exception == CpuException::SupervisorCall);
    REQUIRE(cpu.mode() == CpuMode::Supervisor);

    const HleDispatchResult dispatched = registry.dispatch(cpu, memory.virtual_memory, trap);
    REQUIRE(static_cast<bool>(dispatched));
    REQUIRE(dispatched.return_value == 42);
    REQUIRE(cpu.mode() == CpuMode::User);
    REQUIRE(cpu.pc() == kStub + 4U);
    REQUIRE(cpu.register_value(0U) == 42U);
    REQUIRE(cpu.step().status == StepStatus::Executed); // MOV PC, LR
    REQUIRE(cpu.pc() == kVirtualBase + 0x180U);
}

void test_unresolved_variable_without_hle_is_rejected() {
    TestMemory memory;
    ModuleResolveResult plan;
    plan.unresolved.push_back({kLibraryNid, kVariableNid, ImportedSymbolKind::Variable,
                               kVirtualBase + 0xB20U, true, "SceFixtureLib", 1U,
                               {{kVirtualBase + 0x300U, 2U, 0U}}});
    const ImportPatchResult result = SceImportPatcher::apply(memory.virtual_memory, plan);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ImportPatchError::UnresolvedVariableImport);
}

void test_hle_variable_address_resolves_and_applies_reference() {
    TestMemory memory;
    constexpr std::uint32_t target = kVirtualBase + 0x800U;
    constexpr std::uint32_t site = kVirtualBase + 0x300U;
    memory.write_physical32(site, 0U);

    SceHleRegistry registry;
    REQUIRE(static_cast<bool>(registry.register_variable(
        kLibraryNid, "SceFixtureLib", 2U, kVariableNid, target)));

    ModuleResolveResult plan;
    plan.unresolved.push_back({kLibraryNid, kVariableNid, ImportedSymbolKind::Variable,
                               kVirtualBase + 0xB20U, true, "SceFixtureLib", 1U,
                               {{site, 2U, 0x20U}}});
    const ImportPatchResult result =
        SceImportPatcher::apply(memory.virtual_memory, plan, {}, &registry);
    REQUIRE(static_cast<bool>(result));
    REQUIRE(result.patched_variables == 1U);
    REQUIRE(memory.virtual_memory.read32(site, MemoryPrivilege::Kernel) == target + 0x20U);
}

void test_unmapped_target_fails_before_any_stub_write() {
    TestMemory memory;
    memory.write_physical32(kStub, 0x44444444U);
    const ImportPatchResult result =
        SceImportPatcher::apply(memory.virtual_memory, resolved_function(kStub, kVirtualBase + 0x9000U));
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ImportPatchError::InvalidTargetAddress);
    REQUIRE(memory.virtual_memory.read32(kStub, MemoryPrivilege::Kernel) == 0x44444444U);
    REQUIRE(!memory.virtual_memory.is_mapped(kStub, MemoryAccess::Write, MemoryPrivilege::Kernel));
}

void test_kernel_only_function_target_is_rejected() {
    TestMemory memory;
    memory.write_physical32(kStub, 0x55555555U);
    memory.virtual_memory.protect(kVirtualBase + 0x2000U, 0x1000U,
                                   PagePermissions::kernel_rx());
    const ImportPatchResult result =
        SceImportPatcher::apply(memory.virtual_memory, resolved_function());
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ImportPatchError::InvalidTargetAddress);
    REQUIRE(memory.virtual_memory.read32(kStub, MemoryPrivilege::Kernel) == 0x55555555U);
    REQUIRE(!memory.virtual_memory.is_mapped(kStub, MemoryAccess::Write, MemoryPrivilege::Kernel));
}

void test_kernel_only_import_stub_is_rejected() {
    TestMemory memory;
    memory.write_physical32(kStub, 0x66666666U);
    memory.virtual_memory.protect(kVirtualBase, 0x1000U,
                                  PagePermissions::kernel_rx());
    const ImportPatchResult result =
        SceImportPatcher::apply(memory.virtual_memory, resolved_function());
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ImportPatchError::MemoryAccessFailure);
    REQUIRE(memory.virtual_memory.read32(kStub, MemoryPrivilege::Kernel) == 0x66666666U);
}

void test_duplicate_or_overlapping_stub_ranges_are_rejected() {
    TestMemory memory;
    ModuleResolveResult plan = resolved_function();
    plan.resolved.push_back({kLibraryNid, kFunctionNid + 1U, ImportedSymbolKind::Function,
                             kStub + 4U, kVirtualBase + 0x304U});
    const ImportPatchResult result = SceImportPatcher::apply(memory.virtual_memory, plan);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ImportPatchError::OverlappingPatches);
}

void test_misaligned_stub_is_rejected() {
    TestMemory memory;
    const ImportPatchResult result =
        SceImportPatcher::apply(memory.virtual_memory, resolved_function(kStub + 2U, kVirtualBase + 0x300U));
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ImportPatchError::InvalidStubAddress);
}

void test_write_enable_failure_restores_earlier_page_permissions() {
    constexpr std::uint32_t second_physical = kPhysicalBase + 0x10000U;
    PhysicalMemory physical;
    VirtualMemory memory(physical);
    physical.add_region(kPhysicalBase, 0x1000U, PhysicalMemoryKind::MainRam,
                        PhysicalMemory::ReadWriteExecute, "writable first page");
    physical.add_region(second_physical, 0x1000U, PhysicalMemoryKind::MainRam,
                        PhysicalMemory::ReadExecute, "read-only code page");
    memory.map(kVirtualBase, kPhysicalBase, 0x1000U,
               PagePermissions::user_rx(), MappingSize::SmallPage4KiB);
    memory.map(kVirtualBase + 0x1000U, second_physical, 0x1000U,
               PagePermissions::user_rx(), MappingSize::SmallPage4KiB);
    const std::uint32_t site = kVirtualBase + 0xFF8U;
    for (unsigned i = 0U; i < 2U; ++i) {
        const std::uint32_t address = site + i * 4U;
        const std::uint32_t paddr = kPhysicalBase + (address - kVirtualBase);
        for (unsigned byte = 0U; byte < 4U; ++byte)
            physical.write8(paddr + byte, static_cast<std::uint8_t>(0xA0U + i + byte));
    }

    const ImportPatchResult result =
        SceImportPatcher::apply(memory, resolved_function(site, kVirtualBase + 0x300U));
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ImportPatchError::TemporaryWriteEnableFailed);
    REQUIRE(!memory.is_mapped(kVirtualBase + 0xFF8U, MemoryAccess::Write, MemoryPrivilege::Kernel));
    REQUIRE(!memory.is_mapped(kVirtualBase + 0x1000U, MemoryAccess::Write, MemoryPrivilege::Kernel));
    REQUIRE(memory.is_mapped(kVirtualBase + 0xFF8U, MemoryAccess::Execute, MemoryPrivilege::Kernel));
    REQUIRE(memory.is_mapped(kVirtualBase + 0x1000U, MemoryAccess::Execute, MemoryPrivilege::Kernel));
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"patched ARM stub executes Thumb target", test_function_stub_is_patched_and_executes_thumb_target},
        {"variable ABS32/REL32/PREL31/ABS8", test_variable_abs32_rel32_prel31_and_abs8_are_applied_atomically},
        {"unresolved strong function", test_unresolved_strong_function_import_fails_without_mutation},
        {"unresolved weak function", test_unresolved_weak_function_without_hle_is_left_untouched},
        {"registered HLE SVC dispatch", test_hle_function_trap_dispatches_and_returns_to_guest_stub},
        {"unresolved variable import", test_unresolved_variable_without_hle_is_rejected},
        {"HLE variable provider", test_hle_variable_address_resolves_and_applies_reference},
        {"unmapped target", test_unmapped_target_fails_before_any_stub_write},
        {"kernel-only target rejected", test_kernel_only_function_target_is_rejected},
        {"kernel-only stub rejected", test_kernel_only_import_stub_is_rejected},
        {"overlapping import writes", test_duplicate_or_overlapping_stub_ranges_are_rejected},
        {"misaligned stub", test_misaligned_stub_is_rejected},
        {"write-enable rollback", test_write_enable_failure_restores_earlier_page_permissions},
    };
    unsigned passed = 0U;
    for (const auto& [name, test] : tests) {
        try {
            test();
            ++passed;
            std::cout << "[PASS] " << name << '\n';
        } catch (const std::exception& error) {
            std::cerr << "[FAIL] " << name << ": " << error.what() << '\n';
            return 1;
        }
    }
    std::cout << passed << "/" << tests.size() << " tests passed\n";
    return 0;
}
