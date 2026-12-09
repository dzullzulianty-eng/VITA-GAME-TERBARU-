#pragma once
#include "vitabru/armv7/hle_registry.hpp"
#include "vitabru/armv7/module_linker.hpp"
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
namespace vitabru::armv7 {
enum class SceSystemProviderError : std::uint8_t {
 None, UnsupportedFirmware, ModuleIdentityMismatch, MissingLibraryExport, LibraryNotImportable,
 MissingFunctionExport, MissingVariableExport, AmbiguousExport, ExportNotExecutable,
 VariableExportNotReadable, RegistryRejected
};
enum class SceVerifiedSymbolKind : std::uint8_t { Function, Variable };
struct SceVerifiedNidEntry {
 const char* firmware{}; const char* module_name{}; std::uint32_t module_nid{};
 const char* library_name{}; std::uint32_t library_nid{}; const char* symbol_name{};
 SceVerifiedSymbolKind symbol_kind{SceVerifiedSymbolKind::Function};
 std::uint32_t symbol_nid{}; std::uint16_t minimum_library_version{};
 std::uint8_t argument_word_count{}; const char* return_type{}; const char* abi{}; const char* source{};
};
struct SceSystemProviderResult {
 SceSystemProviderError error{SceSystemProviderError::None}; std::string message{};
 std::size_t registered_functions{}; std::size_t registered_variables{}; std::size_t skipped_catalog_entries{}; std::size_t reused_functions{};
 [[nodiscard]] explicit operator bool() const noexcept{return error==SceSystemProviderError::None;}
};
class SceSystemModuleProvider final {
public:
 [[nodiscard]] static std::span<const SceVerifiedNidEntry> verified_catalog() noexcept;
 // Installs only catalogued firmware/NID/ABI combinations; no guessed exports are accepted.
 [[nodiscard]] static SceSystemProviderResult install_verified_catalog(const std::string&,SceHleRegistry&);
 [[nodiscard]] static SceSystemProviderResult install_verified_handlers(const std::string&,const SceModuleImage&,VirtualMemory&,SceHleRegistry&);
};
[[nodiscard]] const char* sce_system_provider_error_name(SceSystemProviderError) noexcept;
} // namespace vitabru::armv7
