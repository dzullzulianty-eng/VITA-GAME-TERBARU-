#include "vitabru/armv7/module_linker.hpp"

#include <algorithm>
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

constexpr std::uint32_t kVirtualBase = 0x82000000U;
constexpr std::uint32_t kPhysicalBase = 0x54000000U;
constexpr std::size_t kMemorySize = 0x4000U;
constexpr std::uint32_t kModuleInfoProvider = kVirtualBase + 0x100U;
constexpr std::uint32_t kModuleInfoImporter = kVirtualBase + 0x900U;
constexpr std::uint32_t kLibraryNid = 0x12345678U;
constexpr std::uint32_t kFunctionNid = 0xAABBCCDDU;
constexpr std::uint32_t kVariableNid = 0x10203040U;
constexpr std::uint32_t kFunctionTarget = kVirtualBase + 0x700U;
constexpr std::uint32_t kVariableTarget = kVirtualBase + 0x800U;
constexpr std::uint32_t kFunctionStub = kVirtualBase + 0xB00U;
constexpr std::uint32_t kVariableSlot = kVirtualBase + 0xB20U;

struct TestMemory {
    PhysicalMemory physical;
    VirtualMemory virtual_memory;
    LoadedSegmentInfo segment{};

    TestMemory() : virtual_memory(physical) {
        physical.add_region(kPhysicalBase, kMemorySize, PhysicalMemoryKind::MainRam,
                            PhysicalMemory::ReadWriteExecute, "module linker fixture");
        virtual_memory.map(kVirtualBase, kPhysicalBase, kMemorySize,
                            PagePermissions::user_rw());
        segment = {
            kVirtualBase, kPhysicalBase, static_cast<std::uint32_t>(kMemorySize),
            kVirtualBase, static_cast<std::uint32_t>(kMemorySize),
            static_cast<std::uint32_t>(kMemorySize), 6U, 0U
        };
    }
};

void write16(TestMemory& memory, std::uint32_t address, std::uint16_t value) {
    memory.virtual_memory.write16(address, value, MemoryPrivilege::Kernel);
}
void write32(TestMemory& memory, std::uint32_t address, std::uint32_t value) {
    memory.virtual_memory.write32(address, value, MemoryPrivilege::Kernel);
}
void write_string(TestMemory& memory, std::uint32_t address, const std::string& value) {
    for (std::size_t i = 0U; i < value.size(); ++i) {
        memory.virtual_memory.write8(address + static_cast<std::uint32_t>(i),
                                     static_cast<std::uint8_t>(value[i]),
                                     MemoryPrivilege::Kernel);
    }
    memory.virtual_memory.write8(address + static_cast<std::uint32_t>(value.size()),
                                 0U, MemoryPrivilege::Kernel);
}
void clear_range(TestMemory& memory, std::uint32_t address, std::size_t size) {
    for (std::size_t i = 0U; i < size; ++i) {
        memory.virtual_memory.write8(address + static_cast<std::uint32_t>(i),
                                     0U, MemoryPrivilege::Kernel);
    }
}
std::uint32_t encoded_offset(std::uint32_t offset, std::uint8_t segment = 0U) {
    return (static_cast<std::uint32_t>(segment) << 30U) | offset;
}

void write_module_info(TestMemory& memory, std::uint32_t address,
                       const char* name, std::uint32_t export_top,
                       std::uint32_t export_end, std::uint32_t import_top,
                       std::uint32_t import_end) {
    clear_range(memory, address, 0x5CU);
    write16(memory, address, 0U);
    write16(memory, address + 2U, 0x0101U);
    const std::string module_name{name};
    write_string(memory, address + 4U, module_name);
    memory.virtual_memory.write8(address + 0x1FU, 6U, MemoryPrivilege::Kernel);
    write32(memory, address + 0x24U, export_top);
    write32(memory, address + 0x28U, export_end);
    write32(memory, address + 0x2CU, import_top);
    write32(memory, address + 0x30U, import_end);
    write32(memory, address + 0x34U, 0x55667788U);
    write32(memory, address + 0x44U, 0U); // library module has no module_start
    write32(memory, address + 0x48U, 0U);
}

