#include "vitabru/armv7/system_module_provider.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <array>
#include <stdexcept>
#include <limits>
#include <new>
#include <utility>

namespace vitabru::armv7 {
namespace {

constexpr std::uint32_t kMaximumGuestHleMemoryBytes = 64U * 1024U * 1024U;

constexpr std::array<SceVerifiedNidEntry, 6U> kCatalog{{
    {"3.60", "SceLibKernel", 0xF9C9C52FU, "SceLibKernel", 0xCAE9ACE6U,
     "sceKernelGetThreadId", SceVerifiedSymbolKind::Function, 0x0FB972F9U, 1U, 0U,
     "SceUID / int32", "AAPCS32: no arguments; return thread UID in r0",
     "vitasdk/vita-headers db/360/SceLibKernel.yml"},
    {"3.60", "SceLibKernel", 0xF9C9C52FU, "SceLibKernel", 0xCAE9ACE6U,
     "sceClibMemcpy", SceVerifiedSymbolKind::Function, 0x14E9DBD7U, 1U, 3U,
     "void* / r0", "AAPCS32: r0=dst, r1=src, r2=size; return dst in r0",
     "vitasdk/vita-headers db/360/SceLibKernel.yml"},
    {"3.60", "SceLibKernel", 0xF9C9C52FU, "SceLibKernel", 0xCAE9ACE6U,
     "sceClibMemmove", SceVerifiedSymbolKind::Function, 0x736753C8U, 1U, 3U,
     "void* / r0", "AAPCS32: r0=dst, r1=src, r2=size; overlap-safe; return dst in r0",
     "vitasdk/vita-headers db/360/SceLibKernel.yml"},
    {"3.60", "SceLibKernel", 0xF9C9C52FU, "SceLibKernel", 0xCAE9ACE6U,
     "sceClibMemset", SceVerifiedSymbolKind::Function, 0x632980D7U, 1U, 3U,
     "void* / r0", "AAPCS32: r0=dst, r1=value, r2=size; return dst in r0",
     "vitasdk/vita-headers db/360/SceLibKernel.yml"},
    {"3.60", "SceLibKernel", 0xF9C9C52FU, "SceLibKernel", 0xCAE9ACE6U,
     "sceClibMemcmp", SceVerifiedSymbolKind::Function, 0x9CC2BFDFU, 1U, 3U,
     "int32", "AAPCS32: r0=lhs, r1=rhs, r2=size; signed ordering result in r0",
     "vitasdk/vita-headers db/360/SceLibKernel.yml"},
    {"3.60", "SceKernelThreadMgr", 0xF46ED7B2U, "SceThreadmgr", 0x859A24B1U,
     "sceKernelGetProcessId", SceVerifiedSymbolKind::Function, 0x9DCB4B7AU, 1U, 0U,
     "SceUID / int32", "AAPCS32: no arguments; return process UID in r0",
     "vitasdk/vita-headers db/360/SceKernelThreadMgr.yml"}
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

[[nodiscard]] std::uint32_t required_argument(HleCallContext& context, std::size_t index) {
    const auto value = context.argument_word(index);
    if (!value) throw std::runtime_error("HLE argument is not readable from AAPCS32 registers/stack");
    return *value;
}

[[nodiscard]] std::int32_t guest_memcpy(HleCallContext& context, bool overlap_safe) {
    const std::uint32_t destination = required_argument(context, 0U);
    const std::uint32_t source = required_argument(context, 1U);
    const std::uint32_t size = required_argument(context, 2U);
    if (size == 0U) return static_cast<std::int32_t>(destination);
    if (size > kMaximumGuestHleMemoryBytes)
        throw std::runtime_error("sceClibMemcpy/Memmove request exceeds the 64 MiB HLE safety limit");
    if (!user_range(context.memory, destination, size, MemoryAccess::Write) ||
        !user_range(context.memory, source, size, MemoryAccess::Read)) {
        throw std::runtime_error("sceClibMemcpy/Memmove range is not fully User-accessible");
    }

    std::array<std::uint8_t, 4096U> scratch{};
    const bool backwards = overlap_safe && destination > source &&
        static_cast<std::uint64_t>(destination) < static_cast<std::uint64_t>(source) + size;
    if (backwards) {
        std::uint32_t remaining = size;
        while (remaining != 0U) {
            const std::size_t chunk = std::min<std::size_t>(scratch.size(), remaining);
            const std::uint32_t offset = remaining - static_cast<std::uint32_t>(chunk);
            for (std::size_t i = 0U; i < chunk; ++i)
                scratch[i] = context.memory.read8(source + offset + static_cast<std::uint32_t>(i), MemoryPrivilege::User);
            for (std::size_t i = 0U; i < chunk; ++i)
                context.memory.write8(destination + offset + static_cast<std::uint32_t>(i), scratch[i], MemoryPrivilege::User);
            remaining = offset;
        }
    } else {
        std::uint32_t offset = 0U;
        while (offset < size) {
            const std::size_t chunk = std::min<std::size_t>(scratch.size(), size - offset);
            for (std::size_t i = 0U; i < chunk; ++i)
                scratch[i] = context.memory.read8(source + offset + static_cast<std::uint32_t>(i), MemoryPrivilege::User);
            for (std::size_t i = 0U; i < chunk; ++i)
                context.memory.write8(destination + offset + static_cast<std::uint32_t>(i), scratch[i], MemoryPrivilege::User);
            offset += static_cast<std::uint32_t>(chunk);
        }
    }
    return static_cast<std::int32_t>(destination);
}

[[nodiscard]] std::int32_t guest_memset(HleCallContext& context) {
    const std::uint32_t destination = required_argument(context, 0U);
    const std::uint32_t value = required_argument(context, 1U) & 0xFFU;
    const std::uint32_t size = required_argument(context, 2U);
    if (size == 0U) return static_cast<std::int32_t>(destination);
    if (size > kMaximumGuestHleMemoryBytes)
        throw std::runtime_error("sceClibMemset request exceeds the 64 MiB HLE safety limit");
    if (!user_range(context.memory, destination, size, MemoryAccess::Write))
        throw std::runtime_error("sceClibMemset destination is not fully User-writable");
    std::array<std::uint8_t, 4096U> scratch{};
    scratch.fill(static_cast<std::uint8_t>(value));
    std::uint32_t offset = 0U;
    while (offset < size) {
        const std::size_t chunk = std::min<std::size_t>(scratch.size(), size - offset);
        for (std::size_t i = 0U; i < chunk; ++i)
            context.memory.write8(destination + offset + static_cast<std::uint32_t>(i), scratch[i], MemoryPrivilege::User);
        offset += static_cast<std::uint32_t>(chunk);
    }
    return static_cast<std::int32_t>(destination);
}

[[nodiscard]] std::int32_t guest_memcmp(HleCallContext& context) {
    const std::uint32_t lhs = required_argument(context, 0U);
    const std::uint32_t rhs = required_argument(context, 1U);
    const std::uint32_t size = required_argument(context, 2U);
    if (size == 0U) return 0;
    if (size > kMaximumGuestHleMemoryBytes)
        throw std::runtime_error("sceClibMemcmp request exceeds the 64 MiB HLE safety limit");
    if (!user_range(context.memory, lhs, size, MemoryAccess::Read) ||
        !user_range(context.memory, rhs, size, MemoryAccess::Read)) {
        throw std::runtime_error("sceClibMemcmp range is not fully User-readable");
    }
    for (std::uint32_t i = 0U; i < size; ++i) {
        const auto a = context.memory.read8(lhs + i, MemoryPrivilege::User);
        const auto b = context.memory.read8(rhs + i, MemoryPrivilege::User);
        if (a != b) return a < b ? -1 : 1;
    }
    return 0;
}

[[nodiscard]] SceHleRegistry::ContextFunctionHandler handler_for(const SceVerifiedNidEntry& entry) {
    const std::string name(entry.symbol_name);
    if (name == "sceKernelGetThreadId") {
        return [](HleCallContext& context) {
            context.set_return_i32(static_cast<std::int32_t>(context.thread_id));
            return static_cast<std::int32_t>(context.thread_id);
        };
    }
    if (name == "sceKernelGetProcessId") {
        return [](HleCallContext& context) {
            context.set_return_i32(static_cast<std::int32_t>(context.process_id));
            return static_cast<std::int32_t>(context.process_id);
        };
    }
    if (name == "sceClibMemcpy" || name == "sceClibMemmove") {
        const bool move = name == "sceClibMemmove";
        return [move](HleCallContext& context) { return guest_memcpy(context, move); };
    }
    if (name == "sceClibMemset") {
        return [](HleCallContext& context) { return guest_memset(context); };
    }
    if (name == "sceClibMemcmp") {
        return [](HleCallContext& context) { return guest_memcmp(context); };
    }
    return {};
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


SceSystemProviderResult SceSystemModuleProvider::install_verified_catalog(
    const std::string& firmware, SceHleRegistry& registry) {
    SceSystemProviderResult result;
    bool firmware_match = false;
    try {
        for (const auto& entry : kCatalog) {
            if (firmware != entry.firmware) {
                ++result.skipped_catalog_entries;
                continue;
            }
            firmware_match = true;
            if (entry.symbol_kind != SceVerifiedSymbolKind::Function) {
                ++result.skipped_catalog_entries;
                continue;
            }

            if (registry.find_function_token(entry.library_nid, entry.library_name,
                                             entry.minimum_library_version, entry.symbol_nid)) {
                ++result.reused_functions;
                continue;
            }

            auto handler = handler_for(entry);
            if (!handler) {
                result.error = SceSystemProviderError::RegistryRejected;
                result.message = std::string("No audited HLE implementation for catalog symbol ") + entry.symbol_name;
                return result;
            }
            const auto registration = registry.register_context_function(
                entry.library_nid, entry.library_name, entry.minimum_library_version,
                entry.symbol_nid, std::move(handler));
            if (!registration) {
                result.error = SceSystemProviderError::RegistryRejected;
                result.message = std::string(entry.symbol_name) + ": " + registration.message;
                return result;
            }
            ++result.registered_functions;
        }
    } catch (const std::bad_alloc&) {
        result.error = SceSystemProviderError::RegistryRejected;
        result.message = "Host allocation failed while installing verified HLE catalogue";
        return result;
    } catch (const std::exception& error) {
        result.error = SceSystemProviderError::RegistryRejected;
        result.message = error.what();
        return result;
    }
    if (!firmware_match) {
        result.error = SceSystemProviderError::UnsupportedFirmware;
        result.message = "No verified HLE catalogue exists for firmware " + firmware;
    }
    return result;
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
            ++result.skipped_catalog_entries;
            continue;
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

            if (registry.find_function_token(entry.library_nid, entry.library_name,
                                             entry.minimum_library_version, entry.symbol_nid)) {
                ++result.reused_functions;
                continue;
            }
            auto handler = handler_for(entry);
            if (!handler) {
                result.error = SceSystemProviderError::RegistryRejected;
                result.message = std::string("No audited HLE implementation for catalog symbol ") + entry.symbol_name;
                return result;
            }
            const auto registration = registry.register_context_function(
                entry.library_nid, entry.library_name, selected_library->version,
                entry.symbol_nid, std::move(handler));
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
