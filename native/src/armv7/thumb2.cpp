#include "vitabru/armv7/cpu.hpp"

#include <bit>
#include <cstdint>

namespace vitabru::armv7 {
namespace {
[[nodiscard]] constexpr std::int32_t sign_extend(std::uint32_t value, unsigned bits) noexcept {
    const std::uint64_t mask = (std::uint64_t{1} << bits) - 1U;
    const std::uint64_t sign = std::uint64_t{1} << (bits - 1U);
    std::int64_t extended = static_cast<std::int64_t>(static_cast<std::uint64_t>(value) & mask);
    if ((static_cast<std::uint64_t>(extended) & sign) != 0U)
        extended -= static_cast<std::int64_t>(std::uint64_t{1} << bits);
    return static_cast<std::int32_t>(extended);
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

    // CLZ (Thumb-2 CLZ T1), retained from the Stage 12 decoder.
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

} // namespace vitabru::armv7