void write_export(TestMemory& memory, std::uint32_t address,
                  std::uint32_t flags = 0x0001U) {
    clear_range(memory, address, 0x20U);
    write16(memory, address, 0x20U);
    write16(memory, address + 2U, 1U);
    write16(memory, address + 4U, static_cast<std::uint16_t>(flags));
    write16(memory, address + 6U, 1U);
    write16(memory, address + 8U, 1U);
    write16(memory, address + 10U, 0U);
    write32(memory, address + 12U, 0U);
    write32(memory, address + 16U, kLibraryNid);
    write32(memory, address + 20U, kVirtualBase + 0x380U);
    write32(memory, address + 24U, kVirtualBase + 0x400U);
    write32(memory, address + 28U, kVirtualBase + 0x408U);
    write_string(memory, kVirtualBase + 0x380U, "SceFixtureLib");
    write32(memory, kVirtualBase + 0x400U, kFunctionNid);
    write32(memory, kVirtualBase + 0x404U, kVariableNid);
    write32(memory, kVirtualBase + 0x408U, kFunctionTarget);
    write32(memory, kVirtualBase + 0x40CU, kVariableTarget);
}

void write_legacy_import(TestMemory& memory, std::uint32_t address,
                         std::uint16_t flags = 0U) {
    clear_range(memory, address, 0x34U);
    write16(memory, address, 0x34U);
    write16(memory, address + 2U, 1U);
    write16(memory, address + 4U, flags);
    write16(memory, address + 6U, 1U);
    write16(memory, address + 8U, 1U);
    write16(memory, address + 10U, 0U);
    write32(memory, address + 12U, 0U);
    write32(memory, address + 16U, kLibraryNid);
    write32(memory, address + 20U, kVirtualBase + 0x390U);
    write32(memory, address + 24U, 0U);
    write32(memory, address + 28U, kVirtualBase + 0x440U);
    write32(memory, address + 32U, kVirtualBase + 0x448U);
    write32(memory, address + 36U, kVirtualBase + 0x450U);
    write32(memory, address + 40U, kVirtualBase + 0x458U);
    write32(memory, address + 44U, 0U);
    write32(memory, address + 48U, 0U);
    write_string(memory, kVirtualBase + 0x390U, "SceFixtureLib");
    write32(memory, kVirtualBase + 0x440U, kFunctionNid);
    write32(memory, kVirtualBase + 0x448U, kFunctionStub);
    write32(memory, kVirtualBase + 0x450U, kVariableNid);
    write32(memory, kVirtualBase + 0x458U, kVariableSlot);
    write32(memory, kVariableSlot, 4U << 4U); // Empty but valid variable-reference block.
}

void write_compact_import(TestMemory& memory, std::uint32_t address) {
    clear_range(memory, address, 0x24U);
    write16(memory, address, 0x24U);
    write16(memory, address + 2U, 1U);
    write16(memory, address + 4U, 0U);
    write16(memory, address + 6U, 1U);
    write32(memory, address + 8U, 0U);
    write32(memory, address + 12U, kLibraryNid);
    write32(memory, address + 16U, kVirtualBase + 0x390U);
    write32(memory, address + 20U, kVirtualBase + 0x440U);
    write32(memory, address + 24U, kVirtualBase + 0x448U);
    write32(memory, address + 28U, 0U);
    write32(memory, address + 32U, 0U);
    write_string(memory, kVirtualBase + 0x390U, "SceFixtureLib");
    write32(memory, kVirtualBase + 0x440U, kFunctionNid);
    write32(memory, kVirtualBase + 0x448U, kFunctionStub);
}

SceModuleImage parse_provider(TestMemory& memory) {
    write_module_info(memory, kModuleInfoProvider, "Provider",
                      encoded_offset(0x200U), encoded_offset(0x220U), 0U, 0U);
    write_export(memory, kVirtualBase + 0x200U);
    const std::array<LoadedSegmentInfo, 1U> segments{memory.segment};
    const auto result = SceModuleLinker::parse(memory.virtual_memory, kModuleInfoProvider, segments);
    REQUIRE(static_cast<bool>(result));
    return result.image;
}
SceModuleImage parse_importer(TestMemory& memory, bool weak = false) {
    write_module_info(memory, kModuleInfoImporter, "Importer", 0U, 0U,
                      encoded_offset(0x300U), encoded_offset(0x334U));
    write_legacy_import(memory, kVirtualBase + 0x300U, weak ? 0x0008U : 0U);
    const std::array<LoadedSegmentInfo, 1U> segments{memory.segment};
    const auto result = SceModuleLinker::parse(memory.virtual_memory, kModuleInfoImporter, segments);
    REQUIRE(static_cast<bool>(result));
    return result.image;
}

