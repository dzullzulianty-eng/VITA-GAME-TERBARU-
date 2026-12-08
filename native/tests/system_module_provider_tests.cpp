#include "vitabru/armv7/system_module_provider.hpp"
#include "vitabru/armv7/import_patcher.hpp"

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

constexpr std::uint32_t kVa = 0x82000000U;
constexpr std::uint32_t kPa = 0x52000000U;
constexpr std::uint32_t kSize = 0x2000U;
constexpr std::uint32_t kSvc = kVa + 0x100U;
constexpr std::uint32_t kStack = kVa + 0x1000U;

struct Fixture {
    PhysicalMemory physical;
    VirtualMemory memory;
    Fixture() : memory(physical) {
        physical.add_region(kPa, kSize, PhysicalMemoryKind::MainRam,
                            PhysicalMemory::ReadWriteExecute, "system-provider fixture");
        memory.map(kVa, kPa, kSize, PagePermissions{true, true, true, true});
    }
    void write32(std::uint32_t address, std::uint32_t value) {
        memory.write32(address, value, MemoryPrivilege::Kernel);
    }
};

SceModuleImage valid_module() {
    SceModuleImage image;
    image.info.name = "SceLibKernel";
    image.info.module_nid = 0xF9C9C52FU;
    SceLibraryExport library;
    library.name = "SceLibKernel";
    library.library_nid = 0xCAE9ACE6U;
    library.version = 1U;
    library.functions.push_back({0x0FB972F9U, kVa + 0x200U});
    image.exports.push_back(std::move(library));
    return image;
}

void test_catalog_binds_only_to_actual_loaded_export() {
    Fixture fixture;
    SceHleRegistry registry;
    const auto module = valid_module();
    const auto installed = SceSystemModuleProvider::install_verified_handlers(
        "3.60", module, fixture.memory, registry);
    REQUIRE(static_cast<bool>(installed));
    REQUIRE(installed.registered_functions == 1U);
    REQUIRE(registry.function_count() == 1U);
    const auto token = registry.find_function_token(
        0xCAE9ACE6U, "SceLibKernel", 1U, 0x0FB972F9U);
    REQUIRE(token.has_value());

    // Exercise the catalog-provided handler through an actual guest ARM SVC.
    fixture.write32(kSvc, 0xEF000000U | *token);
    Armv7Cpu cpu(fixture.memory);
    cpu.reset(kSvc, false);
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User));
    cpu.set_register(13U, kStack);
    const auto cpu_step = cpu.step();
    REQUIRE(cpu_step.status == StepStatus::ExceptionTaken);
    const auto dispatched = registry.dispatch(cpu, fixture.memory, cpu_step, 0x1234U, 0x55U);
    REQUIRE(static_cast<bool>(dispatched));
    REQUIRE(cpu.register_value(0U) == 0x1234U);
}

void test_unknown_firmware_and_wrong_module_are_rejected() {
    Fixture fixture;
    SceHleRegistry registry;
    const auto module = valid_module();
    const auto unknown = SceSystemModuleProvider::install_verified_handlers(
        "3.65", module, fixture.memory, registry);
    REQUIRE(unknown.error == SceSystemProviderError::UnsupportedFirmware);
    REQUIRE(registry.function_count() == 0U);

    auto wrong = module;
    wrong.info.module_nid ^= 1U;
    const auto mismatch = SceSystemModuleProvider::install_verified_handlers(
        "3.60", wrong, fixture.memory, registry);
    REQUIRE(mismatch.error == SceSystemProviderError::ModuleIdentityMismatch);
    REQUIRE(registry.function_count() == 0U);
}

void test_missing_export_is_not_fabricated() {
    Fixture fixture;
    SceHleRegistry registry;
    auto module = valid_module();
    module.exports.front().functions.clear();
    const auto result = SceSystemModuleProvider::install_verified_handlers(
        "3.60", module, fixture.memory, registry);
    REQUIRE(result.error == SceSystemProviderError::MissingFunctionExport);
    REQUIRE(registry.function_count() == 0U);
}


