#include "vitabru/armv7/import_patcher.hpp"
#include "vitabru/armv7/hle_registry.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <new>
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

struct PreparedWrite {
    std::uint32_t address{};
    std::vector<std::uint8_t> original{};
    std::vector<std::uint8_t> replacement{};
};

struct FunctionBinding {
    std::uint32_t site{};
    std::uint32_t symbol_nid{};
    std::uint32_t target{};
    std::uint32_t hle_token{};
};

struct VariableBinding {
    std::uint32_t target{};
    std::uint32_t symbol_nid{};
    std::vector<SceVariableRelocation> relocations{};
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

[[nodiscard]] std::uint8_t relocation_width(std::uint8_t code) noexcept {
    switch (code) {
    case 0U: case 40U: case 255U: return 0U;
    case 8U: return 1U;
    case 2U: case 3U: case 38U: case 41U: case 42U: return 4U;
    default: return 0xFFU;
    }
}

[[nodiscard]] std::uint32_t read_le32(const std::vector<std::uint8_t>& bytes) noexcept {
    return static_cast<std::uint32_t>(bytes[0U]) |
        (static_cast<std::uint32_t>(bytes[1U]) << 8U) |
        (static_cast<std::uint32_t>(bytes[2U]) << 16U) |
        (static_cast<std::uint32_t>(bytes[3U]) << 24U);
}

void append_le32(std::vector<std::uint8_t>& bytes, std::uint32_t value) {
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8U) & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16U) & 0xFFU));
    bytes.push_back(static_cast<std::uint8_t>((value >> 24U) & 0xFFU));
}

} // namespace

const char* import_patch_error_name(ImportPatchError error) noexcept {
    switch (error) {
    case ImportPatchError::None: return "none";
    case ImportPatchError::InvalidPlan: return "invalid-plan";
    case ImportPatchError::InvalidConfiguration: return "invalid-configuration";
    case ImportPatchError::UnresolvedStrongImport: return "unresolved-strong-import";
    case ImportPatchError::UnresolvedVariableImport: return "unresolved-variable-import";
    case ImportPatchError::UnsupportedVariableImport: return "unsupported-variable-import";
    case ImportPatchError::UnsupportedVariableRelocation: return "unsupported-variable-relocation";
    case ImportPatchError::TooManyPatches: return "too-many-patches";
    case ImportPatchError::InvalidStubAddress: return "invalid-stub-address";
    case ImportPatchError::InvalidTargetAddress: return "invalid-target-address";
    case ImportPatchError::InvalidVariableAddress: return "invalid-variable-address";
    case ImportPatchError::OverlappingPatches: return "overlapping-patches";
    case ImportPatchError::MemoryAccessFailure: return "memory-access-failure";
    case ImportPatchError::TemporaryWriteEnableFailed: return "temporary-write-enable-failed";
    case ImportPatchError::PermissionRestoreFailed: return "permission-restore-failed";
    case ImportPatchError::OutOfMemory: return "out-of-memory";
    case ImportPatchError::RollbackFailed: return "rollback-failed";
    }
    return "unknown";
}