void test_parse_module_info_and_legacy_tables() {
    TestMemory memory;
    const SceModuleImage provider = parse_provider(memory);
    REQUIRE(provider.info.name == "Provider");
    REQUIRE(provider.info.type == 6U);
    REQUIRE(provider.info.module_nid == 0x55667788U);
    REQUIRE(provider.exports.size() == 1U);
    REQUIRE(provider.exports[0].library_nid == kLibraryNid);
    REQUIRE(provider.exports[0].name == "SceFixtureLib");
    REQUIRE(provider.exports[0].functions.size() == 1U);
    REQUIRE(provider.exports[0].variables.size() == 1U);
    REQUIRE(provider.exports[0].functions[0].nid == kFunctionNid);
    REQUIRE(provider.exports[0].functions[0].address == kFunctionTarget);
    REQUIRE(provider.exports[0].variables[0].address == kVariableTarget);

    const SceModuleImage importer = parse_importer(memory);
    REQUIRE(importer.imports.size() == 1U);
    REQUIRE(importer.imports[0].record_size == 0x34U);
    REQUIRE(importer.imports[0].functions.size() == 1U);
    REQUIRE(importer.imports[0].variables.size() == 1U);
    REQUIRE(importer.imports[0].functions[0].entry_address == kFunctionStub);
    REQUIRE(importer.imports[0].variables[0].entry_address == kVariableSlot);
    REQUIRE(importer.imports[0].variables[0].variable_relocations.empty());
}

void test_nid_resolver_creates_function_and_variable_link_plan() {
    TestMemory memory;
    const SceModuleImage provider = parse_provider(memory);
    const SceModuleImage importer = parse_importer(memory);
    const std::array<SceModuleImage, 1U> providers{provider};
    const ModuleResolveResult linked = SceModuleLinker::resolve_imports(importer, providers);
    REQUIRE(linked.error == ModuleLinkError::None);
    REQUIRE(linked.complete());
    REQUIRE(linked.resolved.size() == 2U);
    REQUIRE(linked.unresolved.empty());
    REQUIRE(linked.resolved[0].importing_entry_address == kFunctionStub);
    REQUIRE(linked.resolved[0].target_address == kFunctionTarget);
    REQUIRE(linked.resolved[0].kind == ImportedSymbolKind::Function);
    REQUIRE(linked.resolved[1].importing_entry_address == kVariableSlot);
    REQUIRE(linked.resolved[1].target_address == kVariableTarget);
    REQUIRE(linked.resolved[1].kind == ImportedSymbolKind::Variable);
}

void test_missing_strong_imports_are_reported_not_fabricated() {
    TestMemory memory;
    const SceModuleImage importer = parse_importer(memory);
    const ModuleResolveResult linked =
        SceModuleLinker::resolve_imports(importer, std::span<const SceModuleImage>{});
    REQUIRE(linked.error == ModuleLinkError::None);
    REQUIRE(!linked.complete());
    REQUIRE(linked.resolved.empty());
    REQUIRE(linked.unresolved.size() == 2U);
    REQUIRE(linked.unresolved[0].symbol_nid == kFunctionNid);
}

void test_missing_weak_imports_do_not_block_link_plan() {
    TestMemory memory;
    SceModuleImage importer = parse_importer(memory, true);
    // This fixture focuses on weak functions. Weak variable references still
    // need resolution because their relocation records contain address values.
    importer.imports[0].variables.clear();
    const ModuleResolveResult linked =
        SceModuleLinker::resolve_imports(importer, std::span<const SceModuleImage>{});
    REQUIRE(linked.error == ModuleLinkError::None);
    REQUIRE(linked.complete());
    REQUIRE(linked.unresolved.size() == 1U);
    REQUIRE(linked.unresolved[0].weak);
    REQUIRE(linked.unresolved[0].kind == ImportedSymbolKind::Function);
}

void test_parse_compact_import_record() {
    TestMemory memory;
    write_module_info(memory, kModuleInfoImporter, "Compact", 0U, 0U,
                      encoded_offset(0x300U), encoded_offset(0x324U));
    write_compact_import(memory, kVirtualBase + 0x300U);
    const std::array<LoadedSegmentInfo, 1U> segments{memory.segment};
    const auto result = SceModuleLinker::parse(memory.virtual_memory, kModuleInfoImporter, segments);
    REQUIRE(static_cast<bool>(result));
    REQUIRE(result.image.imports.size() == 1U);
    REQUIRE(result.image.imports[0].record_size == 0x24U);
    REQUIRE(result.image.imports[0].functions.size() == 1U);
    REQUIRE(result.image.imports[0].variables.empty());
}

void test_malformed_import_table_rejected() {
    TestMemory memory;
    write_module_info(memory, kModuleInfoImporter, "Mixed", 0U, 0U,
                      encoded_offset(0x300U), encoded_offset(0x358U));
    write_legacy_import(memory, kVirtualBase + 0x300U);
    write_compact_import(memory, kVirtualBase + 0x334U);
    const std::array<LoadedSegmentInfo, 1U> segments{memory.segment};
    const auto result = SceModuleLinker::parse(memory.virtual_memory, kModuleInfoImporter, segments);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ModuleLinkError::UnsupportedImportRecord);
}

