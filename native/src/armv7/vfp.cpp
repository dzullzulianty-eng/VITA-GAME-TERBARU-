#include "vitabru/armv7/cpu.hpp"

#include <bit>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <utility>

namespace vitabru::armv7 {
namespace {
constexpr std::uint32_t kFpexcEnable = 1U << 30U;
constexpr std::uint32_t kFpscrNzcv = 0xF0000000U;
constexpr std::uint32_t kFpscrDn = 1U << 25U;
constexpr std::uint32_t kFpscrFz = 1U << 24U;
constexpr std::uint32_t kFpscrRModeMask = 3U << 22U;
constexpr std::uint32_t kFpscrIdc = 1U << 7U;
constexpr std::uint32_t kFpscrIxc = 1U << 4U;
constexpr std::uint32_t kFpscrUfc = 1U << 3U;
constexpr std::uint32_t kFpscrOfc = 1U << 2U;
constexpr std::uint32_t kFpscrDzc = 1U << 1U;
constexpr std::uint32_t kFpscrIoc = 1U;
constexpr std::uint32_t kFpscrWritableMask = 0xFFF79F9FU;

constexpr std::uint32_t kVfpBinaryMask = 0x0FB00E50U;
constexpr std::uint32_t kVfpUnaryMask = 0x0FBF0ED0U;
constexpr std::uint32_t kVfpCoreTransferMask = 0x0FF00F7FU;
constexpr std::uint32_t kVfpMemoryMask = 0x0F300F00U;
constexpr std::uint32_t kVfpSystemTransferMask = 0x0FFF0FFFU;

enum class BinaryOperation : std::uint8_t { Add, Subtract, Multiply, Divide };

[[nodiscard]] int host_rounding_mode(std::uint32_t fpscr) noexcept {
    switch ((fpscr & kFpscrRModeMask) >> 22U) {
    case 0U: return FE_TONEAREST;
    case 1U: return FE_UPWARD;
    case 2U: return FE_DOWNWARD;
    case 3U: return FE_TOWARDZERO;
    }
    return FE_TONEAREST;
}

class ScopedHostFpEnvironment final {
public:
    explicit ScopedHostFpEnvironment(std::uint32_t fpscr) noexcept {
        saved_ = std::fegetenv(&environment_) == 0;
        if (saved_) {
            (void)std::feclearexcept(FE_ALL_EXCEPT);
            (void)std::fesetround(host_rounding_mode(fpscr));
        }
    }
    ScopedHostFpEnvironment(const ScopedHostFpEnvironment&) = delete;
    ScopedHostFpEnvironment& operator=(const ScopedHostFpEnvironment&) = delete;
    ~ScopedHostFpEnvironment() {
        if (saved_) (void)std::fesetenv(&environment_);
    }
    [[nodiscard]] int exceptions() const noexcept {
        return saved_ ? std::fetestexcept(FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW |
                                         FE_UNDERFLOW | FE_INEXACT) : 0;
    }
private:
    std::fenv_t environment_{};
    bool saved_{false};
};

template <typename Float>
[[nodiscard]] Float normalize_input(Float value, std::uint32_t& fpscr) noexcept {
    if (std::fpclassify(value) == FP_SUBNORMAL) {
        fpscr |= kFpscrIdc;
        if ((fpscr & kFpscrFz) != 0U)
            return std::copysign(static_cast<Float>(0), value);
    }
    return value;
}

template <typename Float>
[[nodiscard]] Float normalize_result(Float value, std::uint32_t fpscr) noexcept {
    if (std::isnan(value) && (fpscr & kFpscrDn) != 0U) {
        if constexpr (sizeof(Float) == sizeof(std::uint32_t))
            return std::bit_cast<Float>(0x7FC00000U);
        else
            return std::bit_cast<Float>(0x7FF8000000000000ULL);
    }
    return value;
}

template <typename Float>
[[nodiscard]] std::pair<Float, int> calculate_binary(Float lhs, Float rhs,
                                                      BinaryOperation operation,
                                                      std::uint32_t fpscr) noexcept {
    ScopedHostFpEnvironment environment(fpscr);
    volatile Float left = lhs;
    volatile Float right = rhs;
    volatile Float result{};
    switch (operation) {
    case BinaryOperation::Add: result = left + right; break;
    case BinaryOperation::Subtract: result = left - right; break;
    case BinaryOperation::Multiply: result = left * right; break;
    case BinaryOperation::Divide: result = left / right; break;
    }
    const Float value = result;
    return {value, environment.exceptions()};
}

template <typename Float>
[[nodiscard]] std::pair<Float, int> calculate_sqrt(Float input,
                                                   std::uint32_t fpscr) noexcept {
    ScopedHostFpEnvironment environment(fpscr);
    volatile Float operand = input;
    volatile Float result = std::sqrt(static_cast<Float>(operand));
    const Float value = result;
    return {value, environment.exceptions()};
}

void accumulate_fp_exceptions(std::uint32_t& fpscr, int host_flags) noexcept {
    if ((host_flags & FE_INVALID) != 0) fpscr |= kFpscrIoc;
    if ((host_flags & FE_DIVBYZERO) != 0) fpscr |= kFpscrDzc;
    if ((host_flags & FE_OVERFLOW) != 0) fpscr |= kFpscrOfc;
    if ((host_flags & FE_UNDERFLOW) != 0) fpscr |= kFpscrUfc;
    if ((host_flags & FE_INEXACT) != 0) fpscr |= kFpscrIxc;
}

template <typename Float>
[[nodiscard]] Float flush_result_if_requested(Float value, std::uint32_t& fpscr) noexcept {
    if ((fpscr & kFpscrFz) != 0U && std::fpclassify(value) == FP_SUBNORMAL) {
        fpscr |= kFpscrUfc | kFpscrIxc;
        return std::copysign(static_cast<Float>(0), value);
    }
    return normalize_result(value, fpscr);
}

[[nodiscard]] std::uint32_t single_destination(std::uint32_t opcode) noexcept {
    return (((opcode >> 12U) & 0xFU) << 1U) | ((opcode >> 22U) & 1U);
}
[[nodiscard]] std::uint32_t single_source_n(std::uint32_t opcode) noexcept {
    return (((opcode >> 16U) & 0xFU) << 1U) | ((opcode >> 7U) & 1U);
}
[[nodiscard]] std::uint32_t single_source_m(std::uint32_t opcode) noexcept {
    return ((opcode & 0xFU) << 1U) | ((opcode >> 5U) & 1U);
}
[[nodiscard]] std::uint32_t double_destination(std::uint32_t opcode) noexcept {
    return ((opcode >> 12U) & 0xFU) | (((opcode >> 22U) & 1U) << 4U);
}
[[nodiscard]] std::uint32_t double_source_n(std::uint32_t opcode) noexcept {
    return ((opcode >> 16U) & 0xFU) | (((opcode >> 7U) & 1U) << 4U);
}
[[nodiscard]] std::uint32_t double_source_m(std::uint32_t opcode) noexcept {
    return (opcode & 0xFU) | (((opcode >> 5U) & 1U) << 4U);
}

[[nodiscard]] bool is_signaling_nan(std::uint32_t bits) noexcept {
    const std::uint32_t fraction = bits & 0x007FFFFFU;
    return (bits & 0x7F800000U) == 0x7F800000U &&
           fraction != 0U && (fraction & 0x00400000U) == 0U;
}
[[nodiscard]] bool is_signaling_nan(std::uint64_t bits) noexcept {
    const std::uint64_t fraction = bits & 0x000FFFFFFFFFFFFFULL;
    return (bits & 0x7FF0000000000000ULL) == 0x7FF0000000000000ULL &&
           fraction != 0U && (fraction & 0x0008000000000000ULL) == 0U;
}
} // namespace

StepStatus Armv7Cpu::execute_vfp(std::uint32_t opcode, std::uint32_t current_address,
                                 StepResult& result) {
    const auto undefined = [this, current_address, &result]() {
        raise_undefined(current_address);
        result.exception = CpuException::UndefinedInstruction;
        result.detail = "Unsupported or unavailable VFPv3-D16 instruction";
        return StepStatus::ExceptionTaken;
    };

    if (!config_.enable_vfp) return undefined();

    // VMRS/VMSR transfer system registers independently of FPEXC.EN.
    const std::uint32_t system_key = opcode & kVfpSystemTransferMask;
    const bool vmrs_fpscr = system_key == 0x0EF10A10U;
    const bool vmrs_fpexc = system_key == 0x0EF80A10U;
    const bool vmsr_fpscr = system_key == 0x0EE10A10U;
    const bool vmsr_fpexc = system_key == 0x0EE80A10U;
    if (vmrs_fpscr || vmrs_fpexc || vmsr_fpscr || vmsr_fpexc) {
        const unsigned rt = (opcode >> 12U) & 0xFU;
        // FPEXC is the bootstrap control register; FPSCR transfers require
        // the extension to be enabled for this CPU context.
        if ((vmrs_fpscr || vmsr_fpscr) && (fpexc_ & kFpexcEnable) == 0U)
            return undefined();
        if (vmsr_fpscr || vmsr_fpexc) {
            if (rt == 15U) return undefined();
            if (vmsr_fpexc) {
                if (mode() == CpuMode::User) return undefined();
                fpexc_ = (fpexc_ & ~kFpexcEnable) |
                         (registers_[rt] & kFpexcEnable);
            } else {
                fpscr_ = registers_[rt] & kFpscrWritableMask;
            }
        } else {
            if (vmrs_fpexc && (mode() == CpuMode::User || rt == 15U))
                return undefined();
            const std::uint32_t value = vmrs_fpscr ? fpscr_ : fpexc_;
            if (rt == 15U) {
                if (!vmrs_fpscr) return undefined();
                cpsr_ = (cpsr_ & ~cpsr::NZCV) | (value & cpsr::NZCV);
            } else {
                registers_[rt] = value;
            }
        }
        return StepStatus::Executed;
    }

    // VMOV between a core register and one single-precision S register.
    const std::uint32_t core_transfer_key = opcode & kVfpCoreTransferMask;
    if (core_transfer_key == 0x0E000A10U || core_transfer_key == 0x0E100A10U) {
        if ((fpexc_ & kFpexcEnable) == 0U) return undefined();
        const unsigned rt = (opcode >> 12U) & 0xFU;
        const unsigned sn = (((opcode >> 16U) & 0xFU) << 1U) |
                            ((opcode >> 7U) & 1U);
        if (rt == 15U || sn >= 32U) return undefined();
        if (core_transfer_key == 0x0E000A10U) vector_register_words_[sn] = registers_[rt];
        else registers_[rt] = vector_register_words_[sn];
        return StepStatus::Executed;
    }

    // Scalar VLDR/VSTR (pre-indexed immediate forms). The displacement is
    // scaled by four bytes; D-register accesses are assembled little-endian.
    const std::uint32_t memory_key = opcode & kVfpMemoryMask;
    const bool vldr_single = memory_key == 0x0D100A00U;
    const bool vldr_double = memory_key == 0x0D100B00U;
    const bool vstr_single = memory_key == 0x0D000A00U;
    const bool vstr_double = memory_key == 0x0D000B00U;
    if (vldr_single || vldr_double || vstr_single || vstr_double) {
        if ((fpexc_ & kFpexcEnable) == 0U) return undefined();
        const bool load = vldr_single || vldr_double;
        const bool is_double = vldr_double || vstr_double;
        const bool pre_index = (opcode & (1U << 24U)) != 0U;
        const bool writeback = (opcode & (1U << 21U)) != 0U;
        if (!pre_index || writeback) return undefined();
        const unsigned rn = (opcode >> 16U) & 0xFU;
        const unsigned reg = is_double ? double_destination(opcode) : single_destination(opcode);
        const bool add = (opcode & (1U << 23U)) != 0U;
        const std::uint32_t displacement = (opcode & 0xFFU) * 4U;
        if ((is_double && reg >= 16U) || (!is_double && reg >= 32U) ||
            (rn == 15U && !load)) return undefined();

        const std::uint64_t base = rn == 15U
            ? static_cast<std::uint64_t>((current_address + 8U) & ~3U)
            : static_cast<std::uint64_t>(registers_[rn]);
        const std::int64_t signed_address = static_cast<std::int64_t>(base) +
            (add ? static_cast<std::int64_t>(displacement)
                 : -static_cast<std::int64_t>(displacement));
        if (signed_address < 0 ||
            static_cast<std::uint64_t>(signed_address) > 0xFFFFFFFFULL ||
            (is_double && static_cast<std::uint64_t>(signed_address) + 8U > (1ULL << 32U)) ||
            (!is_double && static_cast<std::uint64_t>(signed_address) + 4U > (1ULL << 32U))) {
            const auto access = load ? MemoryAccess::Read : MemoryAccess::Write;
            throw MemoryFault(static_cast<std::uint32_t>(base), access,
                              MemoryFaultReason::AddressOverflow,
                              "VFP scalar memory address wraps the 32-bit guest address space");
        }
        const auto address = static_cast<std::uint32_t>(signed_address);
        if (!check_data_alignment(address, 4U, current_address, result)) {
            result.exception = CpuException::DataAbort;
            return StepStatus::ExceptionTaken;
        }
        if (load) {
            const std::uint32_t low = memory_.read32(address, memory_privilege());
            if (is_double) {
                const std::uint32_t high = memory_.read32(address + 4U, memory_privilege());
                set_vfp_double_register(reg, static_cast<std::uint64_t>(low) |
                                               (static_cast<std::uint64_t>(high) << 32U));
            } else {
                vector_register_words_[reg] = low;
            }
        } else if (is_double) {
            const std::uint64_t value = vfp_double_register(reg);
            memory_.write32(address, static_cast<std::uint32_t>(value), memory_privilege());
            memory_.write32(address + 4U, static_cast<std::uint32_t>(value >> 32U), memory_privilege());
        } else {
            memory_.write32(address, vector_register_words_[reg], memory_privilege());
        }
        return StepStatus::Executed;
    }

    if ((fpexc_ & kFpexcEnable) == 0U) return undefined();

    // VFP three-register scalar arithmetic.
    const std::uint32_t binary_key = opcode & kVfpBinaryMask;
    BinaryOperation binary_operation{};
    bool is_binary = true;
    switch (binary_key) {
    case 0x0E300A00U: binary_operation = BinaryOperation::Add; break;       // VADD
    case 0x0E300A40U: binary_operation = BinaryOperation::Subtract; break;   // VSUB
    case 0x0E200A00U: binary_operation = BinaryOperation::Multiply; break;   // VMUL
    case 0x0E800A00U: binary_operation = BinaryOperation::Divide; break;     // VDIV
    default: is_binary = false; break;
    }
    if (is_binary) {
        const bool is_double = (opcode & (1U << 8U)) != 0U;
        if (is_double) {
            const unsigned vd = double_destination(opcode);
            const unsigned vn = double_source_n(opcode);
            const unsigned vm = double_source_m(opcode);
            if (vd >= 16U || vn >= 16U || vm >= 16U) return undefined();
            const double lhs = normalize_input(std::bit_cast<double>(vfp_double_register(vn)), fpscr_);
            const double rhs = normalize_input(std::bit_cast<double>(vfp_double_register(vm)), fpscr_);
            const auto [raw, host_flags] = calculate_binary(lhs, rhs, binary_operation, fpscr_);
            accumulate_fp_exceptions(fpscr_, host_flags);
            const double output = flush_result_if_requested(raw, fpscr_);
            set_vfp_double_register(vd, std::bit_cast<std::uint64_t>(output));
        } else {
            const unsigned vd = single_destination(opcode);
            const unsigned vn = single_source_n(opcode);
            const unsigned vm = single_source_m(opcode);
            if (vd >= 32U || vn >= 32U || vm >= 32U) return undefined();
            const float lhs = normalize_input(std::bit_cast<float>(vector_register_words_[vn]), fpscr_);
            const float rhs = normalize_input(std::bit_cast<float>(vector_register_words_[vm]), fpscr_);
            const auto [raw, host_flags] = calculate_binary(lhs, rhs, binary_operation, fpscr_);
            accumulate_fp_exceptions(fpscr_, host_flags);
            const float output = flush_result_if_requested(raw, fpscr_);
            vector_register_words_[vd] = std::bit_cast<std::uint32_t>(output);
        }
        return StepStatus::Executed;
    }

    // VFP compare and compare-with-zero update FPSCR.NZCV, not CPSR directly.
    const std::uint32_t unary_key = opcode & kVfpUnaryMask;
    const bool compare_register = unary_key == 0x0EB40A40U ||
                                  unary_key == 0x0EB40AC0U;
    const bool compare_zero = unary_key == 0x0EB50A40U ||
                              unary_key == 0x0EB50AC0U;
    if (compare_register || compare_zero) {
        const bool is_double = (opcode & (1U << 8U)) != 0U;
        const bool signaling_compare = (unary_key & 0x80U) != 0U;
        bool unordered = false;
        bool signaling_nan = false;
        int ordering = 0;
        if (is_double) {
            const unsigned vd = double_destination(opcode);
            const unsigned vm = double_source_m(opcode);
            if (vd >= 16U || (compare_register && vm >= 16U)) return undefined();
            const std::uint64_t lhs_bits = vfp_double_register(vd);
            const std::uint64_t rhs_bits = compare_zero ? 0U : vfp_double_register(vm);
            double lhs = normalize_input(std::bit_cast<double>(lhs_bits), fpscr_);
            double rhs = normalize_input(std::bit_cast<double>(rhs_bits), fpscr_);
            unordered = std::isnan(lhs) || std::isnan(rhs);
            signaling_nan = is_signaling_nan(lhs_bits) || is_signaling_nan(rhs_bits);
            if (!unordered) ordering = lhs < rhs ? -1 : (lhs > rhs ? 1 : 0);
        } else {
            const unsigned vd = single_destination(opcode);
            const unsigned vm = single_source_m(opcode);
            if (vd >= 32U || (compare_register && vm >= 32U)) return undefined();
            const std::uint32_t lhs_bits = vector_register_words_[vd];
            const std::uint32_t rhs_bits = compare_zero ? 0U : vector_register_words_[vm];
            float lhs = normalize_input(std::bit_cast<float>(lhs_bits), fpscr_);
            float rhs = normalize_input(std::bit_cast<float>(rhs_bits), fpscr_);
            unordered = std::isnan(lhs) || std::isnan(rhs);
            signaling_nan = is_signaling_nan(lhs_bits) || is_signaling_nan(rhs_bits);
            if (!unordered) ordering = lhs < rhs ? -1 : (lhs > rhs ? 1 : 0);
        }
        fpscr_ &= ~kFpscrNzcv;
        if (unordered) {
            fpscr_ |= (1U << 29U) | (1U << 28U); // C=1, V=1.
            if (signaling_compare || signaling_nan) fpscr_ |= kFpscrIoc;
        } else if (ordering < 0) {
            fpscr_ |= 1U << 31U; // N=1.
        } else if (ordering == 0) {
            fpscr_ |= (1U << 30U) | (1U << 29U); // Z=1, C=1.
        } else {
            fpscr_ |= 1U << 29U; // C=1.
        }
        return StepStatus::Executed;
    }

    // Unary arithmetic and register-to-register VMOV.
    const std::uint32_t unary_vm = opcode & kVfpUnaryMask;
    const bool vmov = unary_vm == 0x0EB00A40U;
    const bool vabs = unary_vm == 0x0EB00AC0U;
    const bool vneg = unary_vm == 0x0EB10A40U;
    const bool vsqrt = unary_vm == 0x0EB10AC0U;
    if (vmov || vabs || vneg || vsqrt) {
        const bool is_double = (opcode & (1U << 8U)) != 0U;
        if (is_double) {
            const unsigned vd = double_destination(opcode);
            const unsigned vm = double_source_m(opcode);
            if (vd >= 16U || vm >= 16U) return undefined();
            const std::uint64_t bits = vfp_double_register(vm);
            if (vmov) set_vfp_double_register(vd, bits);
            else if (vabs) set_vfp_double_register(vd, bits & 0x7FFFFFFFFFFFFFFFULL);
            else if (vneg) set_vfp_double_register(vd, bits ^ 0x8000000000000000ULL);
            else {
                double input = normalize_input(std::bit_cast<double>(bits), fpscr_);
                const auto [raw, host_flags] = calculate_sqrt(input, fpscr_);
                accumulate_fp_exceptions(fpscr_, host_flags);
                const double output = flush_result_if_requested(raw, fpscr_);
                set_vfp_double_register(vd, std::bit_cast<std::uint64_t>(output));
            }
        } else {
            const unsigned vd = single_destination(opcode);
            const unsigned vm = single_source_m(opcode);
            if (vd >= 32U || vm >= 32U) return undefined();
            const std::uint32_t bits = vector_register_words_[vm];
            if (vmov) vector_register_words_[vd] = bits;
            else if (vabs) vector_register_words_[vd] = bits & 0x7FFFFFFFU;
            else if (vneg) vector_register_words_[vd] = bits ^ 0x80000000U;
            else {
                float input = normalize_input(std::bit_cast<float>(bits), fpscr_);
                const auto [raw, host_flags] = calculate_sqrt(input, fpscr_);
                accumulate_fp_exceptions(fpscr_, host_flags);
                const float output = flush_result_if_requested(raw, fpscr_);
                vector_register_words_[vd] = std::bit_cast<std::uint32_t>(output);
            }
        }
        return StepStatus::Executed;
    }

    // VCVT between single and double precision.
    if (unary_vm == 0x0EB70AC0U && (opcode & (1U << 8U)) == 0U) { // VCVT.F64.F32
        const unsigned dd = double_destination(opcode);
        const unsigned sm = single_source_m(opcode);
        if (dd >= 16U || sm >= 32U) return undefined();
        const float input = std::bit_cast<float>(vector_register_words_[sm]);
        set_vfp_double_register(dd, std::bit_cast<std::uint64_t>(static_cast<double>(input)));
        return StepStatus::Executed;
    }
    const std::uint32_t convert_key = opcode & 0x0FBF0F50U;
    if (convert_key == 0x0EB70B40U) { // VCVT.F32.F64
        const unsigned sd = single_destination(opcode);
        const unsigned dm = double_source_m(opcode);
        if (sd >= 32U || dm >= 16U) return undefined();
        const double input = normalize_input(std::bit_cast<double>(vfp_double_register(dm)), fpscr_);
        // A volatile narrowing conversion uses the active FPSCR rounding mode.
        ScopedHostFpEnvironment environment(fpscr_);
        volatile double source = input;
        volatile float converted = static_cast<float>(source);
        const int conversion_flags = environment.exceptions();
        const float output = flush_result_if_requested(static_cast<float>(converted), fpscr_);
        accumulate_fp_exceptions(fpscr_, conversion_flags);
        vector_register_words_[sd] = std::bit_cast<std::uint32_t>(output);
        return StepStatus::Executed;
    }

    return undefined();
}

} // namespace vitabru::armv7
