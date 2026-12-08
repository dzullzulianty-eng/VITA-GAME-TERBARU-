#pragma once

#include "vitabru/armv7/cpu.hpp"
#include "vitabru/armv7/module_linker.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>

namespace vitabru::armv7 {

enum class HleRegistryError : std::uint8_t {
    None,
    InvalidInput,
    DuplicateFunction,
    DuplicateVariable,
    DispatchTokenExhausted,
    OutOfMemory,
};

struct HleRegistrationResult {
    HleRegistryError error{HleRegistryError::None};
    std::string message{};
    std::uint32_t dispatch_token{};

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == HleRegistryError::None;
    }
};

enum class HleDispatchError : std::uint8_t {
    None,
    NotSupervisorCall,
    InvalidTrapInstruction,
    UnknownDispatchToken,
    HandlerFailure,
    ExceptionReturnFailed,
};

struct HleDispatchResult {
    HleDispatchError error{HleDispatchError::None};
    std::string message{};
    bool handled{false};
    std::uint32_t dispatch_token{};
    std::int32_t return_value{};

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == HleDispatchError::None && handled;
    }
};

// This registry is intentionally empty by default. A firmware/system-module provider
// must register only NIDs for which it has a real implementation and verified ABI.
class SceHleRegistry final {
public:
    using FunctionHandler = std::function<std::int32_t(
        const std::array<std::uint32_t, 4U>& arguments, VirtualMemory& memory)>;

    [[nodiscard]] HleRegistrationResult register_function(
        std::uint32_t library_nid, std::string library_name, std::uint16_t library_version,
        std::uint32_t function_nid, FunctionHandler handler);

    [[nodiscard]] HleRegistrationResult register_variable(
        std::uint32_t library_nid, std::string library_name, std::uint16_t library_version,
        std::uint32_t variable_nid, std::uint32_t guest_address);

    [[nodiscard]] std::optional<std::uint32_t> find_function_token(
        std::uint32_t library_nid, const std::string& library_name,
        std::uint16_t minimum_version, std::uint32_t function_nid) const noexcept;

    [[nodiscard]] std::optional<std::uint32_t> find_variable_address(
        std::uint32_t library_nid, const std::string& library_name,
        std::uint16_t minimum_version, std::uint32_t variable_nid) const noexcept;

    // Called by the host after Armv7Cpu::step() returns SupervisorCall. The
    // registered callback runs while the CPU is in SVC mode; exception_return()
    // then resumes the guest at the instruction following the SVC trap.
    [[nodiscard]] HleDispatchResult dispatch(
        Armv7Cpu& cpu, VirtualMemory& memory, const StepResult& step_result) const;

    [[nodiscard]] std::size_t function_count() const noexcept { return functions_by_token_.size(); }
    [[nodiscard]] std::size_t variable_count() const noexcept { return variables_.size(); }

private:
    using FunctionKey = std::tuple<std::uint32_t, std::string, std::uint16_t, std::uint32_t>;
    using VariableKey = std::tuple<std::uint32_t, std::string, std::uint16_t, std::uint32_t>;

    struct FunctionEntry {
        FunctionKey key{};
        FunctionHandler handler{};
    };

    std::map<FunctionKey, std::uint32_t> function_tokens_{};
    std::map<std::uint32_t, FunctionEntry> functions_by_token_{};
    std::map<VariableKey, std::uint32_t> variables_{};
    std::uint32_t next_dispatch_token_{1U};
};

[[nodiscard]] const char* hle_registry_error_name(HleRegistryError error) noexcept;
[[nodiscard]] const char* hle_dispatch_error_name(HleDispatchError error) noexcept;

} // namespace vitabru::armv7