void test_invalid_module_info_pointer_fails_closed() {
    TestMemory memory;
    const std::array<LoadedSegmentInfo, 1U> segments{memory.segment};
    const auto result = SceModuleLinker::parse(memory.virtual_memory,
                                               kVirtualBase + 0x3FF0U, segments);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ModuleLinkError::InvalidModuleInfo);
}

void test_export_record_rejects_unknown_payloads() {
    TestMemory memory;
    write_module_info(memory, kModuleInfoProvider, "BadExport",
                      encoded_offset(0x200U), encoded_offset(0x220U), 0U, 0U);
    write_export(memory, kVirtualBase + 0x200U);
    write16(memory, kVirtualBase + 0x20AU, 1U);
    const std::array<LoadedSegmentInfo, 1U> segments{memory.segment};
    const auto result = SceModuleLinker::parse(memory.virtual_memory, kModuleInfoProvider, segments);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ModuleLinkError::UnsupportedExportRecord);
}

void test_import_version_and_flags_are_preserved() {
    TestMemory memory;
    const SceModuleImage importer = parse_importer(memory, true);
    REQUIRE(importer.imports.size() == 1U);
    REQUIRE(importer.imports[0].version == 1U);
    REQUIRE(importer.imports[0].flags == 0x0008U);
}

void test_resolver_requires_exact_library_name() {
    TestMemory memory;
    SceModuleImage provider = parse_provider(memory);
    provider.exports[0].name = "DifferentLibraryName";
    const SceModuleImage importer = parse_importer(memory);
    const std::array<SceModuleImage, 1U> providers{provider};
    const ModuleResolveResult linked = SceModuleLinker::resolve_imports(importer, providers);
    REQUIRE(linked.error == ModuleLinkError::None);
    REQUIRE(linked.resolved.empty());
    REQUIRE(linked.unresolved.size() == 2U);
}

void test_resolver_rejects_provider_below_import_minimum_version() {
    TestMemory memory;
    SceModuleImage provider = parse_provider(memory);
    provider.exports[0].version = 0U;
    const SceModuleImage importer = parse_importer(memory);
    const std::array<SceModuleImage, 1U> providers{provider};
    const ModuleResolveResult linked = SceModuleLinker::resolve_imports(importer, providers);
    REQUIRE(linked.error == ModuleLinkError::None);
    REQUIRE(linked.resolved.empty());
    REQUIRE(linked.unresolved.size() == 2U);
}

void test_resolver_selects_highest_compatible_provider_version() {
    TestMemory memory;
    SceModuleImage older = parse_provider(memory);
    SceModuleImage newer = older;
    older.exports[0].version = 1U;
    newer.exports[0].version = 2U;
    newer.exports[0].functions[0].address += 0x100U;
    SceModuleImage importer = parse_importer(memory);
    importer.imports[0].version = 2U;
    const std::array<SceModuleImage, 2U> providers{older, newer};
    const ModuleResolveResult linked = SceModuleLinker::resolve_imports(importer, providers);
    REQUIRE(linked.error == ModuleLinkError::None);
    REQUIRE(linked.resolved.size() == 2U);
    REQUIRE(linked.resolved[0].target_address == newer.exports[0].functions[0].address);
}

