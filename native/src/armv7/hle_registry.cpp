#include "vitabru/armv7/hle_registry.hpp"

#include <limits>
#include <new>
#include <utility>

namespace vitabru::armv7 {
namespace {

[[nodiscard]] HleRegistrationResult registration_failure(
    HleRegistryError error, std::string message) {
    HleRegistrationResult result;
    result.error = error;
    result.message = std::move(message);
    return result;
}

[[nodiscard]] HleDispatchResult dispatch_failure(
    HleDispatchError error, std::string message) {
    HleDispatchResult result;
    result.error = error;
    result.message = std::move(message);
    return result;
}

} // namespace

const char* hle_registry_error_name(HleRegistryError error) noexcept {
    switch (error) {
    case HleRegistryError::None: return "none";
    case HleRegistryError::InvalidInput: return "invalid-input";
    case HleRegistryError::DuplicateFunction: return "duplicate-function";
    case HleRegistryError::DuplicateVariable: return "duplicate-variable";
    case HleRegistryError::DispatchTokenExhausted: return "dispatch-token-exhausted";
    case HleRegistryError::OutOfMemory: return "out-of-memory";
    }
    return "unknown";
}

const char* hle_dispatch_error_name(HleDispatchError error) noexcept {
    switch (error) {
    case HleDispatchError::None: return "none";
    case HleDispatchError::NotSupervisorCall: return "not-supervisor-call";
    case HleDispatchError::InvalidTrapInstruction: return "invalid-trap-instruction";
    case HleDispatchError::UnknownDispatchToken: return "unknown-dispatch-token";
    case HleDispatchError::HandlerFailure: return "handler-failure";
    case HleDispatchError::ExceptionReturnFailed: return "exception-return-failed";
    }
    return "unknown";
}

HleRegistrationResult SceHleRegistry::register_function(
    std::uint32_t library_nid, std::string library_name, std::uint16_t library_version,
    std::uint32_t function_nid, FunctionHandler handler) {
    if (library_nid == 0U || library_name.empty() || library_version == 0U ||
        function_nid == 0U || !handler) {
        return registration_failure(HleRegistryError::InvalidInput,
                                    "HLE function registration requires a library identity, version, NID and handler");
    }
    try {
        FunctionKey key{library_nid, std::move(library_name), library_version, function_nid};
        if (function_tokens_.contains(key)) {
            return registration_failure(HleRegistryError::DuplicateFunction,
                                        "The same HLE library/version/function NID is already registered");
        }
        if (next_dispatch_token_ == 0U || next_dispatch_token_ > 0x00FFFFFFU) {
            return registration_failure(HleRegistryError::DispatchTokenExhausted,
                                        "The ARM SVC dispatch-token space is exhausted");
        }

        const std::uint32_t token = next_dispatch_token_++;
        FunctionEntry entry{key, std::move(handler)};
        functions_by_token_.emplace(token, std::move(entry));
        function_tokens_.emplace(std::move(key), token);

        HleRegistrationResult result;
        result.dispatch_token = token;
        return result;
    } catch (const std::bad_alloc&) {
        return registration_failure(HleRegistryError::OutOfMemory,
                                    "Host allocation failed while registering an HLE function");
    } catch (const std::exception& error) {
        return registration_failure(HleRegistryError::InvalidInput, error.what());
    }
}

HleRegistrationResult SceHleRegistry::register_variable(
    std::uint32_t library_nid, std::string library_name, std::uint16_t library_version,
    std::uint32_t variable_nid, std::uint32_t guest_address) {
    if (library_nid == 0U || library_name.empty() || library_version == 0U ||
        variable_nid == 0U || guest_address == 0U) {
        return registration_failure(HleRegistryError::InvalidInput,
                                    "HLE variable registration requires a library identity, version, NID and non-zero guest address");
    }
    try {
        VariableKey key{library_nid, std::move(library_name), library_version, variable_nid};
        if (variables_.contains(key)) {
            return registration_failure(HleRegistryError::DuplicateVariable,
                                        "The same HLE library/version/variable NID is already registered");
        }
        variables_.emplace(std::move(key), guest_address);
        return {};
    } catch (const std::bad_alloc&) {
        return registration_failure(HleRegistryError::OutOfMemory,
                                    "Host allocation failed while registering an HLE variable");
    } catch (const std::exception& error) {
        return registration_failure(HleRegistryError::InvalidInput, error.what());
    }
}

std::optional<std::uint32_t> SceHleRegistry::find_function_token(
    std::uint32_t library_nid, const std::string& library_name,
    std::uint16_t minimum_version, std::uint32_t function_nid) const noexcept {
    const std::uint32_t* best_token = nullptr;
    std::uint16_t best_version = 0U;
    for (const auto& [key, token] : function_tokens_) {
        const auto& [candidate_library, candidate_name, candidate_version, candidate_nid] = key;
        if (candidate_library != library_nid || candidate_name != library_name ||
            candidate_nid != function_nid || candidate_version < minimum_version) {
            continue;
        }
        if (best_token == nullptr || candidate_version > best_version) {
            best_token = &token;
            best_version = candidate_version;
        } else if (candidate_version == best_version) {
            return std::nullopt;
        }
    }
    return best_token == nullptr ? std::nullopt : std::optional<std::uint32_t>{*best_token};
}

std::optional<std::uint32_t> SceHleRegistry::find_variable_address(
    std::uint32_t library_nid, const std::string& library_name,
    std::uint16_t minimum_version, std::uint32_t variable_nid) const noexcept {
    const std::uint32_t* best_address = nullptr;
    std::uint16_t best_version = 0U;
    for (const auto& [key, address] : variables_) {
        const auto& [candidate_library, candidate_name, candidate_version, candidate_nid] = key;
        if (candidate_library != library_nid || candidate_name != library_name ||
            candidate_nid != variable_nid || candidate_version < minimum_version) {
            continue;
        }
        if (best_address == nullptr || candidate_version > best_version) {
            best_address = &address;
            best_version = candidate_version;
        } else if (candidate_version == best_version) {
            return std::nullopt;
        }
    }
    return best_address == nullptr ? std::nullopt : std::optional<std::uint32_t>{*best_address};
}

HleDispatchResult SceHleRegistry::dispatch(
    Armv7Cpu& cpu, VirtualMemory& memory, const StepResult& step_result) const {
    if (step_result.status != StepStatus::ExceptionTaken ||
        step_result.exception != CpuException::SupervisorCall) {
        return dispatch_failure(HleDispatchError::NotSupervisorCall,
                                "HLE dispatch requires a SupervisorCall StepResult");
    }
    if (step_result.instruction_size != 4U ||
        (step_result.opcode & 0xFF000000U) != 0xEF000000U ||
        cpu.mode() != CpuMode::Supervisor) {
        return dispatch_failure(HleDispatchError::InvalidTrapInstruction,
                                "HLE function traps must be ARM-state SVC instructions entered in Supervisor mode");
    }

    const std::uint32_t token = step_result.opcode & 0x00FFFFFFU;
    const auto found = functions_by_token_.find(token);
    if (token == 0U || found == functions_by_token_.end()) {
        return dispatch_failure(HleDispatchError::UnknownDispatchToken,
                                "The SVC dispatch token is not registered");
    }

    HleDispatchResult result;
    result.handled = true;
    result.dispatch_token = token;
    const auto& handler = found->second.handler;
    const std::array<std::uint32_t, 4U> arguments{
        cpu.register_value(0U), cpu.register_value(1U),
        cpu.register_value(2U), cpu.register_value(3U)
    };
    try {
        result.return_value = handler(arguments, memory);
    } catch (const std::exception& error) {
        result.error = HleDispatchError::HandlerFailure;
        result.message = error.what();
        result.return_value = -1;
    } catch (...) {
        result.error = HleDispatchError::HandlerFailure;
        result.message = "HLE handler threw a non-standard exception";
        result.return_value = -1;
    }
    cpu.set_register(0U, static_cast<std::uint32_t>(result.return_value));

    if (!cpu.exception_return()) {
        result.error = HleDispatchError::ExceptionReturnFailed;
        result.message = "The CPU could not restore the saved CPSR/LR after the HLE callback";
        result.handled = false;
        return result;
    }
    return result;
}

} // namespace vitabru::armv7
