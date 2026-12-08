#pragma once

#include "vitabru/armv7/module_linker.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace vitabru::armv7 {

enum class ImportPatchError : std::uint8_t {
    None,
    InvalidPlan,
    InvalidConfiguration,
    UnresolvedStrongImport,
    UnsupportedVariableImport,
    TooManyPatches,
    InvalidStubAddress,
    InvalidTargetAddress,
    MemoryAccessFailure,
    TemporaryWriteEnableFailed,
    PermissionRestoreFailed,
    OutOfMemory,
    RollbackFailed,
};

struct ImportPatchConfig {
    std::size_t maximum_function_patches{65536U};
};

struct ImportPatchResult {
    ImportPatchError error{ImportPatchError::None};
    std::string message{};
    std::size_t patched_functions{};
    std::size_t skipped_weak_functions{};

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == ImportPatchError::None;
    }
};

[[nodiscard]] const char* import_patch_error_name(ImportPatchError error) noexcept;

// Applies only resolved function imports. Variable imports are deliberately rejected until
// their SCE variable-reference relocation records are implemented. The caller must ensure
// that no other thread is mutating or unmapping the supplied address space during apply().
class SceImportPatcher final {
public:
    [[nodiscard]] static ImportPatchResult apply(
        VirtualMemory& memory,
        const ModuleResolveResult& plan,
        ImportPatchConfig config = {});
};

} // namespace vitabru::armv7
