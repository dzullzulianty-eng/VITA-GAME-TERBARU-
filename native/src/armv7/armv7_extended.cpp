#include "vitabru/armv7/cpu.hpp"

#include <bit>
#include <cstdint>
#include <limits>
#include <optional>

namespace vitabru::armv7 {

std::optional<StepStatus> Armv7Cpu::execute_arm_extended(
    std::uint32_t opcode, std::uint32_t current_address, StepResult& result) {
    const std::uint8_t condition = static_cast<std::uint8_t>(opcode >> 28U);
    if (condition == 0xFU) return std::nullopt;
    if (!condition_passed(condition, cpsr_)) return StepStatus::ConditionFailed;

    const auto undefined = [this, current_address, &result]() {
        raise_undefined(current_address);
        result.exception = CpuException::UndefinedInstruction;
        result.detail = "Unsupported or architecturally invalid A32 extension instruction";
        return StepStatus::ExceptionTaken;
    };

    // CLZ Rd, Rm.
    if ((opcode & 0x0FFF0FF0U) == 0x016F0F10U) {
        const unsigned rd = (opcode >> 12U) & 0xFU;
        const unsigned rm = opcode & 0xFU;
        if (rd == 15U || rm == 15U) return undefined();
        registers_[rd] = static_cast<std::uint32_t>(std::countl_zero(registers_[rm]));
        return StepStatus::Executed;
    }

    // UMULL, UMLAL, SMULL and SMLAL.
    if ((opcode & 0x0F8000F0U) == 0x00800090U) {
        const bool signed_multiply = (opcode & (1U << 22U)) != 0U;
        const bool accumulate = (opcode & (1U << 21U)) != 0U;
        const bool set_flags = (opcode & (1U << 20U)) != 0U;
        const unsigned rd_hi = (opcode >> 16U) & 0xFU;
        const unsigned rd_lo = (opcode >> 12U) & 0xFU;
        const unsigned rs = (opcode >> 8U) & 0xFU;
        const unsigned rm = opcode & 0xFU;
        if (rd_hi == 15U || rd_lo == 15U || rs == 15U || rm == 15U || rd_hi == rd_lo ||
            rd_hi == rs || rd_hi == rm || rd_lo == rs || rd_lo == rm) return undefined();

        const std::uint32_t lhs = registers_[rm];
        const std::uint32_t rhs = registers_[rs];
        std::uint64_t product = 0U;
        if (signed_multiply) {
            const auto signed_product =
                static_cast<std::int64_t>(static_cast<std::int32_t>(lhs)) *
                static_cast<std::int64_t>(static_cast<std::int32_t>(rhs));
            product = static_cast<std::uint64_t>(signed_product);
        } else {
            product = static_cast<std::uint64_t>(lhs) * static_cast<std::uint64_t>(rhs);
        }
        if (accumulate) {
            const std::uint64_t accumulator =
                (static_cast<std::uint64_t>(registers_[rd_hi]) << 32U) | registers_[rd_lo];
            product += accumulator;
        }
        registers_[rd_lo] = static_cast<std::uint32_t>(product);
        registers_[rd_hi] = static_cast<std::uint32_t>(product >> 32U);
        if (set_flags) {
            cpsr_ &= ~(cpsr::N | cpsr::Z);
            if ((product & (std::uint64_t{1} << 63U)) != 0U) cpsr_ |= cpsr::N;
            if (product == 0U) cpsr_ |= cpsr::Z;
        }
        return StepStatus::Executed;
    }

    // SWP / SWPB. Core execution is currently serialized at instruction boundaries.
    if ((opcode & 0x0FB00FF0U) == 0x01000090U) {
        const bool byte = (opcode & (1U << 22U)) != 0U;
        const unsigned rn = (opcode >> 16U) & 0xFU;
        const unsigned rd = (opcode >> 12U) & 0xFU;
        const unsigned rm = opcode & 0xFU;
        if (rn == 15U || rd == 15U || rm == 15U) return undefined();
        const std::uint32_t address = registers_[rn];
        if (!byte && !check_data_alignment(address, 4U, current_address, result)) {
            result.exception = CpuException::DataAbort;
            return StepStatus::ExceptionTaken;
        }
        if (byte) {
            const std::uint8_t old_value = memory_.read8(address, memory_privilege());
            memory_.write8(address, static_cast<std::uint8_t>(registers_[rm]), memory_privilege());
            registers_[rd] = old_value;
        } else {
            const std::uint32_t old_value = memory_.read32(address, memory_privilege());
            memory_.write32(address, registers_[rm], memory_privilege());
            registers_[rd] = old_value;
        }
        return StepStatus::Executed;
    }

    // QADD, QDADD, QSUB and QDSUB. The Q flag is sticky.
    if ((opcode & 0x0F9000F0U) == 0x01000050U) {
        const unsigned operation = (opcode >> 21U) & 3U;
        const unsigned rn = (opcode >> 16U) & 0xFU;
        const unsigned rd = (opcode >> 12U) & 0xFU;
        const unsigned rm = opcode & 0xFU;
        if (rn == 15U || rd == 15U || rm == 15U) return undefined();

        bool saturated = false;
        const auto saturate = [](std::int64_t value, bool& did_saturate) noexcept {
            constexpr std::int64_t min_value = std::numeric_limits<std::int32_t>::min();
            constexpr std::int64_t max_value = std::numeric_limits<std::int32_t>::max();
            if (value < min_value) {
                did_saturate = true;
                return static_cast<std::int32_t>(min_value);
            }
            if (value > max_value) {
                did_saturate = true;
                return static_cast<std::int32_t>(max_value);
            }
            return static_cast<std::int32_t>(value);
        };

        const std::int64_t lhs = static_cast<std::int32_t>(registers_[rm]);
        const std::int64_t rhs = static_cast<std::int32_t>(registers_[rn]);

        // ARM encoding opc[22:21]: 00=QADD, 01=QSUB, 10=QDADD, 11=QDSUB.
        // The doubling stage of QDADD/QDSUB saturates independently before
        // the final add/subtract stage is saturated.
        const bool subtract = operation == 1U || operation == 3U;
        const bool double_rhs = operation == 2U || operation == 3U;
        const std::int64_t adjusted_rhs = double_rhs
            ? static_cast<std::int64_t>(saturate(rhs * 2, saturated))
            : rhs;
        const std::int64_t value = subtract ? lhs - adjusted_rhs : lhs + adjusted_rhs;

        registers_[rd] = static_cast<std::uint32_t>(saturate(value, saturated));
        if (saturated) cpsr_ |= cpsr::Q;
        return StepStatus::Executed;
    }

    // REV, REV16, REVSH and RBIT.
    const unsigned rd = (opcode >> 12U) & 0xFU;
    const unsigned rm = opcode & 0xFU;
    if (rd != 15U && rm != 15U) {
        const std::uint32_t value = registers_[rm];
        if ((opcode & 0x0FFF0FF0U) == 0x06BF0F30U) {
            registers_[rd] = ((value & 0x000000FFU) << 24U) |
                             ((value & 0x0000FF00U) << 8U) |
                             ((value & 0x00FF0000U) >> 8U) |
                             ((value & 0xFF000000U) >> 24U);
            return StepStatus::Executed;
        }
        if ((opcode & 0x0FFF0FF0U) == 0x06BF0FB0U) {
            registers_[rd] = ((value & 0x00FF00FFU) << 8U) | ((value & 0xFF00FF00U) >> 8U);
            return StepStatus::Executed;
        }
        if ((opcode & 0x0FFF0FF0U) == 0x06FF0FB0U) {
            const std::uint16_t half = static_cast<std::uint16_t>(
                ((value & 0xFFU) << 8U) | ((value >> 8U) & 0xFFU));
            registers_[rd] = static_cast<std::uint32_t>(
                static_cast<std::int32_t>(static_cast<std::int16_t>(half)));
            return StepStatus::Executed;
        }
        if ((opcode & 0x0FFF0FF0U) == 0x06FF0F30U) {
            std::uint32_t reversed = 0U;
            for (unsigned bit = 0U; bit < 32U; ++bit)
                reversed |= ((value >> bit) & 1U) << (31U - bit);
            registers_[rd] = reversed;
            return StepStatus::Executed;
        }
    }
    return std::nullopt;
}

} // namespace vitabru::armv7
