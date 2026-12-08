#pragma once

#include "vitabru/armv7/cpu.hpp"
#include "vitabru/armv7/module_linker.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <tuple>

namespace vitabru::armv7 {

enum class HleRegistryError : std::uint8_t {
    None, InvalidInput, DuplicateFunction, DuplicateVariable,
    DispatchTokenExhausted, OutOfMemory
};

struct HleRegistrationResult {
    HleRegistryError error{HleRegistryError::None};
    std::string message{};
    std::uint32_t dispatch_token{};
    [[nodiscard]] explicit operator bool() const noexcept { return error == HleRegistryError::None; }
};

enum class HleDispatchError : std::uint8_t {
    None, NotSupervisorCall, InvalidTrapInstruction, UnknownDispatchToken,
    HandlerFailure, ExceptionReturnFailed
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

// Provides the state which a guest AAPCS32 call can observe at an HLE boundary.
// The stack view is the banked User SP, not the Supervisor SP entered by SVC.
struct HleCallContext final {
    Armv7Cpu& cpu;
    VirtualMemory& memory;
    std::uint32_t thread_id{};
    std::uint32_t process_id{};
    bool return_value_explicit{false};

    [[nodiscard]] std::optional<std::uint32_t> argument_word(std::size_t index) const noexcept;
    void set_return_i32(std::int32_t value) const;
    void set_return_u64(std::uint64_t value) const;
};

class SceHleRegistry final {
public:
    using FunctionHandler =
        std::function<std::int32_t(const std::array<std::uint32_t, 4U>&, VirtualMemory&)>;
    using ContextFunctionHandler = std::function<std::int32_t(HleCallContext&)>;

    // Compatibility entry point for existing simple handlers.
    [[nodiscard]] HleRegistrationResult register_function(
        std::uint32_t library_nid, std::string library_name, std::uint16_t library_version,
        std::uint32_t function_nid, FunctionHandler handler);
    [[nodiscard]] HleRegistrationResult register_context_function(
        std::uint32_t library_nid, std::string library_name, std::uint16_t library_version,
        std::uint32_t function_nid, ContextFunctionHandler handler);
    [[nodiscard]] HleRegistrationResult register_variable(
        std::uint32_t library_nid, std::string library_name, std::uint16_t library_version,
        std::uint32_t variable_nid, std::uint32_t guest_address);

    [[nodiscard]] std::optional<std::uint32_t> find_function_token(
        std::uint32_t library_nid, const std::string& library_name,
        std::uint16_t minimum_version, std::uint32_t function_nid) const noexcept;
    [[nodiscard]] std::optional<std::uint32_t> find_variable_address(
        std::uint32_t library_nid, const std::string& library_name,
        std::uint16_t minimum_version, std::uint32_t variable_nid) const noexcept;

    [[nodiscard]] HleDispatchResult dispatch(
        Armv7Cpu& cpu, VirtualMemory& memory, const StepResult& step_result,
        std::uint32_t thread_id, std::uint32_t process_id) const;
    [[nodiscard]] HleDispatchResult dispatch(
        Armv7Cpu& cpu, VirtualMemory& memory, const StepResult& step_result) const {
        return dispatch(cpu, memory, step_result, 0U, 0U);
    }

    [[nodiscard]] std::size_t function_count() const noexcept { return functions_by_token_.size(); }
    [[nodiscard]] std::size_t variable_count() const noexcept { return variables_.size(); }

private:
    using Key = std::tuple<std::uint32_t, std::string, std::uint16_t, std::uint32_t>;
    struct FunctionEntry { Key key{}; ContextFunctionHandler handler{}; };

    std::map<Key, std::uint32_t> function_tokens_{};
    std::map<std::uint32_t, FunctionEntry> functions_by_token_{};
    std::map<Key, std::uint32_t> variables_{};
    std::uint32_t next_dispatch_token_{1U};
};

[[nodiscard]] const char* hle_registry_error_name(HleRegistryError error) noexcept;
[[nodiscard]] const char* hle_dispatch_error_name(HleDispatchError error) noexcept;

} // namespace vitabru::armv7
