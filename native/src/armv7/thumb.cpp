#include "vitabru/armv7/cpu.hpp"

#include <bit>
#include <cstdint>

namespace vitabru::armv7 {
namespace {
[[nodiscard]] constexpr std::int32_t sign_extend_11(std::uint32_t value) noexcept {
    value &= 0x7FFU;
    return static_cast<std::int32_t>((value ^ 0x400U) - 0x400U);
}
[[nodiscard]] constexpr std::int32_t sign_extend_8(std::uint32_t value) noexcept {
    value &= 0xFFU;
    return static_cast<std::int32_t>((value ^ 0x80U) - 0x80U);
}
}
StepStatus Armv7Cpu::execute_thumb32(std::uint16_t first, std::uint16_t second,
                                     std::uint32_t current_address, StepResult& result) {
    const auto undefined = [this, current_address, &result]() {
        raise_undefined(current_address);
        result.exception = CpuException::UndefinedInstruction;
        result.detail = "Unsupported or architecturally invalid Thumb-2 instruction";
        return StepStatus::ExceptionTaken;
    };

    // BL, BLX (immediate), B.W and conditional B.W share the F000 prefix.
    if ((first & 0xF800U) == 0xF000U) {
        const std::uint32_t s = (first >> 10U) & 1U;
        const std::uint32_t imm10 = first & 0x03FFU;
        const std::uint32_t j1 = (second >> 13U) & 1U;
        const std::uint32_t j2 = (second >> 11U) & 1U;
        const std::uint32_t i1 = (~(j1 ^ s)) & 1U;
        const std::uint32_t i2 = (~(j2 ^ s)) & 1U;

        if ((second & 0xD000U) == 0xD000U) { // BL
            const std::uint32_t encoded = (s << 24U) | (i1 << 23U) | (i2 << 22U) |
                                          (imm10 << 12U) | ((second & 0x07FFU) << 1U);
            const std::int32_t offset = sign_extend(encoded, 25U);
            registers_[14] = (current_address + 4U) | 1U;
            cpsr_ |= cpsr::T;
            pc_ = static_cast<std::uint32_t>(
                static_cast<std::int64_t>(current_address) + 4LL + offset) & ~1U;
            return StepStatus::Executed;
        }
        if ((second & 0xD001U) == 0xC000U) { // BLX (immediate)
            const std::uint32_t encoded = (s << 24U) | (i1 << 23U) | (i2 << 22U) |
                                          (imm10 << 12U) | (((second >> 1U) & 0x03FFU) << 2U);
            const std::int32_t offset = sign_extend(encoded, 25U);
            registers_[14] = (current_address + 4U) | 1U;
            cpsr_ &= ~(cpsr::T | cpsr::ITMask);
            pc_ = static_cast<std::uint32_t>(
                static_cast<std::int64_t>(current_address & ~3U) + 4LL + offset) & ~3U;
            return StepStatus::Executed;
        }
        if ((second & 0xD000U) == 0x9000U) { // B.W
            const std::uint32_t encoded = (s << 24U) | (i1 << 23U) | (i2 << 22U) |
                                          (imm10 << 12U) | ((second & 0x07FFU) << 1U);
            const std::int32_t offset = sign_extend(encoded, 25U);
            pc_ = static_cast<std::uint32_t>(
                static_cast<std::int64_t>(current_address) + 4LL + offset) & ~1U;
            return StepStatus::Executed;
        }
        if ((second & 0xD000U) == 0x8000U) { // B<cond>.W
            const unsigned condition = (first >> 6U) & 0xFU;
            if (condition >= 0xEU) return undefined();
            if (!condition_passed(static_cast<std::uint8_t>(condition), cpsr_))
                return StepStatus::ConditionFailed;
            const std::uint32_t encoded = (s << 20U) | (j2 << 19U) | (j1 << 18U) |
                                          ((static_cast<std::uint32_t>(first) & 0x003FU) << 12U) |
                                          ((static_cast<std::uint32_t>(second) & 0x07FFU) << 1U);
            const std::int32_t offset = sign_extend(encoded, 21U);
            pc_ = static_cast<std::uint32_t>(
                static_cast<std::int64_t>(current_address) + 4LL + offset) & ~1U;
            return StepStatus::Executed;
        }
        // Non-branch F000-class instructions are decoded below.
    }

    // MOVW / MOVT.
    const std::uint16_t move_encoding = first & 0xFBF0U;
    if (move_encoding == 0xF240U || move_encoding == 0xF2C0U) {
        const unsigned rd = (second >> 8U) & 0xFU;
        if ((second & 0x8000U) != 0U || rd == 15U) return undefined();
        const std::uint32_t immediate =
            ((static_cast<std::uint32_t>(first) & 0x000FU) << 12U) |
            (((static_cast<std::uint32_t>(first) >> 10U) & 1U) << 11U) |
            (((static_cast<std::uint32_t>(second) >> 12U) & 7U) << 8U) |
            (second & 0x00FFU);
        if (move_encoding == 0xF240U)
            registers_[rd] = immediate;
        else
            registers_[rd] = (registers_[rd] & 0x0000FFFFU) | (immediate << 16U);
        return StepStatus::Executed;
    }

    // ADDW / SUBW.
    const std::uint16_t add_sub_encoding = first & 0xFB80U;
    if (add_sub_encoding == 0xF200U || add_sub_encoding == 0xF280U) {
        const unsigned rn = first & 0xFU;
        const unsigned rd = (second >> 8U) & 0xFU;
        if ((second & 0x8000U) != 0U || rd == 15U) return undefined();
        std::uint32_t base = 0U;
        if (rn == 15U) {
            if (add_sub_encoding != 0xF200U) return undefined();
            base = (current_address + 4U) & ~3U;
        } else {
            base = registers_[rn];
        }
        const std::uint32_t immediate =
            (((static_cast<std::uint32_t>(first) >> 10U) & 1U) << 11U) |
            (((static_cast<std::uint32_t>(second) >> 12U) & 7U) << 8U) |
            (second & 0x00FFU);
        registers_[rd] = add_sub_encoding == 0xF200U ? base + immediate : base - immediate;
        return StepStatus::Executed;
    }

    // Shifted-register AND/BIC/ORR/ORN/EOR/ADD/ADC/SBC/SUB/RSB.
    const std::uint16_t data_opcode = first & 0xFFE0U;
    unsigned operation = 0U;
    bool data_operation = true;
    switch (data_opcode) {
    case 0xEA00U: operation = 0U; break;
    case 0xEA20U: operation = 1U; break;
    case 0xEA40U: operation = 2U; break;
    case 0xEA60U: operation = 3U; break;
    case 0xEA80U: operation = 4U; break;
    case 0xEB00U: operation = 5U; break;
    case 0xEB40U: operation = 6U; break;
    case 0xEB60U: operation = 7U; break;
    case 0xEBA0U: operation = 8U; break;
    case 0xEBC0U: operation = 9U; break;
    default: data_operation = false; break;
    }
    if (data_operation) {
        const unsigned rn = first & 0xFU;
        const unsigned rd = (second >> 8U) & 0xFU;
        const unsigned rm = second & 0xFU;
        const unsigned amount = (((second >> 12U) & 7U) << 2U) | ((second >> 6U) & 3U);
        const unsigned shift_kind = (second >> 4U) & 3U;
        const bool set_flags = (first & 0x10U) != 0U;
        if ((second & 0x8000U) != 0U || rd == 15U || rn == 15U || rm == 15U)
            return undefined();
        const ShiftResult shifted = shift(registers_[rm], static_cast<ShiftType>(shift_kind),
                                          amount, true, (cpsr_ & cpsr::C) != 0U);
        const std::uint32_t lhs = registers_[rn];
        const std::uint32_t rhs = shifted.value;
        std::uint32_t value = 0U;
        ArithmeticResult arithmetic{};
        bool arithmetic_result = false;
        bool logical_result = false;
        switch (operation) {
        case 0U: value = lhs & rhs; logical_result = true; break;
        case 1U: value = lhs & ~rhs; logical_result = true; break;
        case 2U: value = lhs | rhs; logical_result = true; break;
        case 3U: value = lhs | ~rhs; logical_result = true; break;
        case 4U: value = lhs ^ rhs; logical_result = true; break;
        case 5U: arithmetic = add_with_carry(lhs, rhs, false); value = arithmetic.value; arithmetic_result = true; break;
        case 6U: arithmetic = add_with_carry(lhs, rhs, (cpsr_ & cpsr::C) != 0U); value = arithmetic.value; arithmetic_result = true; break;
        case 7U: arithmetic = add_with_carry(lhs, ~rhs, (cpsr_ & cpsr::C) != 0U); value = arithmetic.value; arithmetic_result = true; break;
        case 8U: arithmetic = add_with_carry(lhs, ~rhs, true); value = arithmetic.value; arithmetic_result = true; break;
        case 9U: arithmetic = add_with_carry(rhs, ~lhs, true); value = arithmetic.value; arithmetic_result = true; break;
        default: return undefined();
        }
        registers_[rd] = value;
        if (set_flags) {
            if (arithmetic_result) set_nzcv(arithmetic);
            else if (logical_result) set_nzc(value, shifted.carry);
        }
        return StepStatus::Executed;
    }

    // Immediate-offset LDR/STR, byte/halfword variants and signed loads.
    const std::uint16_t load_store_encoding = first & 0xFFF0U;
    enum class Transfer : std::uint8_t { None, Str, Ldr, Strb, Ldrb, Strh, Ldrh, Ldrsb, Ldrsh };
    Transfer transfer = Transfer::None;
    switch (load_store_encoding) {
    case 0xF8C0U: transfer = Transfer::Str; break;
    case 0xF8D0U: transfer = Transfer::Ldr; break;
    case 0xF880U: transfer = Transfer::Strb; break;
    case 0xF890U: transfer = Transfer::Ldrb; break;
    case 0xF8A0U: transfer = Transfer::Strh; break;
    case 0xF8B0U: transfer = Transfer::Ldrh; break;
    case 0xF990U: transfer = Transfer::Ldrsb; break;
    case 0xF9B0U: transfer = Transfer::Ldrsh; break;
    default: break;
    }
    if (transfer != Transfer::None) {
        const unsigned rn = first & 0xFU;
        const unsigned rt = (second >> 12U) & 0xFU;
        const std::uint32_t immediate = second & 0x0FFFU;
        const bool word_load = transfer == Transfer::Ldr;
        const bool load = word_load || transfer == Transfer::Ldrb || transfer == Transfer::Ldrh ||
                          transfer == Transfer::Ldrsb || transfer == Transfer::Ldrsh;
        if (rt == 13U || (rt == 15U && !word_load) || (rn == 15U && !load))
            return undefined();
        const std::uint32_t base = rn == 15U ? ((current_address + 4U) & ~3U) : registers_[rn];
        const std::uint32_t address = base + immediate;
        if (transfer == Transfer::Str || transfer == Transfer::Ldr) {
            if (!check_data_alignment(address, 4U, current_address, result)) {
                result.exception = CpuException::DataAbort;
                return StepStatus::ExceptionTaken;
            }
        } else if (transfer == Transfer::Strh || transfer == Transfer::Ldrh || transfer == Transfer::Ldrsh) {
            if (!check_data_alignment(address, 2U, current_address, result)) {
                result.exception = CpuException::DataAbort;
                return StepStatus::ExceptionTaken;
            }
        }
        if (transfer == Transfer::Str) {
            memory_.write32(address, registers_[rt], memory_privilege());
        } else if (transfer == Transfer::Ldr) {
            const std::uint32_t value = memory_.read32(address, memory_privilege());
            if (rt == 15U) write_pc(value, true); else registers_[rt] = value;
        } else if (transfer == Transfer::Strb) {
            memory_.write8(address, static_cast<std::uint8_t>(registers_[rt]), memory_privilege());
        } else if (transfer == Transfer::Ldrb) {
            registers_[rt] = memory_.read8(address, memory_privilege());
        } else if (transfer == Transfer::Strh) {
            memory_.write16(address, static_cast<std::uint16_t>(registers_[rt]), memory_privilege());
        } else if (transfer == Transfer::Ldrh) {
            registers_[rt] = memory_.read16(address, memory_privilege());
        } else if (transfer == Transfer::Ldrsb) {
            registers_[rt] = static_cast<std::uint32_t>(
                static_cast<std::int32_t>(static_cast<std::int8_t>(memory_.read8(address, memory_privilege()))));
        } else if (transfer == Transfer::Ldrsh) {
            registers_[rt] = static_cast<std::uint32_t>(
                static_cast<std::int32_t>(static_cast<std::int16_t>(memory_.read16(address, memory_privilege()))));
        }
        return StepStatus::Executed;
    }
    // Preserve the Stage 12 Thumb-2 CLZ T1 implementation.
    if ((first & 0xFFF0U) == 0xFAB0U && (second & 0xF0F0U) == 0xF080U) {
        const unsigned source_first = first & 0xFU;
        const unsigned rd = (second >> 8U) & 0xFU;
        const unsigned source_second = second & 0xFU;
        if (source_first != source_second || rd >= 13U || source_second >= 13U)
            return undefined();
        registers_[rd] = static_cast<std::uint32_t>(std::countl_zero(registers_[source_second]));
        return StepStatus::Executed;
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