void test_verified_hle_overrides_resolved_guest_export_stub() {
    Fixture fixture;
    SceHleRegistry registry;
    const auto installed = SceSystemModuleProvider::install_verified_handlers(
        "3.60", valid_module(), fixture.memory, registry);
    REQUIRE(static_cast<bool>(installed));

    constexpr std::uint32_t stub = kVa + 0x400U;
    fixture.write32(stub, 0xE1A00000U);
    fixture.write32(stub + 4U, 0xE1A00000U);
    fixture.write32(stub + 8U, 0xE1A00000U);

    ModuleResolveResult plan;
    ResolvedSymbolImport resolved;
    resolved.library_nid = 0xCAE9ACE6U;
    resolved.symbol_nid = 0x0FB972F9U;
    resolved.kind = ImportedSymbolKind::Function;
    resolved.importing_entry_address = stub;
    resolved.target_address = kVa + 0x200U; // Actual export from the parsed system module.
    resolved.library_name = "SceLibKernel";
    resolved.library_version = 1U;
    plan.resolved.push_back(resolved);

    const auto patched = SceImportPatcher::apply(fixture.memory, plan, {}, &registry);
    REQUIRE(static_cast<bool>(patched));
    REQUIRE(patched.patched_hle_functions == 1U);
    REQUIRE(patched.patched_functions == 0U);
    const auto token = registry.find_function_token(
        0xCAE9ACE6U, "SceLibKernel", 1U, 0x0FB972F9U);
    REQUIRE(token.has_value());
    REQUIRE(fixture.memory.read32(stub, MemoryPrivilege::User) == (0xEF000000U | *token));
}

void test_hle_receives_thread_context_and_stack_arguments() {
    Fixture fixture;
    SceHleRegistry registry;
    const auto registered = registry.register_context_function(
        0x11112222U, "SceAbiFixture", 1U, 0x33334444U,
        [](HleCallContext& context) {
            const auto stack_arg = context.argument_word(4U);
            if (!stack_arg.has_value()) throw std::runtime_error("Missing stack argument");
            return static_cast<std::int32_t>(context.thread_id + *stack_arg);
        });
    REQUIRE(static_cast<bool>(registered));
    fixture.write32(kSvc, 0xEF000000U | registered.dispatch_token);
    fixture.write32(kStack, 0x1234U);

    Armv7Cpu cpu(fixture.memory);
    cpu.reset(kSvc, false);
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User));
    cpu.set_register(13U, kStack);
    const StepResult step = cpu.step();
    REQUIRE(step.status == StepStatus::ExceptionTaken);
    REQUIRE(step.exception == CpuException::SupervisorCall);
    const auto dispatched = registry.dispatch(cpu, fixture.memory, step, 0x40U, 0x20U);
    REQUIRE(static_cast<bool>(dispatched));
    REQUIRE(cpu.mode() == CpuMode::User);
    REQUIRE(cpu.register_value(0U) == 0x1274U);
}


void test_explicit_64bit_return_uses_r0_r1() {
    Fixture fixture;
    SceHleRegistry registry;
    const auto registered = registry.register_context_function(
        0x11112222U, "SceAbiFixture", 1U, 0x33335555U,
        [](HleCallContext& context) {
            context.set_return_u64(0x1122334455667788ULL);
            return 0;
        });
    REQUIRE(static_cast<bool>(registered));
    fixture.write32(kSvc, 0xEF000000U | registered.dispatch_token);
    Armv7Cpu cpu(fixture.memory);
    cpu.reset(kSvc, false);
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User));
    cpu.set_register(13U, kStack);
    const StepResult step = cpu.step();
    const auto dispatched = registry.dispatch(cpu, fixture.memory, step, 4U, 2U);
    REQUIRE(static_cast<bool>(dispatched));
    REQUIRE(cpu.register_value(0U) == 0x55667788U);
    REQUIRE(cpu.register_value(1U) == 0x11223344U);
}

void test_user_stack_sp_is_read_from_banked_registers_after_svc() {
    Fixture fixture;
    Armv7Cpu cpu(fixture.memory);
    cpu.reset(kSvc, false);
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User));
    cpu.set_register(13U, kStack);
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::Supervisor));
    REQUIRE(cpu.user_register_value(13U) == kStack);
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"catalog binds actual export", test_catalog_binds_only_to_actual_loaded_export},
        {"firmware and module identity gate", test_unknown_firmware_and_wrong_module_are_rejected},
        {"missing export fails closed", test_missing_export_is_not_fabricated},
        {"verified HLE overrides resolved guest export", test_verified_hle_overrides_resolved_guest_export_stub},
        {"AAPCS context and stack argument", test_hle_receives_thread_context_and_stack_arguments},
        {"AAPCS 64-bit return registers", test_explicit_64bit_return_uses_r0_r1},
        {"banked user stack pointer", test_user_stack_sp_is_read_from_banked_registers_after_svc}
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
