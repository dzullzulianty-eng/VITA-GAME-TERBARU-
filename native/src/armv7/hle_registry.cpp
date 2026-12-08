#include "vitabru/armv7/hle_registry.hpp"

#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace vitabru::armv7 {
namespace {

HleRegistrationResult registration_failure(HleRegistryError error, std::string message) {
    HleRegistrationResult result;
    result.error = error;
    result.message = std::move(message);
    return result;
}

HleDispatchResult dispatch_failure(HleDispatchError error, std::string message) {
    HleDispatchResult result;
    result.error = error;
    result.message = std::move(message);
    return result;
}

} // namespace

std::optional<std::uint32_t> HleCallContext::argument_word(std::size_t index) const noexcept {
    try {
        if (index < 4U) {
            return cpu.register_value(static_cast<unsigned>(index));
        }

        const std::uint64_t word_index = static_cast<std::uint64_t>(index - 4U);
        if (word_index > std::numeric_limits<std::uint64_t>::max() / 4U) {
            return std::nullopt;
        }

        const std::uint64_t stack_pointer = cpu.user_register_value(13U);
        if ((stack_pointer & 3U) != 0U) return std::nullopt;

        constexpr std::uint64_t kAddressSpaceEnd = std::uint64_t{1} << 32U;
        constexpr std::uint64_t kWordSize = sizeof(std::uint32_t);
        if (stack_pointer > kAddressSpaceEnd - kWordSize) return std::nullopt;

        const std::uint64_t maximum_offset =
            kAddressSpaceEnd - kWordSize - stack_pointer;
        if (word_index > maximum_offset / kWordSize) return std::nullopt;

        // The bounds check above proves both operations stay inside the guest
        // address space and cannot wrap a host uint64_t.
        const std::uint64_t address = stack_pointer + word_index * kWordSize;
        return memory.read32(static_cast<std::uint32_t>(address), MemoryPrivilege::User);
    } catch (...) {
        return std::nullopt;
    }
}

void HleCallContext::set_return_i32(std::int32_t value) noexcept {
    return_low = static_cast<std::uint32_t>(value);
    return_high = 0U;
    return_value_is_64bit = false;
    return_value_explicit = true;
}

void HleCallContext::set_return_u64(std::uint64_t value) noexcept {
    return_low = static_cast<std::uint32_t>(value);
    return_high = static_cast<std::uint32_t>(value >> 32U);
    return_value_is_64bit = true;
    return_value_explicit = true;
}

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
    std::uint32_t library_nid,
    std::string library_name,
    std::uint16_t library_version,
    std::uint32_t function_nid,
    FunctionHandler handler) {
    if (!handler) {
        return registration_failure(HleRegistryError::InvalidInput, "HLE function handler is empty");
    }

    return register_context_function(
        library_nid, std::move(library_name), library_version, function_nid,
        [handler = std::move(handler)](HleCallContext& context) {
            const std::array<std::uint32_t, 4U> arguments{
                context.cpu.register_value(0U),
                context.cpu.register_value(1U),
                context.cpu.register_value(2U),
                context.cpu.register_value(3U)
            };
            return handler(arguments, context.memory);
        });
}

HleRegistrationResult SceHleRegistry::register_context_function(
    std::uint32_t library_nid,
    std::string library_name,
    std::uint16_t library_version,
    std::uint32_t function_nid,
    ContextFunctionHandler handler) {
    if (library_nid == 0U || library_name.empty() || library_version == 0U ||
        function_nid == 0U || !handler) {
        return registration_failure(
            HleRegistryError::InvalidInput,
            "HLE function requires library identity, version, NID and handler");
    }

    try {
        Key key{library_nid, std::move(library_name), library_version, function_nid};
        if (function_tokens_.contains(key)) {
            return registration_failure(HleRegistryError::DuplicateFunction,
                                        "HLE function already registered");
        }
        if (next_dispatch_token_ == 0U || next_dispatch_token_ > 0x00FFFFFFU) {
            return registration_failure(HleRegistryError::DispatchTokenExhausted,
                                        "SVC token space exhausted");
        }

        const std::uint32_t token = next_dispatch_token_++;
        const auto [it, inserted] = function_tokens_.emplace(key, token);
        if (!inserted) {
            return registration_failure(HleRegistryError::DuplicateFunction,
                                        "Duplicate HLE function");
        }

        try {
            functions_by_token_.emplace(token, FunctionEntry{std::move(key), std::move(handler)});
        } catch (...) {
            function_tokens_.erase(it);
            throw;
        }

        HleRegistrationResult result;
        result.dispatch_token = token;
        return result;
    } catch (const std::bad_alloc&) {
        return registration_failure(HleRegistryError::OutOfMemory,
                                    "Host allocation failed registering HLE function");
    } catch (const std::exception& error) {
        return registration_failure(HleRegistryError::InvalidInput, error.what());
    }
}

