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
enum class HleRegistryError : std::uint8_t { None, InvalidInput, DuplicateFunction, DuplicateVariable, DispatchTokenExhausted, OutOfMemory };
struct HleRegistrationResult { HleRegistryError error{HleRegistryError::None}; std::string message{}; std::uint32_t dispatch_token{}; [[nodiscard]] explicit operator bool() const noexcept { return error == HleRegistryError::None; } };
enum class HleDispatchError : std::uint8_t { None, NotSupervisorCall, InvalidTrapInstruction, UnknownDispatchToken, HandlerFailure, ExceptionReturnFailed };
struct HleDispatchResult { HleDispatchError error{HleDispatchError::None}; std::string message{}; bool handled{false}; std::uint32_t dispatch_token{}; std::int32_t return_value{}; [[nodiscard]] explicit operator bool() const noexcept { return error == HleDispatchError::None && handled; } };

// Guest AAPCS32 call context. Return values are staged until the callback succeeds.
struct HleCallContext final {
    const Armv7Cpu& cpu;
    VirtualMemory& memory;
    std::uint32_t thread_id{};
    std::uint32_t process_id{};
    bool return_value_explicit{false};
    bool return_value_is_64bit{false};
    std::uint32_t return_low{};
    std::uint32_t return_high{};
    [[nodiscard]] std::optional<std::uint32_t> argument_word(std::size_t index) const noexcept;
    void set_return_i32(std::int32_t value) noexcept;
    void set_return_u64(std::uint64_t value) noexcept;
};
class SceHleRegistry final {
public:
    using FunctionHandler = std::function<std::int32_t(const std::array<std::uint32_t,4U>&, VirtualMemory&)>;
    using ContextFunctionHandler = std::function<std::int32_t(HleCallContext&)>;
    [[nodiscard]] HleRegistrationResult register_function(std::uint32_t, std::string, std::uint16_t, std::uint32_t, FunctionHandler);
    [[nodiscard]] HleRegistrationResult register_context_function(std::uint32_t, std::string, std::uint16_t, std::uint32_t, ContextFunctionHandler);
    [[nodiscard]] HleRegistrationResult register_variable(std::uint32_t, std::string, std::uint16_t, std::uint32_t, std::uint32_t);
    [[nodiscard]] std::optional<std::uint32_t> find_function_token(std::uint32_t, const std::string&, std::uint16_t, std::uint32_t) const noexcept;
    [[nodiscard]] std::optional<std::uint32_t> find_variable_address(std::uint32_t, const std::string&, std::uint16_t, std::uint32_t) const noexcept;
    [[nodiscard]] HleDispatchResult dispatch(Armv7Cpu&, VirtualMemory&, const StepResult&, std::uint32_t, std::uint32_t) const;
    [[nodiscard]] HleDispatchResult dispatch(Armv7Cpu& cpu, VirtualMemory& memory, const StepResult& step) const {
        return dispatch(cpu, memory, step, 0U, 0U);
    }
    [[nodiscard]] std::size_t function_count() const noexcept { return functions_by_token_.size(); }
    [[nodiscard]] std::size_t variable_count() const noexcept { return variables_.size(); }
private:
    using Key = std::tuple<std::uint32_t,std::string,std::uint16_t,std::uint32_t>;
    struct FunctionEntry { Key key{}; ContextFunctionHandler handler{}; };
    std::map<Key,std::uint32_t> function_tokens_{};
    std::map<std::uint32_t,FunctionEntry> functions_by_token_{};
    std::map<Key,std::uint32_t> variables_{};
    std::uint32_t next_dispatch_token_{1U};
};
[[nodiscard]] const char* hle_registry_error_name(HleRegistryError) noexcept;
[[nodiscard]] const char* hle_dispatch_error_name(HleDispatchError) noexcept;
} // namespace vitabru::armv7
