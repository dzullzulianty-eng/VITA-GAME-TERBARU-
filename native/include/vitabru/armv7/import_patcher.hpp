#pragma once

#include "vitabru/armv7/module_linker.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace vitabru::armv7 {

class SceHleRegistry;

enum class ImportPatchError : std::uint8_t {
    None,
    InvalidPlan,
    InvalidConfiguration,
    UnresolvedStrongImport,
    UnresolvedVariableImport,
    UnsupportedVariableImport,
    UnsupportedVariableRelocation,
    TooManyPatches,
    InvalidStubAddress,
    InvalidTargetAddress,
    InvalidVariableAddress,
    OverlappingPatches,
    MemoryAccessFailure,
    TemporaryWriteEnableFailed,
    PermissionRestoreFailed,
    OutOfMemory,
    RollbackFailed,
};

struct ImportPatchConfig {
    std::size_t maximum_function_patches{65536U};
    std::size_t maximum_variable_relocations{262144U};
};

struct ImportPatchResult {
    ImportPatchError error{ImportPatchError::None};
    std::string message{};
    std::size_t patched_functions{};
    std::size_t patched_hle_functions{};
    std::size_t patched_variables{};
    std::size_t skipped_weak_functions{};

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == ImportPatchError::None;
    }
};

[[nodiscard]] const char* import_patch_error_name(ImportPatchError error) noexcept;

// Applies a complete NID plan atomically. Function imports become either an
// ARM MOVW/MOVT/BX veneer or an SVC HLE trap. Variable imports apply their
// bounded format-1/format-2 reference relocations. No guessed address is used.
// The caller must serialize the operation against guest execution and VM mutation.
class SceImportPatcher final {
public:
    [[nodiscard]] static ImportPatchResult apply(
        VirtualMemory& memory,
        const ModuleResolveResult& plan,
        ImportPatchConfig config = {},
        const SceHleRegistry* hle_registry = nullptr);
};

} // namespace vitabru::armv7