HleRegistrationResult SceHleRegistry::register_variable(
    std::uint32_t library_nid,
    std::string library_name,
    std::uint16_t library_version,
    std::uint32_t variable_nid,
    std::uint32_t guest_address) {
    if (library_nid == 0U || library_name.empty() || library_version == 0U ||
        variable_nid == 0U || guest_address == 0U) {
        return registration_failure(
            HleRegistryError::InvalidInput,
            "HLE variable requires identity, version, NID and guest address");
    }

    try {
        Key key{library_nid, std::move(library_name), library_version, variable_nid};
        if (variables_.contains(key)) {
            return registration_failure(HleRegistryError::DuplicateVariable,
                                        "HLE variable already registered");
        }
        variables_.emplace(std::move(key), guest_address);
        return {};
    } catch (const std::bad_alloc&) {
        return registration_failure(HleRegistryError::OutOfMemory,
                                    "Host allocation failed registering HLE variable");
    } catch (const std::exception& error) {
        return registration_failure(HleRegistryError::InvalidInput, error.what());
    }
}

std::optional<std::uint32_t> SceHleRegistry::find_function_token(
    std::uint32_t library_nid,
    const std::string& library_name,
    std::uint16_t minimum_version,
    std::uint32_t function_nid) const noexcept {
    std::optional<std::uint32_t> best;
    std::uint16_t best_version = 0U;

    for (const auto& [key, token] : function_tokens_) {
        const auto& [candidate_library_nid, candidate_name, version, symbol_nid] = key;
        if (candidate_library_nid != library_nid || candidate_name != library_name ||
            symbol_nid != function_nid || version < minimum_version) {
            continue;
        }

        if (!best || version > best_version) {
            best = token;
            best_version = version;
        } else if (version == best_version) {
            return std::nullopt;
        }
    }
    return best;
}

std::optional<std::uint32_t> SceHleRegistry::find_variable_address(
    std::uint32_t library_nid,
    const std::string& library_name,
    std::uint16_t minimum_version,
    std::uint32_t variable_nid) const noexcept {
    std::optional<std::uint32_t> best;
    std::uint16_t best_version = 0U;

    for (const auto& [key, address] : variables_) {
        const auto& [candidate_library_nid, candidate_name, version, symbol_nid] = key;
        if (candidate_library_nid != library_nid || candidate_name != library_name ||
            symbol_nid != variable_nid || version < minimum_version) {
            continue;
        }

        if (!best || version > best_version) {
            best = address;
            best_version = version;
        } else if (version == best_version) {
            return std::nullopt;
        }
    }
    return best;
}

HleDispatchResult SceHleRegistry::dispatch(
    Armv7Cpu& cpu,
    VirtualMemory& memory,
    const StepResult& step,
    std::uint32_t thread_id,
    std::uint32_t process_id) const {
    if (step.status != StepStatus::ExceptionTaken ||
        step.exception != CpuException::SupervisorCall) {
        return dispatch_failure(HleDispatchError::NotSupervisorCall,
                                "Expected SupervisorCall StepResult");
    }

    if (step.instruction_size != 4U || (step.opcode & 0xFF000000U) != 0xEF000000U ||
        cpu.mode() != CpuMode::Supervisor) {
        return dispatch_failure(HleDispatchError::InvalidTrapInstruction,
                                "Trap must be ARM SVC in Supervisor mode");
    }

    const std::uint32_t token = step.opcode & 0x00FFFFFFU;
    const auto function = functions_by_token_.find(token);
    if (token == 0U || function == functions_by_token_.end()) {
        return dispatch_failure(HleDispatchError::UnknownDispatchToken,
                                "SVC token is not registered");
    }

    HleCallContext context{cpu, memory, thread_id, process_id};
    std::int32_t fallback_return = 0;
    try {
        fallback_return = function->second.handler(context);
    } catch (const std::exception& error) {
        return dispatch_failure(HleDispatchError::HandlerFailure,
                                 std::string("HLE callback failed: ") + error.what());
    } catch (...) {
        return dispatch_failure(HleDispatchError::HandlerFailure,
                                "HLE callback threw an unknown exception");
    }

    // Restore the guest mode/PC first. If exception return is invalid, no return
    // register is committed. R0/R1 are shared across User and Supervisor modes.
    if (!cpu.exception_return()) {
        return dispatch_failure(HleDispatchError::ExceptionReturnFailed,
                                "CPU failed to restore CPSR/LR");
    }

    const std::uint32_t low = context.return_value_explicit
        ? context.return_low : static_cast<std::uint32_t>(fallback_return);
    cpu.set_register(0U, low);
    if (context.return_value_explicit && context.return_value_is_64bit) {
        cpu.set_register(1U, context.return_high);
    }

    HleDispatchResult result;
    result.handled = true;
    result.dispatch_token = token;
    result.return_value = static_cast<std::int32_t>(low);
    return result;
}

} // namespace vitabru::armv7
