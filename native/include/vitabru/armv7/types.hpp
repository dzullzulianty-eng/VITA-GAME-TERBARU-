#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace vitabru::armv7 {

enum class CpuMode : std::uint8_t {
    User = 0x10, Fiq = 0x11, Irq = 0x12, Supervisor = 0x13,
    Abort = 0x17, Undefined = 0x1B, System = 0x1F,
};

enum class CpuException : std::uint8_t {
    None, UndefinedInstruction, SupervisorCall, PrefetchAbort, DataAbort, Irq, Fiq
};

enum class StepStatus : std::uint8_t { Executed, ConditionFailed, ExceptionTaken };

struct StepResult {
    StepStatus status{StepStatus::Executed};
    CpuException exception{CpuException::None};
    std::uint32_t instruction_address{0};
    std::uint32_t opcode{0};
    std::uint8_t instruction_size{0};
    std::uint8_t cycles{1};
    std::string detail{};
};

struct CpuConfig {
    std::uint32_t vector_base{0};
    bool strict_alignment{false};
    bool enable_thumb{true};
    // Feature availability only; CPACR access control remains unimplemented until CP15.
    bool enable_vfp{true};
    // Advanced SIMD availability; NEON shares VFP extension enable state.
    bool enable_neon{true};
};

namespace cpsr {
inline constexpr std::uint32_t ModeMask = 0x0000001FU;
inline constexpr std::uint32_t T = 1U << 5U;
inline constexpr std::uint32_t F = 1U << 6U;
inline constexpr std::uint32_t I = 1U << 7U;
inline constexpr std::uint32_t A = 1U << 8U;
inline constexpr std::uint32_t E = 1U << 9U;
inline constexpr std::uint32_t ITLowMask = 0x0000FC00U;
inline constexpr std::uint32_t GE = 0x000F0000U;
inline constexpr std::uint32_t ITHighMask = 0x06000000U;
inline constexpr std::uint32_t Q = 1U << 27U;
inline constexpr std::uint32_t V = 1U << 28U;
inline constexpr std::uint32_t C = 1U << 29U;
inline constexpr std::uint32_t Z = 1U << 30U;
inline constexpr std::uint32_t N = 1U << 31U;
inline constexpr std::uint32_t NZCV = N | Z | C | V;
inline constexpr std::uint32_t ITMask = ITLowMask | ITHighMask;
}

[[nodiscard]] constexpr bool is_valid_mode(CpuMode mode) noexcept {
    switch (mode) {
    case CpuMode::User: case CpuMode::Fiq: case CpuMode::Irq:
    case CpuMode::Supervisor: case CpuMode::Abort:
    case CpuMode::Undefined: case CpuMode::System: return true;
    }
    return false;
}

[[nodiscard]] constexpr std::uint32_t mode_bits(CpuMode mode) noexcept {
    return static_cast<std::uint32_t>(mode) & cpsr::ModeMask;
}

[[nodiscard]] inline std::optional<CpuMode> decode_mode(std::uint32_t value) noexcept {
    const auto mode = static_cast<CpuMode>(value & cpsr::ModeMask);
    return is_valid_mode(mode) ? std::optional<CpuMode>{mode} : std::nullopt;
}

[[nodiscard]] constexpr const char* exception_name(CpuException exception) noexcept {
    switch (exception) {
    case CpuException::None: return "none";
    case CpuException::UndefinedInstruction: return "undefined instruction";
    case CpuException::SupervisorCall: return "supervisor call";
    case CpuException::PrefetchAbort: return "prefetch abort";
    case CpuException::DataAbort: return "data abort";
    case CpuException::Irq: return "IRQ";
    case CpuException::Fiq: return "FIQ";
    }
    return "unknown";
}

} // namespace vitabru::armv7
