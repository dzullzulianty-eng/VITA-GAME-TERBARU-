#include "vitabru/armv7/cpu.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace vitabru::armv7 {
namespace {
constexpr std::uint32_t kVectorUndefined = 0x04U;
constexpr std::uint32_t kVectorSupervisorCall = 0x08U;
constexpr std::uint32_t kVectorPrefetchAbort = 0x0CU;
constexpr std::uint32_t kVectorDataAbort = 0x10U;
constexpr std::uint32_t kVectorIrq = 0x18U;
constexpr std::uint32_t kVectorFiq = 0x1CU;
}
Armv7Cpu::Armv7Cpu(GuestMemory& memory, CpuConfig config) : memory_(memory), config_(config) { reset(); }
void Armv7Cpu::reset(std::uint32_t entry_point, bool thumb) noexcept {
    registers_.fill(0U);
    pc_ = thumb && config_.enable_thumb ? (entry_point & ~1U) : (entry_point & ~3U);
    cpsr_ = mode_bits(CpuMode::Supervisor) | cpsr::I | cpsr::F;
    if (thumb && config_.enable_thumb) cpsr_ |= cpsr::T;
    user_r8_r12_.fill(0U); fiq_r8_r12_.fill(0U); user_sp_lr_.fill(0U);
    fiq_sp_lr_.fill(0U); irq_sp_lr_.fill(0U); supervisor_sp_lr_.fill(0U);
    abort_sp_lr_.fill(0U); undefined_sp_lr_.fill(0U); spsr_.fill(0U);
    vector_register_words_.fill(0U); fpscr_ = 0U; fpexc_ = 0U;
    clear_pending_interrupts(); instruction_count_ = 0U; halted_ = false;
}
std::uint32_t Armv7Cpu::register_value(unsigned index) const {
    if (index > 15U) throw std::out_of_range("ARM register index must be between r0 and r15");
    if (index == 15U) return read_operand_register(15U);
    return registers_[index];
}
std::uint32_t Armv7Cpu::user_register_value(unsigned index) const {
    if (index > 15U) throw std::out_of_range("ARM register index must be between r0 and r15");
    if (index == 15U) return read_operand_register(15U);
    return read_user_register(index);
}
void Armv7Cpu::set_register(unsigned index, std::uint32_t value) {
    if (index > 15U) throw std::out_of_range("ARM register index must be between r0 and r15");
    if (index == 15U) { write_pc(value); return; }
    registers_[index] = value;
}
std::uint32_t Armv7Cpu::vfp_single_register(unsigned index) const {
    if (index >= 32U)
        throw std::out_of_range("VFP single register index must be between S0 and S31");
    return vector_register_words_[index];
}
std::uint64_t Armv7Cpu::vfp_double_register(unsigned index) const {
    if (index >= 16U)
        throw std::out_of_range("VFP double register index must be between D0 and D15");
    return static_cast<std::uint64_t>(vector_register_words_[index * 2U]) |
           (static_cast<std::uint64_t>(vector_register_words_[index * 2U + 1U]) << 32U);
}
void Armv7Cpu::set_vfp_single_register(unsigned index, std::uint32_t value) {
    if (index >= 32U)
        throw std::out_of_range("VFP single register index must be between S0 and S31");
    vector_register_words_[index] = value;
}
void Armv7Cpu::set_vfp_double_register(unsigned index, std::uint64_t value) {
    if (index >= 16U)
        throw std::out_of_range("VFP double register index must be between D0 and D15");
    vector_register_words_[index * 2U] = static_cast<std::uint32_t>(value);
    vector_register_words_[index * 2U + 1U] = static_cast<std::uint32_t>(value >> 32U);
}
std::uint64_t Armv7Cpu::neon_double_register(unsigned index) const {
    if (index >= 32U) throw std::out_of_range("NEON D register index must be between D0 and D31");
    return static_cast<std::uint64_t>(vector_register_words_[index * 2U]) |
           (static_cast<std::uint64_t>(vector_register_words_[index * 2U + 1U]) << 32U);
}
Armv7Cpu::NeonQuadRegister Armv7Cpu::neon_quad_register(unsigned index) const {
    if (index >= 16U) throw std::out_of_range("NEON Q register index must be between Q0 and Q15");
    const unsigned first = index * 4U;
    return NeonQuadRegister{vector_register_words_[first], vector_register_words_[first + 1U],
                            vector_register_words_[first + 2U], vector_register_words_[first + 3U]};
}
void Armv7Cpu::set_neon_double_register(unsigned index, std::uint64_t value) {
    if (index >= 32U) throw std::out_of_range("NEON D register index must be between D0 and D31");
    vector_register_words_[index * 2U] = static_cast<std::uint32_t>(value);
    vector_register_words_[index * 2U + 1U] = static_cast<std::uint32_t>(value >> 32U);
}
void Armv7Cpu::set_neon_quad_register(unsigned index, const NeonQuadRegister& value) {
    if (index >= 16U) throw std::out_of_range("NEON Q register index must be between Q0 and Q15");
    const unsigned first = index * 4U;
    for (unsigned i = 0U; i < 4U; ++i) vector_register_words_[first + i] = value[i];
}
void Armv7Cpu::set_fpexc_enabled(bool enabled) {
    if (mode() == CpuMode::User)
        throw std::logic_error("FPEXC.EN can only be configured from a privileged CPU mode");
    if (enabled && !config_.enable_vfp)
        throw std::logic_error("VFP is not implemented in this CPU configuration");
    constexpr std::uint32_t kFpexcEnable = 1U << 30U;
    if (enabled) fpexc_ |= kFpexcEnable;
    else fpexc_ &= ~kFpexcEnable;
}
void Armv7Cpu::set_cpsr_value(std::uint32_t value) {
    const auto next_mode = decode_mode(value);
    if (!next_mode.has_value()) throw std::invalid_argument("Attempted to set an invalid ARM processor mode");
    if (!config_.enable_thumb && (value & cpsr::T) != 0U)
        throw std::invalid_argument("Thumb state is disabled in this CPU configuration");
    switch_mode(*next_mode);
    cpsr_ = (value & ~cpsr::ModeMask) | mode_bits(*next_mode);
    if (!config_.enable_thumb) cpsr_ &= ~cpsr::T;
}
std::optional<std::uint32_t> Armv7Cpu::spsr_value() const noexcept {
    if (!mode_has_spsr(mode())) return std::nullopt;
    return spsr_[spsr_index(mode())];
}
void Armv7Cpu::set_spsr_value(std::uint32_t value) {
    if (!mode_has_spsr(mode())) throw std::logic_error("The current ARM mode does not have an SPSR");
    if (!config_.enable_thumb && (value & cpsr::T) != 0U)
        throw std::invalid_argument("Cannot write Thumb state while Thumb is disabled");
    set_current_spsr(value);
}
CpuMode Armv7Cpu::mode() const noexcept {
    const auto decoded = decode_mode(cpsr_);
    return decoded.value_or(CpuMode::Supervisor);
}
void Armv7Cpu::clear_pending_interrupts() noexcept {
    irq_pending_.store(false, std::memory_order_release);
    fiq_pending_.store(false, std::memory_order_release);
}
MemoryPrivilege Armv7Cpu::memory_privilege() const noexcept {
    return mode() == CpuMode::User ? MemoryPrivilege::User : MemoryPrivilege::Kernel;
}
bool Armv7Cpu::condition_passed(std::uint8_t condition, std::uint32_t flags) noexcept {
    const bool n = (flags & cpsr::N) != 0U, z = (flags & cpsr::Z) != 0U;
    const bool c = (flags & cpsr::C) != 0U, v = (flags & cpsr::V) != 0U;
    switch (condition & 0x0FU) {
    case 0x0: return z; case 0x1: return !z; case 0x2: return c; case 0x3: return !c;
    case 0x4: return n; case 0x5: return !n; case 0x6: return v; case 0x7: return !v;
    case 0x8: return c && !z; case 0x9: return !c || z; case 0xA: return n == v;
    case 0xB: return n != v; case 0xC: return !z && (n == v); case 0xD: return z || (n != v);
    case 0xE: return true; case 0xF: return false;
    }
    return false;
}
Armv7Cpu::ArithmeticResult Armv7Cpu::add_with_carry(std::uint32_t lhs, std::uint32_t rhs,
                                                     bool carry_in) noexcept {
    const std::uint64_t wide = static_cast<std::uint64_t>(lhs) + static_cast<std::uint64_t>(rhs) +
                               static_cast<std::uint64_t>(carry_in ? 1U : 0U);
    const std::uint32_t result = static_cast<std::uint32_t>(wide & 0xFFFFFFFFULL);
    const bool overflow = ((~(lhs ^ rhs) & (lhs ^ result)) & 0x80000000U) != 0U;
    return {result, (wide >> 32U) != 0U, overflow};
}
Armv7Cpu::ShiftResult Armv7Cpu::shift(std::uint32_t value, ShiftType type, unsigned amount,
                                      bool immediate, bool carry_in) noexcept {
    if (!immediate && amount == 0U) return {value, carry_in};
    switch (type) {
    case ShiftType::Lsl:
        if (amount == 0U) return {value, carry_in};
        if (amount < 32U) return {value << amount, ((value >> (32U - amount)) & 1U) != 0U};
        if (amount == 32U) return {0U, (value & 1U) != 0U};
        return {0U, false};
    case ShiftType::Lsr:
        if (immediate && amount == 0U) amount = 32U;
        if (amount < 32U) return {value >> amount, ((value >> (amount - 1U)) & 1U) != 0U};
        if (amount == 32U) return {0U, (value & 0x80000000U) != 0U};
        return {0U, false};
    case ShiftType::Asr:
        if (immediate && amount == 0U) amount = 32U;
        if (amount >= 32U) {
            const bool sign = (value & 0x80000000U) != 0U;
            return {sign ? 0xFFFFFFFFU : 0U, sign};
        }
        if (amount == 0U) return {value, carry_in};
        return {static_cast<std::uint32_t>(static_cast<std::int32_t>(value) >> amount),
                ((value >> (amount - 1U)) & 1U) != 0U};
    case ShiftType::Ror:
        if (immediate && amount == 0U)
            return {(static_cast<std::uint32_t>(carry_in) << 31U) | (value >> 1U), (value & 1U) != 0U};
        amount &= 31U;
        if (amount == 0U) return {value, (value & 0x80000000U) != 0U};
        {
            const std::uint32_t result = (value >> amount) | (value << (32U - amount));
            return {result, (result & 0x80000000U) != 0U};
        }
    }
    return {value, carry_in};
}
std::uint32_t Armv7Cpu::read_operand_register(unsigned index) const noexcept {
    if (index == 15U) return pc_ + (thumb_state() ? 2U : 4U);
    return registers_[index & 15U];
}
std::uint32_t Armv7Cpu::read_store_register(unsigned index, std::uint32_t current_address) const noexcept {
    if (index == 15U) return current_address + (thumb_state() ? 4U : 12U);
    return registers_[index & 15U];
}
void Armv7Cpu::write_register_internal(unsigned index, std::uint32_t value) {
    if (index == 15U) write_pc(value);
    else if (index < 15U) registers_[index] = value;
}
void Armv7Cpu::write_pc(std::uint32_t value, bool exchange) noexcept {
    if (exchange && config_.enable_thumb) {
        const bool old_thumb = thumb_state(), next_thumb = (value & 1U) != 0U;
        if (next_thumb) { cpsr_ |= cpsr::T; pc_ = value & ~1U; }
        else { cpsr_ &= ~cpsr::T; pc_ = value & ~3U; }
        if (old_thumb != next_thumb) cpsr_ &= ~cpsr::ITMask;
        return;
    }
    pc_ = thumb_state() ? (value & ~1U) : (value & ~3U);
}
void Armv7Cpu::write_pc_thumb(std::uint32_t value) noexcept { pc_ = value & ~1U; }
void Armv7Cpu::set_nz(std::uint32_t value) noexcept {
    cpsr_ &= ~(cpsr::N | cpsr::Z);
    if ((value & 0x80000000U) != 0U) cpsr_ |= cpsr::N;
    if (value == 0U) cpsr_ |= cpsr::Z;
}
void Armv7Cpu::set_nzcv(const ArithmeticResult& result) noexcept {
    cpsr_ &= ~cpsr::NZCV;
    if ((result.value & 0x80000000U) != 0U) cpsr_ |= cpsr::N;
    if (result.value == 0U) cpsr_ |= cpsr::Z;
    if (result.carry) cpsr_ |= cpsr::C;
    if (result.overflow) cpsr_ |= cpsr::V;
}
void Armv7Cpu::set_nzc(std::uint32_t value, bool carry) noexcept {
    cpsr_ &= ~(cpsr::N | cpsr::Z | cpsr::C);
    if ((value & 0x80000000U) != 0U) cpsr_ |= cpsr::N;
    if (value == 0U) cpsr_ |= cpsr::Z;
    if (carry) cpsr_ |= cpsr::C;
}
bool Armv7Cpu::mode_has_spsr(CpuMode mode) noexcept {
    return mode != CpuMode::User && mode != CpuMode::System;
}
std::size_t Armv7Cpu::spsr_index(CpuMode mode) {
    switch (mode) {
    case CpuMode::Fiq: return 0U; case CpuMode::Irq: return 1U; case CpuMode::Supervisor: return 2U;
    case CpuMode::Abort: return 3U; case CpuMode::Undefined: return 4U;
    case CpuMode::User: case CpuMode::System: break;
    }
    throw std::logic_error("User and System modes do not have an SPSR");
}
std::uint32_t Armv7Cpu::current_spsr() const {
    if (!mode_has_spsr(mode())) throw std::logic_error("The current ARM mode does not have an SPSR");
    return spsr_[spsr_index(mode())];
}
void Armv7Cpu::set_current_spsr(std::uint32_t value) {
    if (!mode_has_spsr(mode())) throw std::logic_error("The current ARM mode does not have an SPSR");
    spsr_[spsr_index(mode())] = value;
}
void Armv7Cpu::switch_mode(CpuMode next_mode) noexcept {
    const CpuMode old_mode = mode();
    if (old_mode == next_mode) { cpsr_ = (cpsr_ & ~cpsr::ModeMask) | mode_bits(next_mode); return; }
    auto& old_high = (old_mode == CpuMode::Fiq) ? fiq_r8_r12_ : user_r8_r12_;
    for (unsigned i = 0; i < 5U; ++i) old_high[i] = registers_[8U + i];
    auto save_sp_lr = [this](CpuMode m) noexcept {
        std::array<std::uint32_t, 2>* bank = nullptr;
        switch (m) {
        case CpuMode::User: case CpuMode::System: bank = &user_sp_lr_; break;
        case CpuMode::Fiq: bank = &fiq_sp_lr_; break; case CpuMode::Irq: bank = &irq_sp_lr_; break;
        case CpuMode::Supervisor: bank = &supervisor_sp_lr_; break; case CpuMode::Abort: bank = &abort_sp_lr_; break;
        case CpuMode::Undefined: bank = &undefined_sp_lr_; break;
        }
        if (bank) { (*bank)[0] = registers_[13]; (*bank)[1] = registers_[14]; }
    };
    auto load_sp_lr = [this](CpuMode m) noexcept {
        std::array<std::uint32_t, 2>* bank = nullptr;
        switch (m) {
        case CpuMode::User: case CpuMode::System: bank = &user_sp_lr_; break;
        case CpuMode::Fiq: bank = &fiq_sp_lr_; break; case CpuMode::Irq: bank = &irq_sp_lr_; break;
        case CpuMode::Supervisor: bank = &supervisor_sp_lr_; break; case CpuMode::Abort: bank = &abort_sp_lr_; break;
        case CpuMode::Undefined: bank = &undefined_sp_lr_; break;
        }
        if (bank) { registers_[13] = (*bank)[0]; registers_[14] = (*bank)[1]; }
    };
    save_sp_lr(old_mode);
    const auto& new_high = (next_mode == CpuMode::Fiq) ? fiq_r8_r12_ : user_r8_r12_;
    for (unsigned i = 0; i < 5U; ++i) registers_[8U + i] = new_high[i];
    load_sp_lr(next_mode);
    cpsr_ = (cpsr_ & ~cpsr::ModeMask) | mode_bits(next_mode);
}
bool Armv7Cpu::exception_return() noexcept {
    const CpuMode current_mode = mode();
    if (!mode_has_spsr(current_mode)) return false;
    const std::uint32_t saved_cpsr = spsr_[spsr_index(current_mode)];
    if (!decode_mode(saved_cpsr).has_value() ||
        (!config_.enable_thumb && (saved_cpsr & cpsr::T) != 0U)) return false;
    const std::uint32_t return_address = registers_[14U];
    set_cpsr_value(saved_cpsr);
    pc_ = thumb_state() ? (return_address & ~1U) : (return_address & ~3U);
    return true;
}

