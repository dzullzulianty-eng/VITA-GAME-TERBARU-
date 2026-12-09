#include "vitabru/armv7/cpu.hpp"

#include <bit>
#include <cstdint>
#include <limits>

namespace vitabru::armv7 {
namespace {
[[nodiscard]] constexpr std::uint32_t rotate_right(std::uint32_t value, unsigned amount) noexcept {
    amount &= 31U;
    if (amount == 0U) return value;
    return (value >> amount) | (value << (32U - amount));
}
[[nodiscard]] constexpr std::int32_t sign_extend_26(std::uint32_t value) noexcept {
    value &= 0x03FFFFFFU;
    return static_cast<std::int32_t>((value ^ 0x02000000U) - 0x02000000U);
}
[[nodiscard]] constexpr std::uint32_t make_byte_field_mask(std::uint32_t fields) noexcept {
    std::uint32_t mask = 0U;
    if ((fields & 0x1U) != 0U) mask |= 0x000000FFU;
    if ((fields & 0x2U) != 0U) mask |= 0x0000FF00U;
    if ((fields & 0x4U) != 0U) mask |= 0x00FF0000U;
    if ((fields & 0x8U) != 0U) mask |= 0xFF000000U;
    return mask;
}
}
StepStatus Armv7Cpu::execute_arm(std::uint32_t opcode, std::uint32_t current_address, StepResult& result) {
    const std::uint8_t condition = static_cast<std::uint8_t>(opcode >> 28U);
    const bool unconditional_space = condition == 0xFU;
    auto undefined = [this, current_address, &result]() {
        raise_undefined(current_address); result.exception = CpuException::UndefinedInstruction;
        result.detail = "Unsupported or architecturally invalid ARM instruction";
        return StepStatus::ExceptionTaken;
    };
    if (unconditional_space && (opcode & 0x0E000000U) == 0x0A000000U) {
        const std::uint32_t encoded = ((opcode & 0x00FFFFFFU) << 2U) | ((opcode >> 23U) & 0x2U);
        const std::int32_t displacement = sign_extend_26(encoded);
        registers_[14] = current_address + 4U; cpsr_ |= cpsr::T;
        pc_ = static_cast<std::uint32_t>(static_cast<std::int64_t>(pc_) + 4LL + displacement) & ~1U;
        return StepStatus::Executed;
    }
    if (unconditional_space) {
        const std::uint32_t unconditional_class = opcode & 0x0E000000U;
        if (unconditional_class == 0x02000000U || unconditional_class == 0x04000000U)
            return execute_neon(opcode, current_address, result);
        return undefined();
    }
    if (!condition_passed(condition, cpsr_))
        return StepStatus::ConditionFailed;

    const std::uint32_t coprocessor_class = opcode & 0x0F000E00U;
    if (coprocessor_class == 0x0E000A00U || coprocessor_class == 0x0D000A00U)
        return execute_vfp(opcode, current_address, result);

    if ((opcode & 0x0FFFFFF0U) == 0x012FFF10U || (opcode & 0x0FFFFFF0U) == 0x012FFF30U) {
        const bool link = (opcode & 0x20U) != 0U; const unsigned rm = opcode & 0xFU;
        if (rm == 15U) return undefined();
        const std::uint32_t target = read_operand_register(rm);
        if (link) registers_[14] = current_address + 4U;
        write_pc(target, true); return StepStatus::Executed;
    }
    // ARMv7 MOVW/MOVT (immediate) used by import veneers to materialize 32-bit targets.
    const std::uint32_t wide_move = opcode & 0x0FF00000U;
    if (wide_move == 0x03000000U || wide_move == 0x03400000U) {
        const unsigned rd = (opcode >> 12U) & 0xFU;
        if (rd == 15U) return undefined();
        const std::uint32_t immediate =
            ((opcode >> 4U) & 0xF000U) | (opcode & 0x0FFFU);
        if (wide_move == 0x03000000U) {
            registers_[rd] = immediate;
        } else {
            registers_[rd] = (registers_[rd] & 0x0000FFFFU) | (immediate << 16U);
        }
        return StepStatus::Executed;
    }
    if ((opcode & 0x0FBF0FFFU) == 0x010F0000U) {
        const bool read_spsr = (opcode & (1U << 22U)) != 0U;
        const unsigned rd = (opcode >> 12U) & 0xFU;
        if (rd == 15U || (read_spsr && !mode_has_spsr(mode()))) return undefined();
        registers_[rd] = read_spsr ? current_spsr() : cpsr_; return StepStatus::Executed;
    }
    const std::uint32_t msr_encoding = opcode & 0x0DB0F000U;
    if (msr_encoding == 0x0120F000U || msr_encoding == 0x0320F000U) {
        const bool immediate = (opcode & (1U << 25U)) != 0U;
        const bool write_spsr = (opcode & (1U << 22U)) != 0U;
        const std::uint32_t fields = (opcode >> 16U) & 0xFU;
        if (fields == 0U || (write_spsr && !mode_has_spsr(mode()))) return undefined();
        std::uint32_t operand = 0U;
        if (immediate) {
            const unsigned rotate = ((opcode >> 8U) & 0xFU) * 2U;
            operand = rotate_right(opcode & 0xFFU, rotate);
        } else operand = read_operand_register(opcode & 0xFU);
        std::uint32_t mask = make_byte_field_mask(fields);
        if (write_spsr) {
            const std::uint32_t old = current_spsr();
            set_current_spsr((old & ~mask) | (operand & mask));
        } else {
            if (mode() == CpuMode::User) mask &= 0xFF000000U;
            const std::uint32_t updated = (cpsr_ & ~mask) | (operand & mask);
            if (!decode_mode(updated).has_value()) return undefined();
            set_cpsr_value(updated);
        }
        return StepStatus::Executed;
    }
    if ((opcode & 0x0F000000U) == 0x0F000000U) {
        raise_svc(current_address, false); result.exception = CpuException::SupervisorCall;
        result.detail = "ARM SVC instruction"; return StepStatus::ExceptionTaken;
    }
    // A32 signed saturating arithmetic (QADD/QSUB/QDADD/QDSUB).
    if ((opcode & 0x0F9000F0U) == 0x01000050U) {
        const unsigned operation = (opcode >> 21U) & 0x3U;
        const unsigned rn = (opcode >> 16U) & 0xFU;
        const unsigned rd = (opcode >> 12U) & 0xFU;
        const unsigned rm = opcode & 0xFU;
        if (rn == 15U || rd == 15U || rm == 15U) return undefined();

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
        const std::int32_t rhs = operation >= 2U
            ? saturate(second * 2, saturated)
            : static_cast<std::int32_t>(second);
        const bool subtract = operation == 1U || operation == 3U;
        const std::int32_t output = saturate(subtract ? first - rhs : first + rhs, saturated);
        registers_[rd] = static_cast<std::uint32_t>(output);
        if (saturated) cpsr_ |= cpsr::Q;
        return StepStatus::Executed;
    }

    // A32 bitfield insert/clear and signed/unsigned bitfield extract.
    const std::uint32_t bitfield_encoding = opcode & 0x0FE00070U;
    if (bitfield_encoding == 0x07C00010U) { // BFI / BFC
        const unsigned msb = (opcode >> 16U) & 0x1FU;
        const unsigned rd = (opcode >> 12U) & 0xFU;
        const unsigned lsb = (opcode >> 7U) & 0x1FU;
        const unsigned rn = opcode & 0xFU;
        if (rd == 15U || msb < lsb) return undefined();
        const unsigned width = msb - lsb + 1U;
        const std::uint32_t field_mask = width == 32U ? 0xFFFFFFFFU : ((1U << width) - 1U);
        const std::uint32_t destination_mask = field_mask << lsb;
        const std::uint32_t source = rn == 15U ? 0U : registers_[rn];
        registers_[rd] = (registers_[rd] & ~destination_mask) |
                         ((source & field_mask) << lsb);
        return StepStatus::Executed;
    }
    if (bitfield_encoding == 0x07A00050U || bitfield_encoding == 0x07E00050U) { // SBFX / UBFX
        const unsigned width_minus_one = (opcode >> 16U) & 0x1FU;
        const unsigned rd = (opcode >> 12U) & 0xFU;
        const unsigned lsb = (opcode >> 7U) & 0x1FU;
        const unsigned rn = opcode & 0xFU;
        const unsigned width = width_minus_one + 1U;
        if (rd == 15U || rn == 15U || lsb + width > 32U) return undefined();
        const std::uint32_t field_mask = width == 32U ? 0xFFFFFFFFU : ((1U << width) - 1U);
        std::uint32_t value = (registers_[rn] >> lsb) & field_mask;
        if (bitfield_encoding == 0x07A00050U && width < 32U &&
            (value & (1U << (width - 1U))) != 0U) value |= ~field_mask;
        registers_[rd] = value;
        return StepStatus::Executed;
    }

    // ARMv7 long multiply: UMULL, UMLAL, SMULL and SMLAL.
    if ((opcode & 0x0F8000F0U) == 0x00800090U) {
        const bool signed_multiply = (opcode & (1U << 22U)) != 0U;
        const bool accumulate = (opcode & (1U << 21U)) != 0U;
        const bool set_flags = (opcode & (1U << 20U)) != 0U;
        const unsigned rd_hi = (opcode >> 16U) & 0xFU;
        const unsigned rd_lo = (opcode >> 12U) & 0xFU;
        const unsigned rs = (opcode >> 8U) & 0xFU;
        const unsigned rm = opcode & 0xFU;
        if (rd_hi == 15U || rd_lo == 15U || rd_hi == rd_lo || rs == 15U || rm == 15U)
            return undefined();

        const std::uint32_t lhs = registers_[rm];
        const std::uint32_t rhs = registers_[rs];
        std::uint64_t product = 0U;
        if (signed_multiply) {
            const auto signed_lhs = static_cast<std::int64_t>(static_cast<std::int32_t>(lhs));
            const auto signed_rhs = static_cast<std::int64_t>(static_cast<std::int32_t>(rhs));
            product = static_cast<std::uint64_t>(signed_lhs * signed_rhs);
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

    // ARMv7 CLZ, byte/bit reversal, and sign/zero extension families.
    if ((opcode & 0x0FFF0FF0U) == 0x016F0F10U) {
        const unsigned rd = (opcode >> 12U) & 0xFU;
        const unsigned rm = opcode & 0xFU;
        if (rd == 15U || rm == 15U) return undefined();
        registers_[rd] = static_cast<std::uint32_t>(std::countl_zero(registers_[rm]));
        return StepStatus::Executed;
    }

    const std::uint32_t reverse_encoding = opcode & 0x0FFF0FF0U;
    if (reverse_encoding == 0x06BF0F30U || reverse_encoding == 0x06BF0FB0U ||
        reverse_encoding == 0x06FF0F30U || reverse_encoding == 0x06FF0FB0U) {
        const unsigned rd = (opcode >> 12U) & 0xFU;
        const unsigned rm = opcode & 0xFU;
        if (rd == 15U || rm == 15U) return undefined();
        const std::uint32_t value = registers_[rm];
        std::uint32_t output = 0U;
        if (reverse_encoding == 0x06BF0F30U) {
            output = ((value & 0x000000FFU) << 24U) |
                     ((value & 0x0000FF00U) << 8U) |
                     ((value & 0x00FF0000U) >> 8U) |
                     ((value & 0xFF000000U) >> 24U);
        } else if (reverse_encoding == 0x06BF0FB0U) {
            output = ((value & 0x00FF00FFU) << 8U) |
                     ((value & 0xFF00FF00U) >> 8U);
        } else if (reverse_encoding == 0x06FF0F30U) {
            output = value;
            output = ((output >> 1U) & 0x55555555U) | ((output & 0x55555555U) << 1U);
            output = ((output >> 2U) & 0x33333333U) | ((output & 0x33333333U) << 2U);
            output = ((output >> 4U) & 0x0F0F0F0FU) | ((output & 0x0F0F0F0FU) << 4U);
            output = ((output >> 8U) & 0x00FF00FFU) | ((output & 0x00FF00FFU) << 8U);
            output = (output >> 16U) | (output << 16U);
        } else {
            const std::uint32_t halfword = ((value & 0xFFU) << 8U) | ((value >> 8U) & 0xFFU);
            output = (halfword & 0x8000U) != 0U ? (halfword | 0xFFFF0000U) : halfword;
        }
        registers_[rd] = output;
        return StepStatus::Executed;
    }

    const std::uint32_t extend_encoding = opcode & 0x0FF003F0U;
    if (extend_encoding == 0x06A00070U || extend_encoding == 0x06B00070U ||
        extend_encoding == 0x06E00070U || extend_encoding == 0x06F00070U) {
        const unsigned rd = (opcode >> 12U) & 0xFU;
        const unsigned rn = (opcode >> 16U) & 0xFU;
        const unsigned rm = opcode & 0xFU;
        if (rd == 15U || rm == 15U) return undefined();

        const unsigned rotation = ((opcode >> 10U) & 0x3U) * 8U;
        const std::uint32_t rotated = rotate_right(registers_[rm], rotation);
        std::uint32_t extended = 0U;
        const bool halfword = extend_encoding == 0x06B00070U || extend_encoding == 0x06F00070U;
        const bool signed_extend = extend_encoding == 0x06A00070U || extend_encoding == 0x06B00070U;
        if (halfword) {
            const std::uint32_t half = rotated & 0xFFFFU;
            extended = signed_extend && (half & 0x8000U) != 0U ? (half | 0xFFFF0000U) : half;
        } else {
            const std::uint32_t byte = rotated & 0xFFU;
            extended = signed_extend && (byte & 0x80U) != 0U ? (byte | 0xFFFFFF00U) : byte;
        }
        if (rn != 15U) extended += registers_[rn];
        registers_[rd] = extended;
        return StepStatus::Executed;
    }

    if ((opcode & 0x0FC000F0U) == 0x00000090U) {
        const bool accumulate = (opcode & (1U << 21U)) != 0U;
        const bool set_flags = (opcode & (1U << 20U)) != 0U;
        const unsigned rd = (opcode >> 16U) & 0xFU, ra = (opcode >> 12U) & 0xFU;
        const unsigned rs = (opcode >> 8U) & 0xFU, rm = opcode & 0xFU;
        if (rd == 15U || rs == 15U || rm == 15U || (accumulate && ra == 15U)) return undefined();
        std::uint32_t value = registers_[rm] * registers_[rs];
        if (accumulate) value += registers_[ra];
        registers_[rd] = value; if (set_flags) set_nz(value);
        return StepStatus::Executed;
    }
    if ((opcode & 0x0E000090U) == 0x00000090U && (opcode & 0x60U) != 0U) {
        const bool immediate_offset = (opcode & (1U << 22U)) != 0U;
        const bool pre_index = (opcode & (1U << 24U)) != 0U;
        const bool add_offset = (opcode & (1U << 23U)) != 0U;
        const bool writeback_bit = (opcode & (1U << 21U)) != 0U;
        const bool load = (opcode & (1U << 20U)) != 0U;
        const unsigned rn = (opcode >> 16U) & 0xFU, rd = (opcode >> 12U) & 0xFU;
        const unsigned sh = (opcode >> 5U) & 0x3U;
        const bool writeback = !pre_index || writeback_bit;
        if (rn == 15U && writeback) return undefined();
        if (rd == 15U) return undefined();
        if (writeback && load && rn == rd) return undefined();
        if (!load && sh != 1U) return undefined();
        if (load && sh == 0U) return undefined();
        std::uint32_t offset = 0U;
        if (immediate_offset) offset = ((opcode >> 4U) & 0xF0U) | (opcode & 0xFU);
        else { if ((opcode & 0xFU) == 15U) return undefined(); offset = read_operand_register(opcode & 0xFU); }
        const std::uint32_t base = read_operand_register(rn);
        const std::uint32_t adjusted = add_offset ? base + offset : base - offset;
        const std::uint32_t address = pre_index ? adjusted : base;
        if (writeback && rn == rd && load) return undefined();
        const unsigned access_size = (sh == 2U) ? 1U : 2U;
        if (access_size == 2U && !check_data_alignment(address, 2U, current_address, result)) {
            result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken;
        }
        if (!load) memory_.write16(address, static_cast<std::uint16_t>(read_store_register(rd, current_address)), memory_privilege());
        else {
            std::uint32_t value = 0U;
            if (sh == 1U) value = memory_.read16(address, memory_privilege());
            else if (sh == 2U) value = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(memory_.read8(address, memory_privilege()))));
            else value = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(memory_.read16(address, memory_privilege()))));
            registers_[rd] = value;
        }
        if (writeback) registers_[rn] = adjusted;
        return StepStatus::Executed;
    }
    if ((opcode & 0x0C000000U) == 0x04000000U) {
        const bool register_offset = (opcode & (1U << 25U)) != 0U;
        const bool pre_index = (opcode & (1U << 24U)) != 0U, add_offset = (opcode & (1U << 23U)) != 0U;
        const bool byte = (opcode & (1U << 22U)) != 0U, writeback_bit = (opcode & (1U << 21U)) != 0U;
        const bool load = (opcode & (1U << 20U)) != 0U;
        const unsigned rn = (opcode >> 16U) & 0xFU, rd = (opcode >> 12U) & 0xFU;
        const bool writeback = !pre_index || writeback_bit;
        if (register_offset && (opcode & (1U << 4U)) != 0U) return undefined();
        if (!pre_index && writeback_bit) return undefined();
        if (rn == 15U && writeback) return undefined();
        if (load && byte && rd == 15U) return undefined();
        if (load && writeback && rn == rd) return undefined();
        std::uint32_t offset = opcode & 0xFFFU;
        if (register_offset) {
            const unsigned rm = opcode & 0xFU, shift_amount = (opcode >> 7U) & 0x1FU;
            const unsigned shift_kind = (opcode >> 5U) & 0x3U;
            if (rm == 15U) return undefined();
            offset = shift(read_operand_register(rm), static_cast<ShiftType>(shift_kind), shift_amount,
                           true, (cpsr_ & cpsr::C) != 0U).value;
        }
        const std::uint32_t base = read_operand_register(rn);
        const std::uint32_t adjusted = add_offset ? base + offset : base - offset;
        const std::uint32_t address = pre_index ? adjusted : base;
        if (!byte && !check_data_alignment(address, 4U, current_address, result)) {
            result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken;
        }
        if (load) {
            const std::uint32_t value = byte ? memory_.read8(address, memory_privilege()) : memory_.read32(address, memory_privilege());
            if (rd == 15U) write_pc(value, true); else registers_[rd] = value;
        } else {
            const std::uint32_t value = read_store_register(rd, current_address);
            if (byte) memory_.write8(address, static_cast<std::uint8_t>(value & 0xFFU), memory_privilege());
            else memory_.write32(address, value, memory_privilege());
        }
        if (writeback) registers_[rn] = adjusted;
        return StepStatus::Executed;
    }
    if ((opcode & 0x0E000000U) == 0x08000000U) {
        const bool pre_index = (opcode & (1U << 24U)) != 0U, increment = (opcode & (1U << 23U)) != 0U;
        const bool user_or_restore = (opcode & (1U << 22U)) != 0U, writeback = (opcode & (1U << 21U)) != 0U;
        const bool load = (opcode & (1U << 20U)) != 0U;
        const unsigned rn = (opcode >> 16U) & 0xFU;
        const std::uint16_t list = static_cast<std::uint16_t>(opcode & 0xFFFFU);
        const unsigned count = std::popcount(list); const bool includes_pc = (list & 0x8000U) != 0U;
        if (count == 0U || rn == 15U || (writeback && (list & (1U << rn)) != 0U)) return undefined();
        if (user_or_restore && load && includes_pc && !mode_has_spsr(mode())) return undefined();
        const std::uint32_t base = registers_[rn];
        if (!check_data_alignment(base, 4U, current_address, result)) {
            result.exception = CpuException::DataAbort; return StepStatus::ExceptionTaken;
        }
        const std::uint32_t byte_count = count * 4U;
        std::uint32_t address = increment ? base + (pre_index ? 4U : 0U)
                                         : base - byte_count + (pre_index ? 0U : 4U);
        const std::uint32_t updated_base = increment ? base + byte_count : base - byte_count;
        std::uint32_t loaded_pc = 0U;
        for (unsigned reg = 0U; reg < 16U; ++reg) {
            if ((list & (1U << reg)) == 0U) continue;
            if (load) {
                const std::uint32_t value = memory_.read32(address, memory_privilege());
                if (reg == 15U) loaded_pc = value;
                else if (user_or_restore && !includes_pc) write_user_register(reg, value);
                else registers_[reg] = value;
            } else {
                std::uint32_t value = reg == 15U ? current_address + 12U
                    : (user_or_restore ? read_user_register(reg) : registers_[reg]);
                memory_.write32(address, value, memory_privilege());
            }
            address += 4U;
        }
        if (writeback) registers_[rn] = updated_base;
        if (load && includes_pc) {
            if (user_or_restore) { if (!restore_cpsr_from_spsr()) return undefined(); write_pc(loaded_pc, false); }
            else write_pc(loaded_pc, true);
        }
        return StepStatus::Executed;
    }
    if ((opcode & 0x0E000000U) == 0x0A000000U) {
        const bool link = (opcode & (1U << 24U)) != 0U;
        const std::int32_t displacement = static_cast<std::int32_t>(opcode << 8U) >> 6U;
        if (link) registers_[14] = current_address + 4U;
        pc_ = static_cast<std::uint32_t>(static_cast<std::int64_t>(pc_) + 4LL + displacement) & ~3U;
        return StepStatus::Executed;
    }
    if ((opcode & 0x0C000000U) == 0x00000000U) {
        const bool immediate = (opcode & (1U << 25U)) != 0U;
        const unsigned operation = (opcode >> 21U) & 0xFU;
        const bool set_flags = (opcode & (1U << 20U)) != 0U;
        const unsigned rn = (opcode >> 16U) & 0xFU, rd = (opcode >> 12U) & 0xFU;
        const bool test_operation = operation >= 8U && operation <= 11U;
        if (!test_operation && rd == 15U && set_flags && !mode_has_spsr(mode())) return undefined();
        std::uint32_t operand2 = 0U; bool shifter_carry = (cpsr_ & cpsr::C) != 0U;
        if (immediate) {
            const unsigned rotate = ((opcode >> 8U) & 0xFU) * 2U;
            operand2 = rotate_right(opcode & 0xFFU, rotate);
            if (rotate != 0U) shifter_carry = (operand2 & 0x80000000U) != 0U;
        } else {
            const unsigned rm = opcode & 0xFU, shift_kind = (opcode >> 5U) & 0x3U;
            const bool shift_by_register = (opcode & (1U << 4U)) != 0U;
            if (shift_by_register && (opcode & (1U << 7U)) != 0U) return undefined();
            unsigned amount = (opcode >> 7U) & 0x1FU;
            if (shift_by_register) {
                const unsigned rs = (opcode >> 8U) & 0xFU;
                if (rs == 15U) return undefined();
                amount = registers_[rs] & 0xFFU;
            }
            const ShiftResult shifted = shift(read_operand_register(rm), static_cast<ShiftType>(shift_kind),
                                              amount, !shift_by_register, (cpsr_ & cpsr::C) != 0U);
            operand2 = shifted.value; shifter_carry = shifted.carry;
        }
        const std::uint32_t operand1 = read_operand_register(rn);
        std::uint32_t value = 0U; ArithmeticResult arithmetic{};
        bool arithmetic_result = false, logical_result = false;
        switch (operation) {
        case 0x0: value = operand1 & operand2; logical_result = true; break;
        case 0x1: value = operand1 ^ operand2; logical_result = true; break;
        case 0x2: arithmetic = add_with_carry(operand1, ~operand2, true); value = arithmetic.value; arithmetic_result = true; break;
        case 0x3: arithmetic = add_with_carry(operand2, ~operand1, true); value = arithmetic.value; arithmetic_result = true; break;
        case 0x4: arithmetic = add_with_carry(operand1, operand2, false); value = arithmetic.value; arithmetic_result = true; break;
        case 0x5: arithmetic = add_with_carry(operand1, operand2, (cpsr_ & cpsr::C) != 0U); value = arithmetic.value; arithmetic_result = true; break;
        case 0x6: arithmetic = add_with_carry(operand1, ~operand2, (cpsr_ & cpsr::C) != 0U); value = arithmetic.value; arithmetic_result = true; break;
        case 0x7: arithmetic = add_with_carry(operand2, ~operand1, (cpsr_ & cpsr::C) != 0U); value = arithmetic.value; arithmetic_result = true; break;
        case 0x8: value = operand1 & operand2; logical_result = true; break;
        case 0x9: value = operand1 ^ operand2; logical_result = true; break;
        case 0xA: arithmetic = add_with_carry(operand1, ~operand2, true); value = arithmetic.value; arithmetic_result = true; break;
        case 0xB: arithmetic = add_with_carry(operand1, operand2, false); value = arithmetic.value; arithmetic_result = true; break;
        case 0xC: value = operand1 | operand2; logical_result = true; break;
        case 0xD: value = operand2; logical_result = true; break;
        case 0xE: value = operand1 & ~operand2; logical_result = true; break;
        case 0xF: value = ~operand2; logical_result = true; break;
        }
        if (!test_operation) {
            if (rd == 15U) {
                if (set_flags) { if (!restore_cpsr_from_spsr()) return undefined(); write_pc(value, false); }
                else write_pc(value, false);
            } else registers_[rd] = value;
        }
        if (set_flags && !(rd == 15U && !test_operation)) {
            if (arithmetic_result) set_nzcv(arithmetic);
            else if (logical_result) set_nzc(value, shifter_carry);
        }
        return StepStatus::Executed;
    }
    return undefined();
}
} // namespace vitabru::armv7
