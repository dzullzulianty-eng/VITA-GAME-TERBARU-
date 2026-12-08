#include "vitabru/armv7/import_patcher.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <new>
#include <set>
#include <utility>
#include <vector>

namespace vitabru::armv7 {
namespace {

struct MappingProtection {
    std::uint32_t base{};
    std::uint32_t size{};
    PagePermissions original{};
    PagePermissions writable{};
};

struct PreparedPatch {
    std::uint32_t address{};
    std::array<std::uint32_t, 3U> original{};
    std::array<std::uint32_t, 3U> replacement{};
};

[[nodiscard]] ImportPatchResult failure(ImportPatchError error, std::string message) {
    ImportPatchResult result;
    result.error = error;
    result.message = std::move(message);
    return result;
}

[[nodiscard]] std::uint32_t encode_movw_ip(std::uint16_t immediate) noexcept {
    return 0xE300C000U |
        ((static_cast<std::uint32_t>(immediate) & 0xF000U) << 4U) |
        (static_cast<std::uint32_t>(immediate) & 0x0FFFU);
}

[[nodiscard]] std::uint32_t encode_movt_ip(std::uint16_t immediate) noexcept {
    return 0xE340C000U |
        ((static_cast<std::uint32_t>(immediate) & 0xF000U) << 4U) |
        (static_cast<std::uint32_t>(immediate) & 0x0FFFU);
}

} // namespace

const char* import_patch_error_name(ImportPatchError error) noexcept {
    switch (error) {
    case ImportPatchError::None: return "none";
    case ImportPatchError::InvalidPlan: return "invalid-plan";
    case ImportPatchError::InvalidConfiguration: return "invalid-configuration";
    case ImportPatchError::UnresolvedStrongImport: return "unresolved-strong-import";
    case ImportPatchError::UnsupportedVariableImport: return "unsupported-variable-import";
    case ImportPatchError::TooManyPatches: return "too-many-patches";
    case ImportPatchError::InvalidStubAddress: return "invalid-stub-address";
    case ImportPatchError::InvalidTargetAddress: return "invalid-target-address";
    case ImportPatchError::MemoryAccessFailure: return "memory-access-failure";
    case ImportPatchError::TemporaryWriteEnableFailed: return "temporary-write-enable-failed";
    case ImportPatchError::PermissionRestoreFailed: return "permission-restore-failed";
    case ImportPatchError::OutOfMemory: return "out-of-memory";
    case ImportPatchError::RollbackFailed: return "rollback-failed";
    }
    return "unknown";
}

ImportPatchResult SceImportPatcher::apply(
    VirtualMemory& memory, const ModuleResolveResult& plan, ImportPatchConfig config) {
    if (plan.error != ModuleLinkError::None) {
        return failure(ImportPatchError::InvalidPlan,
                       "Cannot patch imports because the NID resolver returned an error");
    }
    if (config.maximum_function_patches == 0U) {
        return failure(ImportPatchError::InvalidConfiguration,
                       "The maximum function patch count must be non-zero");
    }

    ImportPatchResult result;
    try {
        for (const UnresolvedSymbolImport& unresolved : plan.unresolved) {
            if (unresolved.kind == ImportedSymbolKind::Variable) {
                return failure(ImportPatchError::UnsupportedVariableImport,
                               "Variable imports require SCE variable-reference relocation support");
            }
            if (!unresolved.weak) {
                return failure(ImportPatchError::UnresolvedStrongImport,
                               "A strong function import is unresolved; no guest memory was changed");
            }
            ++result.skipped_weak_functions;
        }

        for (const ResolvedSymbolImport& resolved : plan.resolved) {
            if (resolved.kind == ImportedSymbolKind::Variable) {
                return failure(ImportPatchError::UnsupportedVariableImport,
                               "Resolved variable imports require SCE variable-reference relocation support");
            }
        }

        if (plan.resolved.size() > config.maximum_function_patches) {
            return failure(ImportPatchError::TooManyPatches,
                           "Resolved function imports exceed the configured patch limit");
        }

        std::vector<ResolvedSymbolImport> ordered = plan.resolved;
        std::sort(ordered.begin(), ordered.end(),
                  [](const auto& left, const auto& right) {
                      return left.importing_entry_address < right.importing_entry_address;
                  });

        std::vector<PreparedPatch> patches;
        patches.reserve(ordered.size());
        std::map<std::uint32_t, MappingProtection> mappings;
        std::set<std::uint32_t> seen_stubs;

        // Preflight every stub and target, and snapshot every original word before changing
        // permissions or bytes. This prevents a later malformed record from leaving early
        // imports patched.
        for (const ResolvedSymbolImport& binding : ordered) {
            const std::uint32_t site = binding.importing_entry_address;
            if ((site & 3U) != 0U ||
                site > std::numeric_limits<std::uint32_t>::max() - 11U ||
                !seen_stubs.insert(site).second) {
                return failure(ImportPatchError::InvalidStubAddress,
                               "Function stub is duplicated, unaligned, or overflows the guest address space");
            }
            if (binding.target_address == 0U) {
                return failure(ImportPatchError::InvalidTargetAddress,
                               "Resolved function target cannot be address zero");
            }

            const bool target_thumb = (binding.target_address & 1U) != 0U;
            const std::uint32_t target_address = binding.target_address & ~1U;
            if ((!target_thumb && (target_address & 3U) != 0U) ||
                (target_thumb && (target_address & 1U) != 0U)) {
                return failure(ImportPatchError::InvalidTargetAddress,
                               "Resolved function target has invalid ARM or Thumb alignment");
            }
            try {
                (void)memory.translate(target_address, MemoryAccess::Execute,
                                       MemoryPrivilege::Kernel);
            } catch (const std::exception& error) {
                return failure(ImportPatchError::InvalidTargetAddress,
                               std::string("Resolved function target is not executable: ") + error.what());
            }

            PreparedPatch patch;
            patch.address = site;
            const std::uint16_t low = static_cast<std::uint16_t>(binding.target_address & 0xFFFFU);
            const std::uint16_t high = static_cast<std::uint16_t>(binding.target_address >> 16U);
            patch.replacement = {encode_movw_ip(low), encode_movt_ip(high), 0xE12FFF1CU};

            for (std::size_t word = 0U; word < patch.original.size(); ++word) {
                const std::uint32_t word_address =
                    site + static_cast<std::uint32_t>(word * sizeof(std::uint32_t));
                try {
                    const AddressTranslation translation =
                        memory.translate(word_address, MemoryAccess::Execute,
                                         MemoryPrivilege::Kernel);
                    patch.original[word] = memory.read32(word_address, MemoryPrivilege::Kernel);

                    auto writable = translation.permissions;
                    writable.write = true;
                    const auto [it, inserted] = mappings.emplace(
                        translation.virtual_mapping_base,
                        MappingProtection{translation.virtual_mapping_base,
                                          translation.mapping_size,
                                          translation.permissions, writable});
                    if (!inserted &&
                        (it->second.size != translation.mapping_size ||
                         it->second.original.read != translation.permissions.read ||
                         it->second.original.write != translation.permissions.write ||
                         it->second.original.execute != translation.permissions.execute ||
                         it->second.original.user_accessible != translation.permissions.user_accessible)) {
                        return failure(ImportPatchError::MemoryAccessFailure,
                                       "One virtual mapping reported inconsistent protection metadata");
                    }
                } catch (const std::exception& error) {
                    return failure(ImportPatchError::MemoryAccessFailure,
                                   std::string("Function stub is not fully readable and executable: ") +
                                       error.what());
                }
            }
            patches.push_back(patch);
        }

        // Enable writes for all touched mappings before the first byte is modified.
        // If any mapping cannot be made writable, restore every original protection.
        for (const auto& [base, mapping] : mappings) {
            (void)base;
            try {
                memory.protect(mapping.base, mapping.size, mapping.writable);
            } catch (const std::exception& error) {
                bool restored = true;
                for (auto it = mappings.rbegin(); it != mappings.rend(); ++it) {
                    try {
                        memory.protect(it->second.base, it->second.size, it->second.original);
                    } catch (...) {
                        restored = false;
                    }
                }
                if (!restored) {
                    return failure(ImportPatchError::RollbackFailed,
                                   "Write-enable failed and original page permissions could not all be restored");
                }
                return failure(ImportPatchError::TemporaryWriteEnableFailed,
                               std::string("Could not temporarily enable writes for an import stub: ") +
                                   error.what());
            }
        }

        const auto rollback_all = [&]() noexcept {
            bool restored = true;
            // A failed final permission restore may have changed only some pages back. Re-open
            // the complete patch range before restoring original instruction words.
            for (const auto& [base, mapping] : mappings) {
                (void)base;
                try {
                    memory.protect(mapping.base, mapping.size, mapping.writable);
                } catch (...) {
                    restored = false;
                }
            }
            for (auto patch = patches.rbegin(); patch != patches.rend(); ++patch) {
                for (std::size_t word = patch->original.size(); word > 0U; --word) {
                    try {
                        memory.write32(
                            patch->address + static_cast<std::uint32_t>((word - 1U) * sizeof(std::uint32_t)),
                            patch->original[word - 1U], MemoryPrivilege::Kernel);
                    } catch (...) {
                        restored = false;
                    }
                }
            }
            for (auto mapping = mappings.rbegin(); mapping != mappings.rend(); ++mapping) {
                try {
                    memory.protect(mapping->second.base, mapping->second.size,
                                   mapping->second.original);
                } catch (...) {
                    restored = false;
                }
            }
            return restored;
        };

        try {
            for (const PreparedPatch& patch : patches) {
                for (std::size_t word = 0U; word < patch.replacement.size(); ++word) {
                    memory.write32(
                        patch.address + static_cast<std::uint32_t>(word * sizeof(std::uint32_t)),
                        patch.replacement[word], MemoryPrivilege::Kernel);
                }
            }
        } catch (const std::exception& error) {
            if (!rollback_all()) {
                return failure(ImportPatchError::RollbackFailed,
                               std::string("Import stub write failed and rollback was incomplete: ") +
                                   error.what());
            }
            return failure(ImportPatchError::MemoryAccessFailure,
                           std::string("Import stub write failed; original bytes and permissions restored: ") +
                               error.what());
        } catch (...) {
            if (!rollback_all()) {
                return failure(ImportPatchError::RollbackFailed,
                               "Import stub write failed and rollback was incomplete");
            }
            return failure(ImportPatchError::MemoryAccessFailure,
                           "Import stub write failed; original bytes and permissions restored");
        }

        try {
            for (auto it = mappings.rbegin(); it != mappings.rend(); ++it) {
                memory.protect(it->second.base, it->second.size, it->second.original);
            }
        } catch (const std::exception& error) {
            if (!rollback_all()) {
                return failure(ImportPatchError::RollbackFailed,
                               std::string("Page permission restore failed and import rollback was incomplete: ") +
                                   error.what());
            }
            return failure(ImportPatchError::PermissionRestoreFailed,
                           std::string("Page permission restore failed; original stub bytes restored: ") +
                               error.what());
        } catch (...) {
            if (!rollback_all()) {
                return failure(ImportPatchError::RollbackFailed,
                               "Page permission restore failed and import rollback was incomplete");
            }
            return failure(ImportPatchError::PermissionRestoreFailed,
                           "Page permission restore failed; original stub bytes restored");
        }

        result.patched_functions = patches.size();
        return result;
    } catch (const std::bad_alloc&) {
        return failure(ImportPatchError::OutOfMemory,
                       "Host allocation failed while preparing the import patch transaction");
    } catch (const std::exception& error) {
        return failure(ImportPatchError::InvalidPlan, error.what());
    }
}

} // namespace vitabru::armv7