bool Armv7Cpu::restore_cpsr_from_spsr() {
    const std::uint32_t saved = current_spsr();
    if (!decode_mode(saved).has_value()) return false;
    if (!config_.enable_thumb && (saved & cpsr::T) != 0U) return false;
    set_cpsr_value(saved); return true;
}
std::uint32_t Armv7Cpu::read_user_register(unsigned index) const noexcept {
    if (index < 8U) return registers_[index];
    if (index <= 12U) return mode() == CpuMode::Fiq ? user_r8_r12_[index - 8U] : registers_[index];
    if (index == 13U || index == 14U) {
        if (mode() == CpuMode::User || mode() == CpuMode::System) return registers_[index];
        return user_sp_lr_[index - 13U];
    }
    return read_operand_register(15U);
}
void Armv7Cpu::write_user_register(unsigned index, std::uint32_t value) noexcept {
    if (index < 8U) registers_[index] = value;
    else if (index <= 12U) {
        if (mode() == CpuMode::Fiq) user_r8_r12_[index - 8U] = value;
        else registers_[index] = value;
    } else if (index == 13U || index == 14U) {
        if (mode() == CpuMode::User || mode() == CpuMode::System) registers_[index] = value;
        else user_sp_lr_[index - 13U] = value;
    }
}
std::uint8_t Armv7Cpu::it_state() const noexcept {
    const std::uint32_t low = (cpsr_ & cpsr::ITLowMask) >> 10U;
    const std::uint32_t high = (cpsr_ & cpsr::ITHighMask) >> 25U;
    return static_cast<std::uint8_t>((high & 0x03U) | ((low & 0x3FU) << 2U));
}
void Armv7Cpu::set_it_state(std::uint8_t state) noexcept {
    cpsr_ &= ~cpsr::ITMask;
    cpsr_ |= (static_cast<std::uint32_t>(state & 0xFCU) << 8U);
    cpsr_ |= (static_cast<std::uint32_t>(state & 0x03U) << 25U);
}
void Armv7Cpu::advance_it_state() noexcept {
    const std::uint8_t state = it_state();
    if ((state & 0x07U) == 0U) set_it_state(0U);
    else set_it_state(static_cast<std::uint8_t>((state & 0xE0U) | ((state << 1U) & 0x1FU)));
}
void Armv7Cpu::raise_exception(CpuMode target_mode, CpuException, std::uint32_t vector_offset,
                               std::uint32_t link_value, bool disable_fiq) noexcept {
    const std::uint32_t old_cpsr = cpsr_;
    spsr_[spsr_index(target_mode)] = old_cpsr;
    switch_mode(target_mode);
    registers_[14] = link_value;
    cpsr_ &= ~(cpsr::T | cpsr::ITMask);
    cpsr_ |= cpsr::I;
    if (disable_fiq) cpsr_ |= cpsr::F;
    pc_ = config_.vector_base + vector_offset;
}
void Armv7Cpu::raise_undefined(std::uint32_t current_address) noexcept {
    const bool was_thumb = thumb_state();
    raise_exception(CpuMode::Undefined, CpuException::UndefinedInstruction,
                    kVectorUndefined, current_address + (was_thumb ? 2U : 4U));
}
void Armv7Cpu::raise_svc(std::uint32_t current_address, bool was_thumb) noexcept {
    raise_exception(CpuMode::Supervisor, CpuException::SupervisorCall,
                    kVectorSupervisorCall, current_address + (was_thumb ? 2U : 4U));
}
bool Armv7Cpu::check_data_alignment(std::uint32_t address, unsigned alignment,
                                    std::uint32_t current_address, StepResult&) {
    if (config_.strict_alignment && (address & (alignment - 1U)) != 0U) {
        raise_exception(CpuMode::Abort, CpuException::DataAbort, kVectorDataAbort, current_address + 8U);
        return false;
    }
    return true;
}
StepResult Armv7Cpu::step() {
    StepResult result; result.instruction_address = pc_;
    if (halted_) { result.status = StepStatus::ConditionFailed; result.detail = "CPU is halted"; return result; }
    if (fiq_pending_.load(std::memory_order_acquire) && (cpsr_ & cpsr::F) == 0U) {
        fiq_pending_.store(false, std::memory_order_release);
        const std::uint32_t link = pc_ + 4U;
        raise_exception(CpuMode::Fiq, CpuException::Fiq, kVectorFiq, link, true);
        result.status = StepStatus::ExceptionTaken; result.exception = CpuException::Fiq;
        result.detail = "FIQ accepted at instruction boundary"; return result;
    }
    if (irq_pending_.load(std::memory_order_acquire) && (cpsr_ & cpsr::I) == 0U) {
        irq_pending_.store(false, std::memory_order_release);
        const std::uint32_t link = pc_ + 4U;
        raise_exception(CpuMode::Irq, CpuException::Irq, kVectorIrq, link);
        result.status = StepStatus::ExceptionTaken; result.exception = CpuException::Irq;
        result.detail = "IRQ accepted at instruction boundary"; return result;
    }
    const std::uint32_t current_address = pc_;
    const bool was_thumb = thumb_state();
    const std::uint8_t active_it = was_thumb ? it_state() : 0U;
    try {
        StepStatus status = StepStatus::Executed;
        if (was_thumb) {
            if (!config_.enable_thumb) {
                raise_undefined(current_address); result.status = StepStatus::ExceptionTaken;
                result.exception = CpuException::UndefinedInstruction; return result;
            }
            const std::uint16_t first = memory_.fetch16(current_address, memory_privilege());
            pc_ = current_address + 2U; result.opcode = first; result.instruction_size = 2U;
            const std::uint16_t thumb_prefix = first & 0xF800U;
            const bool is_thumb32 = thumb_prefix == 0xE800U ||
                                    thumb_prefix == 0xF000U ||
                                    thumb_prefix == 0xF800U;
            bool execute_current = true;
            if (active_it != 0U && !condition_passed(static_cast<std::uint8_t>(active_it >> 4U), cpsr_)) {
                execute_current = false; status = StepStatus::ConditionFailed;
            }
            if (is_thumb32) {
                const std::uint16_t second = memory_.fetch16(pc_, memory_privilege()); pc_ += 2U;
                result.opcode = (static_cast<std::uint32_t>(first) << 16U) | second;
                result.instruction_size = 4U;
                if (execute_current) {
                    status = execute_thumb32(first, second, current_address, result);
                }
            } else if (execute_current) {
                status = execute_thumb(first, current_address, result);
            }
            if (active_it != 0U && status != StepStatus::ExceptionTaken && thumb_state()) advance_it_state();
        } else {
            const std::uint32_t instruction = memory_.fetch32(current_address, memory_privilege());
            pc_ = current_address + 4U; result.opcode = instruction; result.instruction_size = 4U;
            status = execute_arm(instruction, current_address, result);
        }
        result.status = status;
        if (status == StepStatus::ExceptionTaken && result.exception == CpuException::None)
            result.exception = CpuException::UndefinedInstruction;
        ++instruction_count_; return result;
    } catch (const MemoryFault& fault) {
        if (fault.access() == MemoryAccess::Execute) {
            raise_exception(CpuMode::Abort, CpuException::PrefetchAbort, kVectorPrefetchAbort, current_address + 4U);
            result.exception = CpuException::PrefetchAbort;
        } else {
            raise_exception(CpuMode::Abort, CpuException::DataAbort, kVectorDataAbort, current_address + 8U);
            result.exception = CpuException::DataAbort;
        }
        result.status = StepStatus::ExceptionTaken; result.detail = fault.what(); ++instruction_count_;
        return result;
    }
}
} // namespace vitabru::armv7