void test_variable_reference_parses_format1_and_format2_records() {
    TestMemory memory;
    const SceModuleImage importer_base = parse_importer(memory);
    (void)importer_base;

    // Header size includes the 4-byte header; records follow it.
    write32(memory, kVariableSlot, 24U << 4U);
    const std::uint32_t format1 = 1U | (0U << 4U) | (2U << 8U) | (0x1234U << 16U);
    write32(memory, kVariableSlot + 4U, format1);
    write32(memory, kVariableSlot + 8U, 0x0C00U);
    const std::uint32_t format2 = 2U | (0U << 4U) | (3U << 8U);
    write32(memory, kVariableSlot + 12U, format2);
    write32(memory, kVariableSlot + 16U, 0x0C04U);
    write32(memory, kVariableSlot + 20U, 0x89ABCDEFU);

    const std::array<LoadedSegmentInfo, 1U> segments{memory.segment};
    const auto result = SceModuleLinker::parse(
        memory.virtual_memory, kModuleInfoImporter, segments);
    REQUIRE(static_cast<bool>(result));
    REQUIRE(result.image.imports.size() == 1U);
    REQUIRE(result.image.imports[0].variables.size() == 1U);
    const auto& refs = result.image.imports[0].variables[0].variable_relocations;
    REQUIRE(refs.size() == 2U);
    REQUIRE(refs[0].patch_address == kVirtualBase + 0x0C00U);
    REQUIRE(refs[0].code == 2U);
    REQUIRE(refs[0].addend == 0x1234U);
    REQUIRE(refs[1].patch_address == kVirtualBase + 0x0C04U);
    REQUIRE(refs[1].code == 3U);
    REQUIRE(refs[1].addend == 0x89ABCDEFU);

    const ModuleResolveResult plan =
        SceModuleLinker::resolve_imports(result.image, std::span<const SceModuleImage>{});
    REQUIRE(plan.unresolved.size() == 2U);
    const auto variable = std::find_if(plan.unresolved.begin(), plan.unresolved.end(),
        [](const UnresolvedSymbolImport& item) { return item.kind == ImportedSymbolKind::Variable; });
    REQUIRE(variable != plan.unresolved.end());
    REQUIRE(variable->variable_relocations.size() == 2U);
    REQUIRE(!plan.complete());
}

void test_variable_reference_reserved_bits_and_unknown_formats_fail_closed() {
    TestMemory memory;
    (void)parse_importer(memory);
    write32(memory, kVariableSlot, (4U << 4U) | 1U);
    const std::array<LoadedSegmentInfo, 1U> segments{memory.segment};
    auto result = SceModuleLinker::parse(
        memory.virtual_memory, kModuleInfoImporter, segments);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ModuleLinkError::InvalidVariableRelocation);

    write32(memory, kVariableSlot, 8U << 4U);
    write32(memory, kVariableSlot + 4U, 3U); // format 3 is not a variable-ref format
    write32(memory, kVariableSlot + 8U, 0U);
    result = SceModuleLinker::parse(
        memory.virtual_memory, kModuleInfoImporter, segments);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ModuleLinkError::UnsupportedVariableRelocation);
}

void test_variable_reference_patch_bounds_are_validated() {
    TestMemory memory;
    (void)parse_importer(memory);
    write32(memory, kVariableSlot, 12U << 4U);
    const std::uint32_t format1 = 1U | (0U << 4U) | (2U << 8U);
    write32(memory, kVariableSlot + 4U, format1);
    write32(memory, kVariableSlot + 8U, 0x3FFDU);
    const std::array<LoadedSegmentInfo, 1U> segments{memory.segment};
    const auto result = SceModuleLinker::parse(
        memory.virtual_memory, kModuleInfoImporter, segments);
    REQUIRE(!static_cast<bool>(result));
    REQUIRE(result.error == ModuleLinkError::InvalidVariableRelocation);
}

void test_duplicate_provider_library_is_rejected() {
    TestMemory memory;
    const SceModuleImage provider = parse_provider(memory);
    const std::array<SceModuleImage, 2U> providers{provider, provider};
    const SceModuleImage importer = parse_importer(memory);
    const ModuleResolveResult linked = SceModuleLinker::resolve_imports(importer, providers);
    REQUIRE(linked.error == ModuleLinkError::InvalidLibraryRecord);
}

} // namespace

int main() {
    const std::vector<std::pair<const char*, void(*)()>> tests{
        {"module info and legacy tables", test_parse_module_info_and_legacy_tables},
        {"NID resolver function and variable plan", test_nid_resolver_creates_function_and_variable_link_plan},
        {"missing strong imports", test_missing_strong_imports_are_reported_not_fabricated},
        {"missing weak imports", test_missing_weak_imports_do_not_block_link_plan},
        {"compact 0x24 import records", test_parse_compact_import_record},
        {"mixed import record sizes", test_malformed_import_table_rejected},
        {"invalid module info pointer", test_invalid_module_info_pointer_fails_closed},
        {"unsupported export record payload", test_export_record_rejects_unknown_payloads},
        {"import version and flags preserved", test_import_version_and_flags_are_preserved},
        {"exact library name match", test_resolver_requires_exact_library_name},
        {"minimum import version", test_resolver_rejects_provider_below_import_minimum_version},
        {"highest compatible provider version", test_resolver_selects_highest_compatible_provider_version},
        {"variable format 1 and 2 relocation references", test_variable_reference_parses_format1_and_format2_records},
        {"variable reference reserved and format validation", test_variable_reference_reserved_bits_and_unknown_formats_fail_closed},
        {"variable reference patch bounds", test_variable_reference_patch_bounds_are_validated},
        {"duplicate provider library", test_duplicate_provider_library_is_rejected},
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
