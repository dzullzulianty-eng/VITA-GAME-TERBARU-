#pragma once

#include "vitabru/armv7/hle_registry.hpp"
#include "vitabru/armv7/module_linker.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace vitabru::armv7 {

enum class SceSystemProviderError : std::uint8_t {
    None, UnsupportedFirmware, ModuleIdentityMismatch, MissingLibraryExport,
    MissingFunctionExport, AmbiguousExport, ExportNotExecutable, RegistryRejected
};

struct SceVerifiedNidEntry {
    const char* firmware{};
    const char* module_name{};
    std::uint32_t module_nid{};
    const char* library_name{};
    std::uint32_t library_nid{};
    const char* symbol_name{};
    std::uint32_t symbol_nid{};
    std::uint16_t minimum_library_version{};
    std::uint8_t argument_word_count{};
    const char* return_type{};
    const char* abi{};
    const char* source{};
};

struct SceSystemProviderResult {
    SceSystemProviderError error{SceSystemProviderError::None};
    std::string message{};
    std::size_t registered_functions{};
    std::size_t skipped_catalog_entries{};
    [[nodiscard]] explicit operator bool() const noexcept {
        return error == SceSystemProviderError::None;
    }
};

// Firmware-scoped metadata is only a name/NID/signature catalogue. Addresses always
// come from the parsed export table of the actual loaded firmware module.
class SceSystemModuleProvider final {
public:
    [[nodiscard]] static std::span<const SceVerifiedNidEntry> verified_catalog() noexcept;
    [[nodiscard]] static SceSystemProviderResult install_verified_handlers(
        const std::string& firmware_version, const SceModuleImage& loaded_module,
        VirtualMemory& memory, SceHleRegistry& registry);
};

[[nodiscard]] const char* sce_system_provider_error_name(SceSystemProviderError error) noexcept;

} // namespace vitabru::armv7
