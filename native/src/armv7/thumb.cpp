#include "vitabru/armv7/cpu.hpp"

#include <bit>
#include <cstdint>
#include <limits>

namespace vitabru::armv7 {
namespace {
[[nodiscard]] constexpr std::int32_t sign_extend_25(std::uint32_t value) noexcept {
    value &= 0x01FFFFFFU;
    return static_cast<std::int32_t>((value ^ 0x01000000U) - 0x01000000U);
}
[[nodiscard]] constexpr std::int32_t sign_extend_11(std::uint32_t value) noexcept {
    value &= 0x7FFU;
    return static_cast<std::int32_t>((value ^ 0x400U) - 0x400U);
}
[[nodiscard]] constexpr std::int32_t sign_extend_8(std::uint32_t value) noexcept {
    value &= 0xFFU;
    return static_cast<std::int32_t>((value ^ 0x80U) - 0x80U);
}
}
StepStatus Armv7Cpu::execute_thumb32(std::uint16_t first_half, std::uint16_t second_half,
                                       std::uint32_t current_address, StepResult& result) {
    auto undefined = [this, current_address, &result]() {
        raise_undefined(current_address);
        result.exception = CpuException::UndefinedInstruction;
        result.detail = "Unsupported or architecturally invalid Thumb-2 instruction";
        return StepStatus::ExceptionTaken;
    };

    // Thumb-2 BL and BLX (immediate).
    if ((first_half & 0xF800U) == 0xF000U) {
        const std::uint16_t suffix = second_half & 0xF800U;
        const bool bl = suffix == 0xF800U;
        const bool blx = suffix == 0xE800U;
        if (bl || blx) {
            if (blx && (second_half & 1U) != 0U) return undefined();
            const std::uint32_t sign = (first_half >> 10U) & 1U;
            const std::uint32_t imm10 = first_half & 0x03FFU;
            const std::uint32_t j1 = (second_half >> 13U) & 1U;
            const std::uint32_t j2 = (second_half >> 11U) & 1U;
            const std::uint32_t i1 = (~(j1 ^ sign)) & 1U;
            const std::uint32_t i2 = (~(j2 ^ sign)) & 1U;
            const std::uint32_t low = bl ? ((second_half & 0x07FFU) << 1U)
                                         : (((second_half >> 1U) & 0x03FFU) << 2U);
            const std::uint32_t encoded = (sign << 24U) | (i1 << 23U) | (i2 << 22U) |
                                          (imm10 << 12U) | low;
            const std::int32_t displacement = sign_extend_25(encoded);
            const std::uint32_t branch_base = bl ? current_address + 4U
                                                  : ((current_address + 4U) & ~3U);
            const std::uint32_t target = static_cast<std::uint32_t>(
                static_cast<std::int64_t>(branch_base) + displacement);
            registers_[14] = (current_address + 4U) | 1U;
            if (blx) {
                cpsr_ &= ~(cpsr::T | cpsr::ITMask);
                pc_ = target & ~3U;
            } else {
                cpsr_ |= cpsr::T;
                pc_ = target & ~1U;
            }
            return StepStatus::Executed;
        }
        if ((second_half & 0xD000U) == 0x9000U) { // B.W
            const std::uint32_t sign = (first_half >> 10U) & 1U;
            const std::uint32_t imm10 = first_half & 0x03FFU;
            const std::uint32_t j1 = (second_half >> 13U) & 1U;
            const std::uint32_t j2 = (second_half >> 11U) & 1U;
            const std::uint32_t i1 = (~(j1 ^ sign)) & 1U;
            const std::uint32_t i2 = (~(j2 ^ sign)) & 1U;
            const std::uint32_t encoded = (sign << 24U) | (i1 << 23U) | (i2 << 22U) |
                                          (imm10 << 12U) | ((second_half & 0x07FFU) << 1U);
            const std::int32_t displacement = sign_extend_25(encoded);
            pc_ = static_cast<std::uint32_t>(
                static_cast<std::int64_t>(current_address + 4U) + displacement) & ~1U;
            return StepStatus::Executed;
        }
        if ((second_half & 0xD000U) == 0x8000U) { // B<cond>.W
            const unsigned condition = (first_half >> 6U) & 0xFU;
            if (condition >= 0xEU) return undefined();
            if (!condition_passed(static_cast<std::uint8_t>(condition), cpsr_))
                return StepStatus::ConditionFailed;
            const std::uint32_t sign = (first_half >> 10U) & 1U;
            const std::uint32_t j1 = (second_half >> 13U) & 1U;
            const std::uint32_t j2 = (second_half >> 11U) & 1U;
            const std::uint32_t imm6 = first_half & 0x003FU;
            const std::uint32_t imm11 = second_half & 0x07FFU;
            const std::uint32_t encoded = (sign << 20U) | (j2 << 19U) | (j1 << 18U) |
                                          (imm6 << 12U) | (imm11 << 1U);
            const std::int32_t displacement = static_cast<std::int32_t>(
                (encoded ^ 0x00100000U) - 0x00100000U);
            pc_ = static_cast<std::uint32_t>(
                static_cast<std::int64_t>(current_address + 4U) + displacement) & ~1U;
            return StepStatus::Executed;
        }
    }

    // Thumb-2 MOVW/MOVT, ADDW and SUBW.
    const std::uint16_t immediate_class = first_half & 0xFBF0U;
    if (immediate_class == 0xF240U || immediate_class == 0xF2C0U ||
        immediate_class == 0xF200U || immediate_class == 0xF2A0U) {
        const unsigned rd = (second_half >> 8U) & 0xFU;
        if ((second_half & 0x8000U) != 0U || rd == 15U) return undefined();
        const bool wide_move = immediate_class == 0xF240U || immediate_class == 0xF2C0U;
        const std::uint32_t immediate =
            (wide_move ? ((static_cast<std::uint32_t>(first_half & 0x000FU)) << 12U) : 0U) |
            (((static_cast<std::uint32_t>(first_half) >> 10U) & 1U) << 11U) |
            (((static_cast<std::uint32_t>(second_half) >> 12U) & 0x7U) << 8U) |
            (second_half & 0x00FFU);

        if (immediate_class == 0xF240U) {
            registers_[rd] = immediate;
        } else if (immediate_class == 0xF2C0U) {
            registers_[rd] = (registers_[rd] & 0x0000FFFFU) | (immediate << 16U);
        } else {
            const unsigned rn = first_half & 0xFU;
            const std::uint32_t base = rn == 15U
                ? ((current_address + 4U) & ~3U)
                : registers_[rn];
            registers_[rd] = immediate_class == 0xF200U ? base + immediate : base - immediate;
        }
        return StepStatus::Executed;
    }

    // Thumb-2 CLZ T1. The source register is repeated in both halfwords.
    if ((first_half & 0xFFF0U) == 0xFAB0U &&
        (second_half & 0xF0F0U) == 0xF080U) {
        const unsigned source_first = first_half & 0xFU;
        const unsigned rd = (second_half >> 8U) & 0xFU;
        const unsigned source_second = second_half & 0xFU;
        if (source_first != source_second || rd >= 13U || source_second >= 13U)
            return undefined();
        registers_[rd] = static_cast<std::uint32_t>(std::countl_zero(registers_[source_second]));
        return StepStatus::Executed;
    }

    // Thumb-2 QADD/QDADD/QSUB/QDSUB.
    if ((first_half & 0xFFF0U) == 0xFA80U &&
        (second_half & 0xF0C0U) == 0xF080U) {
        const unsigned rn = first_half & 0xFU;
        const unsigned rd = (second_half >> 8U) & 0xFU;
        const unsigned rm = second_half & 0xFU;
        const unsigned operation = (second_half >> 4U) & 0x3U;
        if (rn >= 13U || rd >= 13U || rm >= 13U) return undefined();

        const auto saturate = [](std::int64_t value, bool& saturated) noexcept {
            constexpr std::int64_t minimum = std::numeric_limits<std::int32_t>::min();
            constexpr std::int64_t maximum = std::numeric_limits<std::int32_t>::max();
            if (value < minimum) { saturated = true; return static_cast<std::int32_t>(minimum); }
            if (value > maximum) { saturated = true; return static_cast<std::int32_t>(maximum); }
            return static_cast<std::int32_t>(value);
        };
        bool saturated = false;
        const std::int64_t first = static_cast<std::int32_t>(registers_[rm]);
        const std::int64_t second = static_cast<std::int32_t>(registers_[rn]);
        const std::int32_t doubled = (operation == 1U || operation == 3U)
            ? saturate(second * 2, saturated)
            : static_cast<std::int32_t>(second);
        const bool subtract = operation >= 2U;
        const std::int32_t output = saturate(subtract ? first - doubled : first + doubled, saturated);
        registers_[rd] = static_cast<std::uint32_t>(output);
        if (saturated) cpsr_ |= cpsr::Q;
        return StepStatus::Executed;
    }

    // Thumb-2 BFI/BFC.
    if ((first_half & 0xFFE0U) == 0xF360U) {
        const unsigned rn = first_half & 0xFU;
        const unsigned rd = (second_half >> 8U) & 0xFU;
        const unsigned lsb = (((second_half >> 12U) & 0x7U) << 2U) |
                             ((second_half >> 6U) & 0x3U);
        const unsigned msb = second_half & 0x1FU;
        if ((second_half & 0x8020U) != 0U || rd >= 13U ||
            rn == 13U || msb < lsb) return undefined();
        const unsigned width = msb - lsb + 1U;
        const std::uint32_t field_mask = width == 32U ? 0xFFFFFFFFU : ((1U << width) - 1U);
        const std::uint32_t destination_mask = field_mask << lsb;
        const std::uint32_t source = rn == 15U ? 0U : registers_[rn];
        registers_[rd] = (registers_[rd] & ~destination_mask) | ((source & field_mask) << lsb);
        return StepStatus::Executed;
    }

    // Thumb-2 UBFX/SBFX.
    const std::uint16_t extract_class = first_half & 0xFFE0U;
    if (extract_class == 0xF3C0U || extract_class == 0xF340U) {
        const unsigned rn = first_half & 0xFU;
        const unsigned rd = (second_half >> 8U) & 0xFU;
        const unsigned lsb = (((second_half >> 12U) & 0x7U) << 2U) |
                             ((second_half >> 6U) & 0x3U);
        const unsigned width = (second_half & 0x1FU) + 1U;
        if ((second_half & 0x8020U) != 0U || rn >= 13U || rd >= 13U ||
            lsb + width > 32U) return undefined();
        const std::uint32_t field_mask = width == 32U ? 0xFFFFFFFFU : ((1U << width) - 1U);
        std::uint32_t value = (registers_[rn] >> lsb) & field_mask;
        if (extract_class == 0xF340U && width < 32U &&
            (value & (1U << (width - 1U))) != 0U) value |= ~field_mask;
        registers_[rd] = value;
        return StepStatus::Executed;
    }

    // Thumb-2 immediate-offset memory transfers. PC-relative literal access is
    // accepted only for word LDR; stores never accept PC as their base/source.
    {
        enum class Transfer : std::uint8_t {
            None, StrWord, LdrWord, StrByte, LdrByte, StrHalf, LdrHalf, LdrSignedByte, LdrSignedHalf
        };
        Transfer transfer = Transfer::None;
        const std::uint16_t encoding = first_half & 0xFFF0U;
        switch (encoding) {
        case 0xF8C0U: transfer = Transfer::StrWord; break;
        case 0xF8D0U: transfer = Transfer::LdrWord; break;
        case 0xF880U: transfer = Transfer::StrByte; break;
        case 0xF890U: transfer = Transfer::LdrByte; break;
        case 0xF8A0U: transfer = Transfer::StrHalf; break;
        case 0xF8B0U: transfer = Transfer::LdrHalf; break;
        case 0xF990U: transfer = Transfer::LdrSignedByte; break;
        case 0xF9B0U: transfer = Transfer::LdrSignedHalf; break;
        default: break;
        }
        if (transfer != Transfer::None) {
            const unsigned rn = first_half & 0xFU;
            const unsigned rt = (second_half >> 12U) & 0xFU;
            const std::uint32_t immediate = second_half & 0x0FFFU;
            const bool word_load = transfer == Transfer::LdrWord;
            const bool word_access = transfer == Transfer::LdrWord || transfer == Transfer::StrWord;
            const bool half_access = transfer == Transfer::LdrHalf || transfer == Transfer::StrHalf ||
                                     transfer == Transfer::LdrSignedHalf;
            if (rt == 13U || (rt == 15U && !word_load) ||
                (rn == 15U && !word_load)) return undefined();

            const std::uint32_t base = rn == 15U
                ? ((current_address + 4U) & ~3U)
                : registers_[rn];
            const std::uint32_t address = base + immediate;
            if (word_access && !check_data_alignment(address, 4U, current_address, result)) {
                result.exception = CpuException::DataAbort;
                return StepStatus::ExceptionTaken;
            }
            if (half_access && !check_data_alignment(address, 2U, current_address, result)) {
                result.exception = CpuException::DataAbort;
                return StepStatus::ExceptionTaken;
            }

            if (transfer == Transfer::StrWord) {
                memory_.write32(address, registers_[rt], memory_privilege());
            } else if (transfer == Transfer::LdrWord) {
                const std::uint32_t value = memory_.read32(address, memory_privilege());
                if (rt == 15U) write_pc(value, true); else registers_[rt] = value;
            } else if (transfer == Transfer::StrByte) {
                memory_.write8(address, static_cast<std::uint8_t>(registers_[rt]), memory_privilege());
            } else if (transfer == Transfer::LdrByte) {
                registers_[rt] = memory_.read8(address, memory_privilege());
            } else if (transfer == Transfer::StrHalf) {
                memory_.write16(address, static_cast<std::uint16_t>(registers_[rt]), memory_privilege());
            } else if (transfer == Transfer::LdrHalf) {
                registers_[rt] = memory_.read16(address, memory_privilege());
            } else if (transfer == Transfer::LdrSignedByte) {
                registers_[rt] = static_cast<std::uint32_t>(
                    static_cast<std::int32_t>(static_cast<std::int8_t>(memory_.read8(address, memory_privilege()))));
            } else if (transfer == Transfer::LdrSignedHalf) {
                registers_[rt] = static_cast<std::uint32_t>(
                    static_cast<std::int32_t>(static_cast<std::int16_t>(memory_.read16(address, memory_privilege()))));
            }
            return StepStatus::Executed;
        }
    }

    return undefined();
}
StepStatus Armv7Cpu::execute_thumb(std::uint16_t opcode, std::uint32_t current_address, StepResult& result) {
    auto undefined = [this, current_address, &result]() {
        raise_undefined(current_address); result.exception = CpuException::UndefinedInstruction;
        result.detail = "Unsupported or architecturally invalid Thumb instruction";
        return StepStatus::ExceptionTaken;
    };
    const bool carry_in = (cpsr_ & cpsr::C) != 0U;
    const bool set_flags = it_state() == 0U;

    // Thumb-1 sign/zero extension and byte-reversal instructions.
    if ((opcode & 0xFF00U) == 0xB200U) {
        const bool unsigned_extend = (opcode & (1U << 7U)) != 0U;
        const bool byte_extend = (opcode & (1U << 6U)) != 0U;
        const unsigned rm = (opcode >> 3U) & 0x7U;
        const unsigned rd = opcode & 0x7U;
        const std::uint32_t value = registers_[rm];
        if (byte_extend) {
            const std::uint32_t byte = value & 0xFFU;
            registers_[rd] = !unsigned_extend && (byte & 0x80U) != 0U
                ? (byte | 0xFFFFFF00U) : byte;
        } else {
            const std::uint32_t half = value & 0xFFFFU;
            registers_[rd] = !unsigned_extend && (half & 0x8000U) != 0U
                ? (half | 0xFFFF0000U) : half;
        }
        return StepStatus::Executed;
    }
    if ((opcode & 0xFF00U) == 0xBA00U) {
        const unsigned operation = (opcode >> 6U) & 0x3U;
        const unsigned rm = (opcode >> 3U) & 0x7U;
        const unsigned rd = opcode & 0x7U;
        const std::uint32_t value = registers_[rm];
        if (operation == 0U) {
            registers_[rd] = ((value & 0x000000FFU) << 24U) |
                             ((value & 0x0000FF00U) << 8U) |
                             ((value & 0x00FF0000U) >> 8U) |
                             ((value & 0xFF000000U) >> 24U);
        } else if (operation == 1U) {
            registers_[rd] = ((value & 0x00FF00FFU) << 8U) |
                             ((value & 0xFF00FF00U) >> 8U);
        } else if (operation == 3U) {
            const std::uint32_t half = ((value & 0xFFU) << 8U) | ((value >> 8U) & 0xFFU);
            registers_[rd] = (half & 0x8000U) != 0U ? (half | 0xFFFF0000U) : half;
        } else {
            return undefined();
        }
        return StepStatus::Executed;
    }

    // IT and architectural hints (NOP/YIELD/WFE/WFI/SEV).
    if ((opcode & 0xFF00U) == 0xBF00U) {
        const std::uint8_t mask = static_cast<std::uint8_t>(opcode & 0xFU);
        const std::uint8_t condition = static_cast<std::uint8_t>((opcode >> 4U) & 0xFU);
        if (mask == 0U) return StepStatus::Executed;
        if (it_state() != 0U || condition >= 0xEU) return undefined();
        set_it_state(static_cast<std::uint8_t>((condition << 4U) | mask));
        return StepStatus::Executed;
    }
    // Shift by immediate: LSL, LSR, ASR.
    if ((opcode & 0xE000U) == 0x0000U && (opcode & 0x1800U) != 0x1800U) {
        const unsigned type_code = (opcode >> 11U) & 3U, amount = (opcode >> 6U) & 31U;
        const unsigned rm = (opcode >> 3U) & 7U, rd = opcode & 7U;
        const ShiftResult shifted = shift(registers_[rm], static_cast<ShiftType>(type_code), amount, true, carry_in);
        registers_[rd] = shifted.value;
        if (set_flags) set_nzc(shifted.value, shifted.carry);
        return StepStatus::Executed;
    }
    // Add/subtract register or three-bit immediate.
    if ((opcode & 0xF800U) == 0x1800U) {
        const bool immediate = (opcode & (1U << 10U)) != 0U, subtract = (opcode & (1U << 9U)) != 0U;
        const unsigned operand_field = (opcode >> 6U) & 7U, rn_or_rm = (opcode >> 3U) & 7U, rd = opcode & 7U;
        const std::uint32_t rhs = immediate ? operand_field : registers_[operand_field];
        const ArithmeticResult arithmetic = subtract ? add_with_carry(registers_[rn_or_rm], ~rhs, true)
                                                      : add_with_carry(registers_[rn_or_rm], rhs, false);
        registers_[rd] = arithmetic.value;
        if (set_flags) set_nzcv(arithmetic);
        return StepStatus::Executed;
    }
    // MOVS/CMP/ADDS/SUBS immediate.
    if ((opcode & 0xE000U) == 0x2000U) {
        const unsigned operation = (opcode >> 11U) & 3U, rd = (opcode >> 8U) & 7U;
        const std::uint32_t immediate = opcode & 0xFFU;
        switch (operation) {
        case 0U: registers_[rd] = immediate; if (set_flags) set_nz(immediate); break;
        case 1U: set_nzcv(add_with_carry(registers_[rd], ~immediate, true)); break;
        case 2U: { const auto ar = add_with_carry(registers_[rd], immediate, false); registers_[rd] = ar.value; if (set_flags) set_nzcv(ar); break; }
        case 3U: { const auto ar = add_with_carry(registers_[rd], ~immediate, true); registers_[rd] = ar.value; if (set_flags) set_nzcv(ar); break; }
        }
        return StepStatus::Executed;
    }
    // ALU operations on low registers.
    if ((opcode & 0xFC00U) == 0x4000U) {
        const unsigned operation = (opcode >> 6U) & 0xFU, rm = (opcode >> 3U) & 7U, rd = opcode & 7U;
        const std::uint32_t lhs = registers_[rd], rhs = registers_[rm];
        std::uint32_t value = 0U;
        switch (operation) {
        case 0x0: value = lhs & rhs; registers_[rd] = value; if (set_flags) set_nz(value); break;
        case 0x1: value = lhs ^ rhs; registers_[rd] = value; if (set_flags) set_nz(value); break;
        case 0x2: { const auto s = shift(lhs, ShiftType::Lsl, rhs & 0xFFU, false, carry_in); registers_[rd] = s.value; if (set_flags) set_nzc(s.value, s.carry); break; }
        case 0x3: { const auto s = shift(lhs, ShiftType::Lsr, rhs & 0xFFU, false, carry_in); registers_[rd] = s.value; if (set_flags) set_nzc(s.value, s.carry); break; }
        case 0x4: { const auto s = shift(lhs, ShiftType::Asr, rhs & 0xFFU, false, carry_in); registers_[rd] = s.value; if (set_flags) set_nzc(s.value, s.carry); break; }
        case 0x5: { const auto a = add_with_carry(lhs, rhs, carry_in); registers_[rd] = a.value; if (set_flags) set_nzcv(a); break; }
        case 0x6: { const auto a = add_with_carry(lhs, ~rhs, carry_in); registers_[rd] = a.value; if (set_flags) set_nzcv(a); break; }
        case 0x7: { const auto s = shift(lhs, ShiftType::Ror, rhs & 0xFFU, false, carry_in); registers_[rd] = s.value; if (set_flags) set_nzc(s.value, s.carry); break; }
        case 0x8: value = lhs & rhs; set_nz(value); break;
        case 0x9: { const auto a = add_with_carry(0U, ~rhs, true); registers_[rd] = a.value; if (set_flags) set_nzcv(a); break; }
        case 0xA: set_nzcv(add_with_carry(lhs, ~rhs, true)); break;
        case 0xB: set_nzcv(add_with_carry(lhs, rhs, false)); break;
        case 0xC: value = lhs | rhs; registers_[rd] = value; if (set_flags) set_nz(value); break;
        case 0xD: value = lhs * rhs; registers_[rd] = value; if (set_flags) set_nz(value); break;
        case 0xE: value = lhs & ~rhs; registers_[rd] = value; if (set_flags) set_nz(value); break;
        case 0xF: value = ~rhs; registers_[rd] = value; if (set_flags) set_nz(value); break;
        }
        return StepStatus::Executed;
    }
    // High-register ADD/CMP/MOV and BX/BLX.
    if ((opcode & 0xFC00U) == 0x4400U) {
        const unsigned operation = (opcode >> 8U) & 3U;
        const unsigned rd = ((opcode >> 4U) & 8U) | (opcode & 7U), rm = (opcode >> 3U) & 0xFU;
        const std::uint32_t lhs = read_operand_register(rd), rhs = read_operand_register(rm);
        if (operation == 0U) { const std::uint32_t value = lhs + rhs; if (rd == 15U) write_pc_thumb(value); else registers_[rd] = value; }
        else if (operation == 1U) set_nzcv(add_with_carry(lhs, ~rhs, true));
        else if (operation == 2U) { if (rd == 15U) write_pc_thumb(rhs); else registers_[rd] = rhs; }
        else { const bool link = (opcode & (1U << 7U)) != 0U; if (link) registers_[14] = (current_address + 2U) | 1U; write_pc(rhs, true); }
        return StepStatus::Executed;
    }
    // LDR literal.
    if ((opcode & 0xF800U) == 0x4800U) {
        const unsigned rd = (opcode >> 8U) & 7U;
        const std::uint32_t address = ((pc_ + 2U) & ~3U) + ((opcode & 0xFFU) << 2U);
        if (!check_data_alignment(address, 4U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; }
        registers_[rd] = memory_.read32(address, memory_privilege()); return StepStatus::Executed;
    }
    // Register-offset loads/stores: STR, STRH, STRB, LDRSB, LDR, LDRH, LDRB, LDRSH.
    if ((opcode & 0xF000U) == 0x5000U) {
        const unsigned operation = (opcode >> 9U) & 7U, rm = (opcode >> 6U) & 7U;
        const unsigned rn = (opcode >> 3U) & 7U, rd = opcode & 7U;
        const std::uint32_t address = registers_[rn] + registers_[rm], value = registers_[rd];
        if ((operation == 0U || operation == 4U) && !check_data_alignment(address, 4U, current_address, result)) {
            result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken;
        }
        switch (operation) {
        case 0U: memory_.write32(address, value, memory_privilege()); break;
        case 1U: if (!check_data_alignment(address, 2U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; } memory_.write16(address, static_cast<std::uint16_t>(value), memory_privilege()); break;
        case 2U: memory_.write8(address, static_cast<std::uint8_t>(value), memory_privilege()); break;
        case 3U: registers_[rd] = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(memory_.read8(address, memory_privilege())))); break;
        case 4U: if (!check_data_alignment(address, 4U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; } registers_[rd] = memory_.read32(address, memory_privilege()); break;
        case 5U: if (!check_data_alignment(address, 2U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; } registers_[rd] = memory_.read16(address, memory_privilege()); break;
        case 6U: registers_[rd] = memory_.read8(address, memory_privilege()); break;
        case 7U: if (!check_data_alignment(address, 2U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; } registers_[rd] = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(memory_.read16(address, memory_privilege())))); break;
        }
        return StepStatus::Executed;
    }
    // Immediate-offset word/byte loads/stores.
    if ((opcode & 0xE000U) == 0x6000U) {
        const bool byte = (opcode & (1U << 12U)) != 0U, load = (opcode & (1U << 11U)) != 0U;
        const unsigned offset5 = (opcode >> 6U) & 31U, rn = (opcode >> 3U) & 7U, rd = opcode & 7U;
        const std::uint32_t address = registers_[rn] + (byte ? offset5 : (offset5 << 2U));
        if (!byte && !check_data_alignment(address, 4U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; }
        if (load) registers_[rd] = byte ? memory_.read8(address, memory_privilege()) : memory_.read32(address, memory_privilege());
        else if (byte) memory_.write8(address, static_cast<std::uint8_t>(registers_[rd]), memory_privilege());
        else memory_.write32(address, registers_[rd], memory_privilege());
        return StepStatus::Executed;
    }
    // Immediate-offset halfword loads/stores.
    if ((opcode & 0xF000U) == 0x8000U) {
        const bool load = (opcode & (1U << 11U)) != 0U;
        const unsigned offset5 = (opcode >> 6U) & 31U, rn = (opcode >> 3U) & 7U, rd = opcode & 7U;
        const std::uint32_t address = registers_[rn] + (offset5 << 1U);
        if (!check_data_alignment(address, 2U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; }
        if (load) registers_[rd] = memory_.read16(address, memory_privilege());
        else memory_.write16(address, static_cast<std::uint16_t>(registers_[rd]), memory_privilege());
        return StepStatus::Executed;
    }
    // SP-relative LDR/STR.
    if ((opcode & 0xF000U) == 0x9000U) {
        const bool load = (opcode & (1U << 11U)) != 0U; const unsigned rd = (opcode >> 8U) & 7U;
        const std::uint32_t address = registers_[13] + ((opcode & 0xFFU) << 2U);
        if (!check_data_alignment(address, 4U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; }
        if (load) registers_[rd] = memory_.read32(address, memory_privilege()); else memory_.write32(address, registers_[rd], memory_privilege());
        return StepStatus::Executed;
    }
    // ADR and ADD Rd,SP,#imm.
    if ((opcode & 0xF000U) == 0xA000U) {
        const bool use_sp = (opcode & (1U << 11U)) != 0U; const unsigned rd = (opcode >> 8U) & 7U;
        const std::uint32_t base = use_sp ? registers_[13] : ((pc_ + 2U) & ~3U);
        registers_[rd] = base + ((opcode & 0xFFU) << 2U); return StepStatus::Executed;
    }
    // ADD/SUB SP,#imm7*4.
    if ((opcode & 0xFF00U) == 0xB000U) {
        const bool subtract = (opcode & (1U << 7U)) != 0U; const std::uint32_t immediate = (opcode & 0x7FU) << 2U;
        registers_[13] = subtract ? registers_[13] - immediate : registers_[13] + immediate;
        return StepStatus::Executed;
    }
    // PUSH {registers,lr} / POP {registers,pc}.
    if ((opcode & 0xFE00U) == 0xB400U || (opcode & 0xFE00U) == 0xBC00U) {
        const bool pop = (opcode & 0x0800U) != 0U, extra = (opcode & (1U << 8U)) != 0U;
        const std::uint16_t low_list = opcode & 0xFFU;
        const unsigned count = std::popcount(low_list) + (extra ? 1U : 0U);
        if (count == 0U) return undefined();
        if (!check_data_alignment(registers_[13], 4U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; }
        if (!pop) {
            std::uint32_t address = registers_[13] - (count * 4U);
            for (unsigned reg = 0U; reg < 8U; ++reg) if ((low_list & (1U << reg)) != 0U) { memory_.write32(address, registers_[reg], memory_privilege()); address += 4U; }
            if (extra) memory_.write32(address, registers_[14], memory_privilege());
            registers_[13] -= count * 4U;
        } else {
            std::uint32_t address = registers_[13], loaded_pc = 0U;
            for (unsigned reg = 0U; reg < 8U; ++reg) if ((low_list & (1U << reg)) != 0U) { registers_[reg] = memory_.read32(address, memory_privilege()); address += 4U; }
            if (extra) { loaded_pc = memory_.read32(address, memory_privilege()); address += 4U; }
            registers_[13] += count * 4U; if (extra) write_pc(loaded_pc, true);
        }
        return StepStatus::Executed;
    }
    // STMIA/LDMIA for low-register lists.
    if ((opcode & 0xF000U) == 0xC000U) {
        const bool load = (opcode & (1U << 11U)) != 0U;
        const unsigned rn = (opcode >> 8U) & 7U; const std::uint8_t list = static_cast<std::uint8_t>(opcode & 0xFFU);
        const unsigned count = std::popcount(list);
        if (count == 0U) return undefined();
        const std::uint32_t base = registers_[rn];
        if (!check_data_alignment(base, 4U, current_address, result)) { result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken; }
        std::uint32_t address = base;
        for (unsigned reg = 0U; reg < 8U; ++reg) {
            if ((list & (1U << reg)) == 0U) continue;
            if (load) registers_[reg] = memory_.read32(address, memory_privilege()); else memory_.write32(address, registers_[reg], memory_privilege());
            address += 4U;
        }
        if (!load || (list & (1U << rn)) == 0U) registers_[rn] = base + count * 4U;
        return StepStatus::Executed;
    }
    // Conditional branch and SVC.
    if ((opcode & 0xF000U) == 0xD000U) {
        const std::uint8_t condition = static_cast<std::uint8_t>((opcode >> 8U) & 0xFU);
        if (condition == 0xFU) {
            raise_svc(current_address, true); result.exception = CpuException::SupervisorCall;
            result.detail = "Thumb SVC instruction"; return StepStatus::ExceptionTaken;
        }
        if (condition == 0xEU) return undefined();
        if (!condition_passed(condition, cpsr_)) return StepStatus::ConditionFailed;
        const std::int32_t displacement = sign_extend_8(opcode) * 2;
        pc_ = static_cast<std::uint32_t>(static_cast<std::int64_t>(current_address) + 4LL + displacement) & ~1U;
        return StepStatus::Executed;
    }
    // Unconditional short branch.
    if ((opcode & 0xF800U) == 0xE000U) {
        const std::int32_t displacement = sign_extend_11(opcode) * 2;
        pc_ = static_cast<std::uint32_t>(static_cast<std::int64_t>(current_address) + 4LL + displacement) & ~1U;
        return StepStatus::Executed;
    }
    if ((opcode & 0xFF00U) == 0xBE00U) return undefined();
    return undefined();
}
} // namespace vitabru::armv7
