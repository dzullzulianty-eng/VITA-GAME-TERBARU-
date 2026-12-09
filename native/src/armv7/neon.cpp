#include "vitabru/armv7/cpu.hpp"

#include <array>
#include <cstdint>

namespace vitabru::armv7 {
namespace {
constexpr std::uint32_t kFpexcEnable = 1U << 30U;
using VectorBytes = std::array<std::uint8_t, 16U>;

[[nodiscard]] constexpr unsigned destination_d(std::uint32_t opcode) noexcept {
    return ((opcode >> 12U) & 0xFU) | (((opcode >> 22U) & 1U) << 4U);
}
[[nodiscard]] constexpr unsigned source_n_d(std::uint32_t opcode) noexcept {
    return ((opcode >> 16U) & 0xFU) | (((opcode >> 7U) & 1U) << 4U);
}
[[nodiscard]] constexpr unsigned source_m_d(std::uint32_t opcode) noexcept {
    return (opcode & 0xFU) | (((opcode >> 5U) & 1U) << 4U);
}
[[nodiscard]] constexpr bool valid_vector_register(unsigned d_register,
                                                    bool quadword) noexcept {
    return d_register < 32U &&
           (!quadword || ((d_register & 1U) == 0U && d_register <= 30U));
}
} // namespace

StepStatus Armv7Cpu::execute_neon(std::uint32_t opcode, std::uint32_t current_address,
                                  StepResult& result) {
    const auto undefined = [this, current_address, &result]() {
        raise_undefined(current_address);
        result.exception = CpuException::UndefinedInstruction;
        result.detail = "Unsupported, unavailable, or architecturally invalid Advanced SIMD instruction";
        return StepStatus::ExceptionTaken;
    };

    if (!config_.enable_neon || !config_.enable_vfp ||
        (fpexc_ & kFpexcEnable) == 0U) {
        return undefined();
    }

    const auto read_vector = [this](unsigned first_d, unsigned byte_count) {
        VectorBytes bytes{};
        for (unsigned i = 0U; i < byte_count; ++i) {
            const std::uint32_t word = vector_register_words_[first_d * 2U + i / 4U];
            bytes[i] = static_cast<std::uint8_t>((word >> ((i % 4U) * 8U)) & 0xFFU);
        }
        return bytes;
    };
    const auto write_vector = [this](unsigned first_d, unsigned byte_count,
                                     const VectorBytes& bytes) {
        for (unsigned i = 0U; i < byte_count; ++i) {
            const unsigned word_index = first_d * 2U + i / 4U;
            const unsigned shift = (i % 4U) * 8U;
            const std::uint32_t mask = 0xFFU << shift;
            vector_register_words_[word_index] =
                (vector_register_words_[word_index] & ~mask) |
                (static_cast<std::uint32_t>(bytes[i]) << shift);
        }
    };

    // VLD1/VST1 structure transfers: one D register or two consecutive D registers,
    // offset addressing only (Rm == PC), with no alignment qualifier.
    if ((opcode & 0x0E000000U) == 0x04000000U) {
        const bool load = (opcode & (1U << 21U)) != 0U;
        const unsigned rn = (opcode >> 16U) & 0xFU;
        const unsigned first_d = destination_d(opcode);
        const unsigned structure_type = (opcode >> 8U) & 0xFU;
        const unsigned alignment = (opcode >> 4U) & 0x3U;
        const unsigned rm = opcode & 0xFU;
        const unsigned register_count = structure_type == 7U ? 1U :
                                        structure_type == 10U ? 2U : 0U;
        if (rn == 15U || rm != 15U || alignment != 0U ||
            register_count == 0U || first_d + register_count > 32U) {
            return undefined();
        }

        const std::uint32_t base = registers_[rn];
        const std::uint64_t end = static_cast<std::uint64_t>(base) +
                                  static_cast<std::uint64_t>(register_count) * 8U;
        if (end > (1ULL << 32U)) {
            throw MemoryFault(base, load ? MemoryAccess::Read : MemoryAccess::Write,
                              MemoryFaultReason::AddressOverflow,
                              "NEON structure transfer wraps the 32-bit guest address space");
        }

        if (load) {
            VectorBytes staged{};
            for (unsigned i = 0U; i < register_count * 8U; ++i) {
                staged[i] = memory_.read8(base + i, memory_privilege());
            }
            for (unsigned reg = 0U; reg < register_count; ++reg) {
                VectorBytes part{};
                for (unsigned i = 0U; i < 8U; ++i) {
                    part[i] = staged[reg * 8U + i];
                }
                write_vector(first_d + reg, 8U, part);
            }
        } else {
            for (unsigned reg = 0U; reg < register_count; ++reg) {
                const VectorBytes part = read_vector(first_d + reg, 8U);
                for (unsigned i = 0U; i < 8U; ++i) {
                    memory_.write8(base + reg * 8U + i, part[i], memory_privilege());
                }
            }
        }
        result.detail = load ? "NEON VLD1 structure load" : "NEON VST1 structure store";
        return StepStatus::Executed;
    }

    // VEXT.8: extract a byte window from the concatenation of two D or Q vectors.
    if ((opcode & 0xFFB00010U) == 0xF2B00000U) {
        const bool quadword = (opcode & (1U << 6U)) != 0U;
        const unsigned byte_count = quadword ? 16U : 8U;
        const unsigned vd = destination_d(opcode);
        const unsigned vn = source_n_d(opcode);
        const unsigned vm = source_m_d(opcode);
        const unsigned offset = (opcode >> 8U) & 0xFU;
        if (!valid_vector_register(vd, quadword) ||
            !valid_vector_register(vn, quadword) ||
            !valid_vector_register(vm, quadword) || offset >= byte_count) {
            return undefined();
        }

        const VectorBytes left = read_vector(vn, byte_count);
        const VectorBytes right = read_vector(vm, byte_count);
        VectorBytes output{};
        for (unsigned i = 0U; i < byte_count; ++i) {
            const unsigned source_index = i + offset;
            output[i] = source_index < byte_count
                ? left[source_index]
                : right[source_index - byte_count];
        }
        write_vector(vd, byte_count, output);
        result.detail = "NEON VEXT.8 byte-lane extraction";
        return StepStatus::Executed;
    }

    // VREV16/32/64 reverse bytes within 16-, 32-, or 64-bit groups.
    if ((opcode & 0xFFBF0000U) == 0xF3B00000U) {
        const unsigned operation = (opcode >> 7U) & 0xFU;
        const unsigned group_bytes = operation == 0U ? 8U :
                                     operation == 1U ? 4U :
                                     operation == 2U ? 2U : 0U;
        const bool quadword = (opcode & (1U << 6U)) != 0U;
        const unsigned byte_count = quadword ? 16U : 8U;
        const unsigned vd = destination_d(opcode);
        const unsigned vm = source_m_d(opcode);
        if (group_bytes == 0U || !valid_vector_register(vd, quadword) ||
            !valid_vector_register(vm, quadword)) {
            return undefined();
        }

        const VectorBytes input = read_vector(vm, byte_count);
        VectorBytes output{};
        for (unsigned base = 0U; base < byte_count; base += group_bytes) {
            for (unsigned lane_byte = 0U; lane_byte < group_bytes; ++lane_byte) {
                output[base + lane_byte] =
                    input[base + group_bytes - 1U - lane_byte];
            }
        }
        write_vector(vd, byte_count, output);
        result.detail = "NEON VREV byte-lane permutation";
        return StepStatus::Executed;
    }

    // VDUP.{8,16,32}: duplicate one scalar lane from a D register to D or Q.
    if ((opcode & 0xFFB00F90U) == 0xF3B00C00U) {
        const unsigned immediate = (opcode >> 16U) & 0xFU;
        unsigned element_bytes = 0U;
        unsigned lane = 0U;
        if ((immediate & 1U) != 0U) {
            element_bytes = 1U;
            lane = immediate >> 1U;
        } else if ((immediate & 2U) != 0U) {
            element_bytes = 2U;
            lane = immediate >> 2U;
        } else if ((immediate & 4U) != 0U) {
            element_bytes = 4U;
            lane = immediate >> 3U;
        } else {
            return undefined();
        }

        const bool quadword = (opcode & (1U << 6U)) != 0U;
        const unsigned byte_count = quadword ? 16U : 8U;
        const unsigned vd = destination_d(opcode);
        const unsigned vm = source_m_d(opcode);
        if (!valid_vector_register(vd, quadword) || vm >= 32U ||
            lane >= 8U / element_bytes) {
            return undefined();
        }

        const VectorBytes source = read_vector(vm, 8U);
        VectorBytes output{};
        const unsigned source_offset = lane * element_bytes;
        for (unsigned i = 0U; i < byte_count; i += element_bytes) {
            for (unsigned j = 0U; j < element_bytes; ++j) {
                output[i + j] = source[source_offset + j];
            }
        }
        write_vector(vd, byte_count, output);
        result.detail = "NEON VDUP scalar-lane broadcast";
        return StepStatus::Executed;
    }

    // Three-register, same-length integer SIMD operations.
    if ((opcode & 0xFE800000U) == 0xF2000000U) {
        const unsigned operation = (opcode >> 8U) & 0xFU;
        const bool subtract = (opcode & (1U << 24U)) != 0U;
        const bool op1 = (opcode & (1U << 4U)) != 0U;
        const bool add = operation == 8U && !op1 && !subtract;
        const bool sub = operation == 8U && !op1 && subtract;
        const bool multiply = operation == 9U && op1 && !subtract;
        const bool equal = operation == 8U && op1 && subtract;
        if (!add && !sub && !multiply && !equal) {
            return undefined();
        }

        const unsigned size = (opcode >> 20U) & 0x3U;
        if (size > 2U) return undefined();
        const unsigned element_bytes = 1U << size;
        const bool quadword = (opcode & (1U << 6U)) != 0U;
        const unsigned byte_count = quadword ? 16U : 8U;
        const unsigned vd = destination_d(opcode);
        const unsigned vn = source_n_d(opcode);
        const unsigned vm = source_m_d(opcode);
        if (!valid_vector_register(vd, quadword) ||
            !valid_vector_register(vn, quadword) ||
            !valid_vector_register(vm, quadword)) {
            return undefined();
        }

        const VectorBytes lhs = read_vector(vn, byte_count);
        const VectorBytes rhs = read_vector(vm, byte_count);
        VectorBytes output{};
        const unsigned lane_count = byte_count / element_bytes;
        const unsigned lane_bits = element_bytes * 8U;
        const std::uint64_t lane_mask = lane_bits == 32U
            ? 0xFFFFFFFFULL : ((1ULL << lane_bits) - 1ULL);

        for (unsigned lane = 0U; lane < lane_count; ++lane) {
            std::uint64_t left = 0U;
            std::uint64_t right = 0U;
            const unsigned offset = lane * element_bytes;
            for (unsigned i = 0U; i < element_bytes; ++i) {
                left |= static_cast<std::uint64_t>(lhs[offset + i]) << (i * 8U);
                right |= static_cast<std::uint64_t>(rhs[offset + i]) << (i * 8U);
            }

            std::uint64_t value = 0U;
            if (add) value = (left + right) & lane_mask;
            else if (sub) value = (left - right) & lane_mask;
            else if (multiply) value = (left * right) & lane_mask;
            else value = left == right ? lane_mask : 0U;

            for (unsigned i = 0U; i < element_bytes; ++i) {
                output[offset + i] = static_cast<std::uint8_t>(value >> (i * 8U));
            }
        }

        write_vector(vd, byte_count, output);
        result.detail = add ? "NEON VADD integer lanes" :
                        sub ? "NEON VSUB integer lanes" :
                        multiply ? "NEON VMUL integer lanes" :
                                   "NEON VCEQ integer lanes";
        return StepStatus::Executed;
    }

    return undefined();
}

} // namespace vitabru::armv7
