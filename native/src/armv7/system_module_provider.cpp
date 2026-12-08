#include "vitabru/armv7/system_module_provider.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace vitabru::armv7 {
namespace {

constexpr std::array<SceVerifiedNidEntry, 1U> kCatalog{{
    {
        "3.60",
        "SceLibKernel",
        0xF9C9C52FU,
        "SceLibKernel",
        0xCAE9ACE6U,
        "sceKernelGetThreadId",
        SceVerifiedSymbolKind::Function,
        0x0FB972F9U,
        1U,
        0U,
        "SceUID / int32",
        "AAPCS32 core registers; no arguments; result in r0",
        "vitasdk/vita-headers db/360/SceLibKernel.yml"
    }
}};

[[nodiscard]] bool user_range(
    VirtualMemory& memory,
    std::uint32_t address,
    std::uint64_t size,
    MemoryAccess access) noexcept {
    constexpr std::uint64_t kAddressSpaceEnd = std::uint64_t{1} << 32U;
    if (address == 0U || size == 0U) return false;

    const std::uint64_t end = static_cast<std::uint64_t>(address) + size;
    if (end > kAddressSpaceEnd) return false;

    std::uint64_t cursor = address;
    try {
        while (cursor < end) {
            const auto translation = memory.translate(
                static_cast<std::uint32_t>(cursor), access, MemoryPrivilege::User);
            const std::uint64_t mapping_end =
                static_cast<std::uint64_t>(translation.virtual_mapping_base) +
                translation.mapping_size;
            if (mapping_end <= cursor || mapping_end > kAddressSpaceEnd) return false;
            cursor = std::min(end, mapping_end);
        }
    } catch (...) {
        return false;
    }
    return true;
}

} // namespace

std::span<const SceVerifiedNidEntry> SceSystemModuleProvider::verified_catalog() noexcept {
    return kCatalog;
}

const char* sce_system_provider_error_name(SceSystemProviderError error) noexcept {
    switch (error) {
    case SceSystemProviderError::None: return "none";
    case SceSystemProviderError::UnsupportedFirmware: return "unsupported-firmware";
    case SceSystemProviderError::ModuleIdentityMismatch: return "module-identity-mismatch";
    case SceSystemProviderError::MissingLibraryExport: return "missing-library-export";
    case SceSystemProviderError::LibraryNotImportable: return "library-not-importable";
    case SceSystemProviderError::MissingFunctionExport: return "missing-function-export";
    case SceSystemProviderError::MissingVariableExport: return "missing-variable-export";
    case SceSystemProviderError::AmbiguousExport: return "ambiguous-export";
    case SceSystemProviderError::ExportNotExecutable: return "export-not-executable";
    case SceSystemProviderError::VariableExportNotReadable: return "variable-export-not-readable";
    case SceSystemProviderError::RegistryRejected: return "registry-rejected";
    }
    return "unknown";
}

SceSystemProviderResult SceSystemModuleProvider::install_verified_handlers(
    const std::string& firmware,
    const SceModuleImage& module,
    VirtualMemory& memory,
    SceHleRegistry& registry) {
    SceSystemProviderResult result;
    bool firmware_match = false;
    bool module_match = false;

    for (const auto& entry : kCatalog) {
        if (firmware != entry.firmware) {
            ++result.skipped_catalog_entries;
            continue;
        }
        firmware_match = true;

        if (module.info.name != entry.module_name ||
            module.info.module_nid != entry.module_nid) {
            continue;
        }
        module_match = true;

        const SceLibraryExport* selected_library = nullptr;
        bool matching_library_not_importable = false;
        for (const auto& library : module.exports) {
            if (library.library_nid != entry.library_nid ||
                library.name != entry.library_name ||
                library.version < entry.minimum_library_version) {
                continue;
            }

            // Match the importable-library filter used by SceModuleLinker.
            if ((library.flags & 0x0001U) == 0U) {
                matching_library_not_importable = true;
                continue;
            }

            if (selected_library == nullptr ||
                library.version > selected_library->version) {
                selected_library = &library;
                continue;
            }

            if (library.version == selected_library->version) {
                result.error = SceSystemProviderError::AmbiguousExport;
                result.message =
                    "Duplicate importable library exports exist at the highest compatible version";
                return result;
            }
        }

        if (selected_library == nullptr) {
            result.error = matching_library_not_importable
                ? SceSystemProviderError::LibraryNotImportable
                : SceSystemProviderError::MissingLibraryExport;
            result.message = matching_library_not_importable
                ? "Matching library export is not marked importable"
                : "Required importable library export is absent or below the minimum version";
            return result;
        }

        const auto& symbols = entry.symbol_kind == SceVerifiedSymbolKind::Function
            ? selected_library->functions
            : selected_library->variables;

        const SceSymbolExport* selected_symbol = nullptr;
        for (const auto& symbol : symbols) {
            if (symbol.nid != entry.symbol_nid) continue;
            if (selected_symbol != nullptr) {
                result.error = SceSystemProviderError::AmbiguousExport;
                result.message = "Loaded library contains duplicate matching symbol NIDs";
                return result;
            }
            selected_symbol = &symbol;
        }

        if (selected_symbol == nullptr || selected_symbol->address == 0U) {
            result.error = entry.symbol_kind == SceVerifiedSymbolKind::Function
                ? SceSystemProviderError::MissingFunctionExport
                : SceSystemProviderError::MissingVariableExport;
            result.message = "Catalogued symbol is absent from the loaded firmware export table";
            return result;
        }

        if (entry.symbol_kind == SceVerifiedSymbolKind::Function) {
            const bool thumb = (selected_symbol->address & 1U) != 0U;
            const std::uint32_t address = selected_symbol->address & ~1U;
            const std::uint64_t instruction_width = thumb ? 2U : 4U;
            if ((!thumb && (address & 3U) != 0U) ||
                !user_range(memory, address, instruction_width, MemoryAccess::Execute)) {
                result.error = SceSystemProviderError::ExportNotExecutable;
                result.message =
                    "Function export is not fully User-executable or has invalid instruction alignment";
                return result;
            }

            const auto registration = registry.register_context_function(
                entry.library_nid, entry.library_name, selected_library->version,
                entry.symbol_nid,
                [](HleCallContext& context) -> std::int32_t {
                    return static_cast<std::int32_t>(context.thread_id);
                });
            if (!registration) {
                result.error = SceSystemProviderError::RegistryRejected;
                result.message = registration.message;
                return result;
            }
            ++result.registered_functions;
        } else {
            if (!user_range(memory, selected_symbol->address, 1U, MemoryAccess::Read)) {
                result.error = SceSystemProviderError::VariableExportNotReadable;
                result.message = "Variable export is not User-readable";
                return result;
            }

            const auto registration = registry.register_variable(
                entry.library_nid, entry.library_name, selected_library->version,
                entry.symbol_nid, selected_symbol->address);
            if (!registration) {
                result.error = SceSystemProviderError::RegistryRejected;
                result.message = registration.message;
                return result;
            }
            ++result.registered_variables;
        }
    }

    if (!firmware_match) {
        result.error = SceSystemProviderError::UnsupportedFirmware;
        result.message = "No verified NID catalogue is available for this firmware";
    } else if (!module_match) {
        result.error = SceSystemProviderError::ModuleIdentityMismatch;
        result.message = "Loaded module identity does not match the selected firmware catalogue";
    }
    return result;
}

} // namespace vitabru::armv7
