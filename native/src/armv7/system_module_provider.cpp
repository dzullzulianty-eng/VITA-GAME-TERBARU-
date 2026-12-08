#include "vitabru/armv7/system_module_provider.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace vitabru::armv7 {
namespace {
// VitaSDK vita-headers db/3.60/SceLibKernel.yml (firmware 3.60):
// module NID F9C9C52F, library SceLibKernel NID CAE9ACE6,
// sceKernelGetThreadId NID 0FB972F9.
constexpr std::array<SceVerifiedNidEntry, 1U> kVerifiedCatalog{{
    {"3.60", "SceLibKernel", 0xF9C9C52FU,
     "SceLibKernel", 0xCAE9ACE6U, "sceKernelGetThreadId", 0x0FB972F9U,
     1U, 0U, "SceUID / int32", "AAPCS32 core registers; no arguments; result in r0",
     "vitasdk/vita-headers db/360/SceLibKernel.yml; docs.vitasdk.org SceThreadMgr User"}
}};
}

std::span<const SceVerifiedNidEntry> SceSystemModuleProvider::verified_catalog() noexcept {
    return kVerifiedCatalog;
}

const char* sce_system_provider_error_name(SceSystemProviderError error) noexcept {
    switch (error) {
    case SceSystemProviderError::None: return "none";
    case SceSystemProviderError::UnsupportedFirmware: return "unsupported-firmware";
    case SceSystemProviderError::ModuleIdentityMismatch: return "module-identity-mismatch";
    case SceSystemProviderError::MissingLibraryExport: return "missing-library-export";
    case SceSystemProviderError::MissingFunctionExport: return "missing-function-export";
    case SceSystemProviderError::AmbiguousExport: return "ambiguous-export";
    case SceSystemProviderError::ExportNotExecutable: return "export-not-executable";
    case SceSystemProviderError::RegistryRejected: return "registry-rejected";
    }
    return "unknown";
}

SceSystemProviderResult SceSystemModuleProvider::install_verified_handlers(
    const std::string& firmware_version, const SceModuleImage& loaded_module,
    VirtualMemory& memory, SceHleRegistry& registry) {
    SceSystemProviderResult result;
    bool matched_catalog_module = false;
    for (const auto& entry : kVerifiedCatalog) {
        if (firmware_version != entry.firmware) {
            ++result.skipped_catalog_entries;
            continue;
        }
        matched_catalog_module = true;
        if (loaded_module.info.name != entry.module_name ||
            loaded_module.info.module_nid != entry.module_nid) {
            result.error = SceSystemProviderError::ModuleIdentityMismatch;
            result.message = "Loaded module identity does not match the firmware-scoped NID catalogue";
            return result;
        }

        const SceLibraryExport* selected_library = nullptr;
        for (const auto& library : loaded_module.exports) {
            if (library.library_nid != entry.library_nid || library.name != entry.library_name) continue;
            if (selected_library != nullptr) {
                result.error = SceSystemProviderError::AmbiguousExport;
                result.message = "Loaded system module exports the catalogued library more than once";
                return result;
            }
            selected_library = &library;
        }
        if (selected_library == nullptr ||
            selected_library->version < entry.minimum_library_version) {
            result.error = SceSystemProviderError::MissingLibraryExport;
            result.message = "The expected library export is absent or below the catalogued minimum version";
            return result;
        }

        const SceSymbolExport* selected_symbol = nullptr;
        for (const auto& symbol : selected_library->functions) {
            if (symbol.nid != entry.symbol_nid) continue;
            if (selected_symbol != nullptr) {
                result.error = SceSystemProviderError::AmbiguousExport;
                result.message = "Loaded library contains duplicate function NIDs";
                return result;
            }
            selected_symbol = &symbol;
        }
        if (selected_symbol == nullptr || selected_symbol->address == 0U) {
            result.error = SceSystemProviderError::MissingFunctionExport;
            result.message = "The catalogued function NID is not present in the loaded firmware export table";
            return result;
        }

        const std::uint32_t address = selected_symbol->address & ~1U;
        const std::size_t instruction_width = (selected_symbol->address & 1U) != 0U ? 2U : 4U;
        try {
            for (std::size_t i = 0U; i < instruction_width; ++i) {
                const std::uint64_t guest_address = static_cast<std::uint64_t>(address) + i;
                if (guest_address > 0xFFFFFFFFULL) throw std::out_of_range("Export instruction wraps guest address space");
                (void)memory.translate(static_cast<std::uint32_t>(guest_address),
                                       MemoryAccess::Execute, MemoryPrivilege::User);
            }
        } catch (const std::exception& error) {
            result.error = SceSystemProviderError::ExportNotExecutable;
            result.message = std::string("Catalogued user export is not user-executable: ") + error.what();
            return result;
        }

        const auto registered = registry.register_context_function(
            entry.library_nid, entry.library_name, selected_library->version, entry.symbol_nid,
            [](HleCallContext& context) -> std::int32_t {
                return static_cast<std::int32_t>(context.thread_id);
            });
        if (!registered) {
            result.error = SceSystemProviderError::RegistryRejected;
            result.message = registered.message;
            return result;
        }
        ++result.registered_functions;
    }
    if (!matched_catalog_module) {
        result.error = SceSystemProviderError::UnsupportedFirmware;
        result.message = "No verified handler catalogue is available for this firmware version";
    }
    return result;
}

} // namespace vitabru::armv7