ImportPatchResult SceImportPatcher::apply(
    VirtualMemory& memory, const ModuleResolveResult& plan,
    ImportPatchConfig config, const SceHleRegistry* hle_registry) {
    if (plan.error != ModuleLinkError::None) {
        return failure(ImportPatchError::InvalidPlan,
                       "Cannot patch imports because the NID resolver returned an error");
    }
    if (config.maximum_function_patches == 0U ||
        config.maximum_variable_relocations == 0U) {
        return failure(ImportPatchError::InvalidConfiguration,
                       "Function and variable relocation limits must be non-zero");
    }

    try {
        std::vector<FunctionBinding> functions;
        std::vector<VariableBinding> variables;
        functions.reserve(plan.resolved.size() + plan.unresolved.size());

        std::size_t relocation_count = 0U;
        for (const ResolvedSymbolImport& resolved : plan.resolved) {
            if (resolved.kind == ImportedSymbolKind::Function) {
                functions.push_back({resolved.importing_entry_address,
                                     resolved.symbol_nid, resolved.target_address, 0U});
            } else {
                if (resolved.target_address == 0U) {
                    return failure(ImportPatchError::InvalidVariableAddress,
                                   "Resolved variable import has a zero target address");
                }
                relocation_count += resolved.variable_relocations.size();
                variables.push_back({resolved.target_address, resolved.symbol_nid,
                                      resolved.variable_relocations});
            }
        }

        ImportPatchResult result;
        for (const UnresolvedSymbolImport& unresolved : plan.unresolved) {
            if (unresolved.kind == ImportedSymbolKind::Function) {
                const auto token = hle_registry == nullptr ? std::nullopt :
                    hle_registry->find_function_token(
                        unresolved.library_nid, unresolved.library_name,
                        unresolved.library_version, unresolved.symbol_nid);
                if (token.has_value()) {
                    functions.push_back({unresolved.importing_entry_address,
                                         unresolved.symbol_nid, 0U, *token});
                    ++result.patched_hle_functions;
                } else if (unresolved.weak) {
                    ++result.skipped_weak_functions;
                } else {
                    return failure(ImportPatchError::UnresolvedStrongImport,
                                   "Strong function import has no guest provider or registered HLE implementation");
                }
            } else {
                const auto address = hle_registry == nullptr ? std::nullopt :
                    hle_registry->find_variable_address(
                        unresolved.library_nid, unresolved.library_name,
                        unresolved.library_version, unresolved.symbol_nid);
                if (!address.has_value()) {
                    return failure(ImportPatchError::UnresolvedVariableImport,
                                   "Variable import has no guest provider or registered HLE variable address");
                }
                relocation_count += unresolved.variable_relocations.size();
                variables.push_back({*address, unresolved.symbol_nid,
                                     unresolved.variable_relocations});
            }
        }

        if (functions.size() > config.maximum_function_patches ||
            relocation_count > config.maximum_variable_relocations) {
            return failure(ImportPatchError::TooManyPatches,
                           "The import plan exceeds the configured function or variable relocation limit");
        }

        std::vector<PreparedWrite> writes;
        writes.reserve(functions.size() + relocation_count);
        std::map<std::uint32_t, MappingProtection> mappings;

        const auto remember_mapping = [&](const AddressTranslation& translation) {
            auto writable = translation.permissions;
            writable.write = true;
            const auto [it, inserted] = mappings.emplace(
                translation.virtual_mapping_base,
                MappingProtection{translation.virtual_mapping_base,
                                  translation.mapping_size, translation.permissions, writable});
            if (!inserted &&
                (it->second.size != translation.mapping_size ||
                 it->second.original.read != translation.permissions.read ||
                 it->second.original.write != translation.permissions.write ||
                 it->second.original.execute != translation.permissions.execute ||
                 it->second.original.user_accessible != translation.permissions.user_accessible)) {
                throw std::runtime_error("A guest mapping reported inconsistent protection metadata");
            }
        };

        const auto snapshot = [&](std::uint32_t address, std::size_t width,
                                  MemoryAccess user_access) {
            PreparedWrite write;
            write.address = address;
            write.original.reserve(width);
            write.replacement.reserve(width);
            for (std::size_t byte = 0U; byte < width; ++byte) {
                const std::uint64_t current64 = static_cast<std::uint64_t>(address) + byte;
                if (current64 > std::numeric_limits<std::uint32_t>::max()) {
                    throw std::out_of_range("Guest patch range wraps the address space");
                }
                const std::uint32_t current = static_cast<std::uint32_t>(current64);
                const AddressTranslation translation =
                    memory.translate(current, user_access, MemoryPrivilege::User);
                remember_mapping(translation);
                write.original.push_back(memory.read8(current, MemoryPrivilege::Kernel));
            }
            return write;
        };

        // Preflight all function stubs and all variable targets before changing a
        // single guest byte or page permission.
        for (const FunctionBinding& binding : functions) {
            const std::uint32_t site = binding.site;
            if ((site & 3U) != 0U ||
                site > std::numeric_limits<std::uint32_t>::max() - 11U) {
                return failure(ImportPatchError::InvalidStubAddress,
                               "Function stub is unaligned or overflows the guest address space");
            }

            PreparedWrite write = snapshot(site, 12U, MemoryAccess::Execute);
            write.replacement.reserve(12U);

            if (binding.hle_token != 0U) {
                if (binding.hle_token > 0x00FFFFFFU) {
                    return failure(ImportPatchError::InvalidPlan,
                                   "HLE dispatch token does not fit the ARM SVC immediate field");
                }
                append_le32(write.replacement, 0xEF000000U | binding.hle_token);
                append_le32(write.replacement, 0xE1A0F00EU); // MOV PC, LR
                append_le32(write.replacement, binding.symbol_nid); // diagnostic NID
            } else {
                if (binding.target == 0U) {
                    return failure(ImportPatchError::InvalidTargetAddress,
                                   "Resolved function target cannot be address zero");
                }
                const bool thumb_target = (binding.target & 1U) != 0U;
                const std::uint32_t target = binding.target & ~1U;
                if ((!thumb_target && (target & 3U) != 0U) ||
                    (thumb_target && (target & 1U) != 0U)) {
                    return failure(ImportPatchError::InvalidTargetAddress,
                                   "Resolved function target has invalid ARM or Thumb alignment");
                }
                const std::size_t instruction_width = thumb_target ? 2U : 4U;
                for (std::size_t byte = 0U; byte < instruction_width; ++byte) {
                    const std::uint64_t current64 = static_cast<std::uint64_t>(target) + byte;
                    if (current64 > std::numeric_limits<std::uint32_t>::max()) {
                        return failure(ImportPatchError::InvalidTargetAddress,
                                       "Function target instruction crosses the guest address limit");
                    }
                    (void)memory.translate(static_cast<std::uint32_t>(current64),
                                           MemoryAccess::Execute, MemoryPrivilege::User);
                }
                const std::uint16_t low = static_cast<std::uint16_t>(binding.target & 0xFFFFU);
                const std::uint16_t high = static_cast<std::uint16_t>(binding.target >> 16U);
                append_le32(write.replacement, encode_movw_ip(low));
                append_le32(write.replacement, encode_movt_ip(high));
                append_le32(write.replacement, 0xE12FFF1CU); // BX ip
            }
            writes.push_back(std::move(write));
        }

        for (const VariableBinding& binding : variables) {
            try {
                (void)memory.translate(binding.target, MemoryAccess::Read, MemoryPrivilege::User);
            } catch (const std::exception& error) {
                return failure(ImportPatchError::InvalidVariableAddress,
                               std::string("Variable target is not readable by the user process: ") + error.what());
            }

            for (const SceVariableRelocation& relocation : binding.relocations) {
                const std::uint8_t width = relocation_width(relocation.code);
                if (width == 0xFFU) {
                    return failure(ImportPatchError::UnsupportedVariableRelocation,
                                   "Import plan contains an unsupported variable relocation code");
                }
                if (width == 0U) continue;
                if ((width == 4U && (relocation.patch_address & 3U) != 0U) ||
                    relocation.patch_address >
                        std::numeric_limits<std::uint32_t>::max() - (width - 1U)) {
                    return failure(ImportPatchError::InvalidVariableAddress,
                                   "Variable relocation target is unaligned or overflows guest memory");
                }

                PreparedWrite write = snapshot(relocation.patch_address, width,
                                               MemoryAccess::Read);
                std::uint32_t value = binding.target + relocation.addend;
                if (relocation.code == 3U || relocation.code == 41U) {
                    value -= relocation.patch_address;
                } else if (relocation.code == 42U) {
                    const std::uint32_t original = read_le32(write.original);
                    value = (original & 0x80000000U) |
                        ((value - relocation.patch_address) & 0x7FFFFFFFU);
                }

                if (width == 1U) {
                    write.replacement.push_back(static_cast<std::uint8_t>(value & 0xFFU));
                } else {
                    append_le32(write.replacement, value);
                }
                writes.push_back(std::move(write));
                ++result.patched_variables;
            }
        }

        std::sort(writes.begin(), writes.end(),
                  [](const PreparedWrite& left, const PreparedWrite& right) {
                      return left.address < right.address;
                  });
        std::uint64_t previous_end = 0U;
        bool has_previous = false;
        for (const PreparedWrite& write : writes) {
            const std::uint64_t end =
                static_cast<std::uint64_t>(write.address) + write.replacement.size();
            if (has_previous && static_cast<std::uint64_t>(write.address) < previous_end) {
                return failure(ImportPatchError::OverlappingPatches,
                               "Two import patches overlap in guest memory");
            }
            previous_end = end;
            has_previous = true;
        }

        // Make every affected mapping writable before the first guest write.
        for (const auto& [base, mapping] : mappings) {
            (void)base;
            try {
                memory.protect(mapping.base, mapping.size, mapping.writable);
            } catch (const std::exception& error) {
                bool restored = true;
                for (auto it = mappings.rbegin(); it != mappings.rend(); ++it) {
                    try {
                        memory.protect(it->second.base, it->second.size,
                                       it->second.original);
                    } catch (...) {
                        restored = false;
                    }
                }
                if (!restored) {
                    return failure(ImportPatchError::RollbackFailed,
                                   "Write-enable failed and original mapping permissions could not all be restored");
                }
                return failure(ImportPatchError::TemporaryWriteEnableFailed,
                               std::string("Could not temporarily enable writes for import data: ") +
                                   error.what());
            }
        }

        const auto rollback_all = [&]() noexcept {
            bool restored = true;
            for (const auto& [base, mapping] : mappings) {
                (void)base;
                try {
                    memory.protect(mapping.base, mapping.size, mapping.writable);
                } catch (...) {
                    restored = false;
                }
            }
            for (auto write = writes.rbegin(); write != writes.rend(); ++write) {
                for (std::size_t byte = write->original.size(); byte > 0U; --byte) {
                    try {
                        memory.write8(write->address + static_cast<std::uint32_t>(byte - 1U),
                                      write->original[byte - 1U], MemoryPrivilege::Kernel);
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
            for (const PreparedWrite& write : writes) {
                for (std::size_t byte = 0U; byte < write.replacement.size(); ++byte) {
                    memory.write8(write.address + static_cast<std::uint32_t>(byte),
                                  write.replacement[byte], MemoryPrivilege::Kernel);
                }
            }
        } catch (const std::exception& error) {
            if (!rollback_all()) {
                return failure(ImportPatchError::RollbackFailed,
                               std::string("Import write failed and rollback was incomplete: ") + error.what());
            }
            return failure(ImportPatchError::MemoryAccessFailure,
                           std::string("Import write failed; original bytes and permissions restored: ") + error.what());
        } catch (...) {
            if (!rollback_all()) {
                return failure(ImportPatchError::RollbackFailed,
                               "Import write failed and rollback was incomplete");
            }
            return failure(ImportPatchError::MemoryAccessFailure,
                           "Import write failed; original bytes and permissions restored");
        }

        try {
            for (auto it = mappings.rbegin(); it != mappings.rend(); ++it) {
                memory.protect(it->second.base, it->second.size, it->second.original);
            }
        } catch (const std::exception& error) {
            if (!rollback_all()) {
                return failure(ImportPatchError::RollbackFailed,
                               std::string("Mapping permission restore failed and rollback was incomplete: ") + error.what());
            }
            return failure(ImportPatchError::PermissionRestoreFailed,
                           std::string("Mapping permission restore failed; original bytes restored: ") + error.what());
        } catch (...) {
            if (!rollback_all()) {
                return failure(ImportPatchError::RollbackFailed,
                               "Mapping permission restore failed and rollback was incomplete");
            }
            return failure(ImportPatchError::PermissionRestoreFailed,
                           "Mapping permission restore failed; original bytes restored");
        }

        result.patched_functions = functions.size() - result.patched_hle_functions;
        return result;
    } catch (const std::bad_alloc&) {
        return failure(ImportPatchError::OutOfMemory,
                       "Host allocation failed while preparing the import patch transaction");
    } catch (const std::exception& error) {
        return failure(ImportPatchError::InvalidPlan, error.what());
    } catch (...) {
        return failure(ImportPatchError::InvalidPlan,
                       "An unexpected host exception occurred while preparing import patches");
    }
}

} // namespace vitabru::armv7
