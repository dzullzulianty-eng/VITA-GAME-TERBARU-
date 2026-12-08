#pragma once

#include "vitabru/armv7/elf_loader.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace vitabru::armv7 {

enum class ModuleLinkError : std::uint8_t {
    None,
    InvalidConfiguration,
    InvalidModuleInfo,
    InvalidTableRange,
    UnsupportedExportRecord,
    UnsupportedImportRecord,
    InvalidLibraryRecord,
    InvalidPointer,
    UnmappedMemory,
    ImageTooLarge,
    OutOfMemory,
};

enum class ImportedSymbolKind : std::uint8_t { Function, Variable };

struct SceModuleInfo {
    std::uint32_t address{};
    std::string name{};
    std::uint8_t type{};
    std::uint32_t module_nid{};
    std::uint32_t module_start{};
    std::uint32_t module_stop{};
    std::uint32_t export_top{};
    std::uint32_t export_end{};
    std::uint32_t import_top{};
    std::uint32_t import_end{};
};

struct SceSymbolExport {
    std::uint32_t nid{};
    std::uint32_t address{};
};

struct SceSymbolImport {
    std::uint32_t nid{};
    // Function imports point to a guest code stub. Variable imports point to
    // a guest pointer slot that the linker must eventually populate.
    std::uint32_t entry_address{};
};

struct SceLibraryExport {
    std::uint32_t library_nid{};
    std::uint16_t version{};
    std::uint16_t flags{};
    std::string name{};
    std::vector<SceSymbolExport> functions{};
    std::vector<SceSymbolExport> variables{};
};

struct SceLibraryImport {
    std::uint32_t library_nid{};
    std::uint16_t version{};
    std::uint16_t flags{};
    std::string name{};
    std::vector<SceSymbolImport> functions{};
    std::vector<SceSymbolImport> variables{};
    std::uint16_t record_size{};
    bool weak{false};
};

struct SceModuleImage {
    SceModuleInfo info{};
    std::vector<SceLibraryExport> exports{};
    std::vector<SceLibraryImport> imports{};
};

struct ModuleParserConfig {
    std::size_t maximum_table_bytes{1024U * 1024U};
    std::size_t maximum_library_records{4096U};
    std::size_t maximum_symbols_per_library{65535U};
    std::size_t maximum_string_bytes{128U};
};

struct ModuleParseResult {
    ModuleLinkError error{ModuleLinkError::None};
    std::string message{};
    SceModuleImage image{};

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == ModuleLinkError::None;
    }
};

struct ResolvedSymbolImport {
    std::uint32_t library_nid{};
    std::uint32_t symbol_nid{};
    ImportedSymbolKind kind{ImportedSymbolKind::Function};
    std::uint32_t importing_entry_address{};
    std::uint32_t target_address{};
};

struct UnresolvedSymbolImport {
    std::uint32_t library_nid{};
    std::uint32_t symbol_nid{};
    ImportedSymbolKind kind{ImportedSymbolKind::Function};
    std::uint32_t importing_entry_address{};
    bool weak{false};
};

struct ModuleResolveResult {
    ModuleLinkError error{ModuleLinkError::None};
    std::string message{};
    std::vector<ResolvedSymbolImport> resolved{};
    std::vector<UnresolvedSymbolImport> unresolved{};

    [[nodiscard]] bool complete() const noexcept {
        return error == ModuleLinkError::None &&
            std::none_of(unresolved.begin(), unresolved.end(),
                         [](const UnresolvedSymbolImport& symbol) { return !symbol.weak; });
    }
};

// Stage 5 parser and read-only NID resolver. It produces a deterministic link
// plan; it does not patch function stubs or write imported variable pointers.
class SceModuleLinker final {
public:
    [[nodiscard]] static ModuleParseResult parse(
        VirtualMemory& memory,
        std::uint32_t module_info_address,
        std::span<const LoadedSegmentInfo> segments,
        ModuleParserConfig config = {});

    [[nodiscard]] static ModuleResolveResult resolve_imports(
        const SceModuleImage& importer,
        std::span<const SceModuleImage> providers);
};

[[nodiscard]] const char* module_link_error_name(ModuleLinkError error) noexcept;

} // namespace vitabru::armv7
