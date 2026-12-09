#pragma once

#include "vitabru/armv7/memory.hpp"
#include "vitabru/armv7/types.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

namespace vitabru::armv7 {

class Armv7Cpu final {
public:
    using NeonQuadRegister = std::array<std::uint32_t, 4U>;
    explicit Armv7Cpu(GuestMemory& memory, CpuConfig config = {});
    void reset(std::uint32_t entry_point = 0U, bool thumb = false) noexcept;
    [[nodiscard]] StepResult step();

    [[nodiscard]] std::uint32_t register_value(unsigned index) const;
    // Reads the User/System register bank while handling an exception in privileged mode.
    [[nodiscard]] std::uint32_t user_register_value(unsigned index) const;
    void set_register(unsigned index, std::uint32_t value);
    [[nodiscard]] std::uint32_t pc() const noexcept { return pc_; }
    [[nodiscard]] std::uint32_t cpsr_value() const noexcept { return cpsr_; }
    void set_cpsr_value(std::uint32_t value);
    [[nodiscard]] std::optional<std::uint32_t> spsr_value() const noexcept;
    void set_spsr_value(std::uint32_t value);
    [[nodiscard]] bool exception_return() noexcept;
    [[nodiscard]] CpuMode mode() const noexcept;
    [[nodiscard]] bool thumb_state() const noexcept { return (cpsr_ & cpsr::T) != 0U; }
    [[nodiscard]] bool halted() const noexcept { return halted_; }
    void set_halted(bool halted) noexcept { halted_ = halted; }
    [[nodiscard]] std::uint64_t instruction_count() const noexcept { return instruction_count_; }

    // VFPv3-D16 register view: S0-S31 alias the two 32-bit halves of D0-D15.
    [[nodiscard]] std::uint32_t vfp_single_register(unsigned index) const;
    [[nodiscard]] std::uint64_t vfp_double_register(unsigned index) const;
    void set_vfp_single_register(unsigned index, std::uint32_t value);
    void set_vfp_double_register(unsigned index, std::uint64_t value);
    // Advanced SIMD register view: D0-D31 and Q0-Q15.
    [[nodiscard]] std::uint64_t neon_double_register(unsigned index) const;
    [[nodiscard]] NeonQuadRegister neon_quad_register(unsigned index) const;
    void set_neon_double_register(unsigned index, std::uint64_t value);
    void set_neon_quad_register(unsigned index, const NeonQuadRegister& value);
    [[nodiscard]] std::uint32_t fpscr_value() const noexcept { return fpscr_; }
    [[nodiscard]] std::uint32_t fpexc_value() const noexcept { return fpexc_; }
    // Privileged kernel setup hook, used before a guest thread enters User mode.
    void set_fpexc_enabled(bool enabled);

    void request_irq() noexcept { irq_pending_.store(true, std::memory_order_release); }
    void request_fiq() noexcept { fiq_pending_.store(true, std::memory_order_release); }
    void clear_pending_interrupts() noexcept;

private:
    enum class ShiftType : std::uint8_t { Lsl, Lsr, Asr, Ror };
    struct ShiftResult { std::uint32_t value{0}; bool carry{false}; };
    struct ArithmeticResult { std::uint32_t value{0}; bool carry{false}; bool overflow{false}; };

    [[nodiscard]] static bool condition_passed(std::uint8_t condition, std::uint32_t flags) noexcept;
    [[nodiscard]] static ArithmeticResult add_with_carry(std::uint32_t lhs, std::uint32_t rhs, bool carry_in) noexcept;
    [[nodiscard]] static ShiftResult shift(std::uint32_t value, ShiftType type, unsigned amount, bool immediate, bool carry_in) noexcept;
    [[nodiscard]] MemoryPrivilege memory_privilege() const noexcept;
    [[nodiscard]] std::uint32_t read_operand_register(unsigned index) const noexcept;
    [[nodiscard]] std::uint32_t read_store_register(unsigned index, std::uint32_t current_address) const noexcept;
    void write_register_internal(unsigned index, std::uint32_t value);
    void write_pc(std::uint32_t value, bool exchange = false) noexcept;
    void write_pc_thumb(std::uint32_t value) noexcept;
    void set_nz(std::uint32_t value) noexcept;
    void set_nzcv(const ArithmeticResult& result) noexcept;
    void set_nzc(std::uint32_t value, bool carry) noexcept;

    [[nodiscard]] std::uint32_t read_user_register(unsigned index) const noexcept;
    void write_user_register(unsigned index, std::uint32_t value) noexcept;
    [[nodiscard]] static std::size_t spsr_index(CpuMode mode);
    [[nodiscard]] static bool mode_has_spsr(CpuMode mode) noexcept;
    [[nodiscard]] std::uint32_t current_spsr() const;
    void set_current_spsr(std::uint32_t value);
    void switch_mode(CpuMode next_mode) noexcept;
    [[nodiscard]] bool restore_cpsr_from_spsr();

    [[nodiscard]] std::uint8_t it_state() const noexcept;
    void set_it_state(std::uint8_t state) noexcept;
    void advance_it_state() noexcept;

    [[nodiscard]] StepStatus execute_arm(std::uint32_t opcode, std::uint32_t current_address, StepResult& result);
    [[nodiscard]] std::optional<StepStatus> execute_arm_extended(std::uint32_t opcode,
                                                                  std::uint32_t current_address,
                                                                  StepResult& result);
    [[nodiscard]] StepStatus execute_vfp(std::uint32_t opcode, std::uint32_t current_address, StepResult& result);
    [[nodiscard]] StepStatus execute_neon(std::uint32_t opcode, std::uint32_t current_address, StepResult& result);
    [[nodiscard]] StepStatus execute_thumb(std::uint16_t opcode, std::uint32_t current_address, StepResult& result);
    [[nodiscard]] StepStatus execute_thumb32(std::uint16_t first_half, std::uint16_t second_half,
                                                      std::uint32_t current_address, StepResult& result);
    void raise_exception(CpuMode target_mode, CpuException exception, std::uint32_t vector_offset,
                         std::uint32_t link_value, bool disable_fiq = false) noexcept;
    void raise_undefined(std::uint32_t current_address) noexcept;
    void raise_svc(std::uint32_t current_address, bool was_thumb) noexcept;
    [[nodiscard]] bool check_data_alignment(std::uint32_t address, unsigned alignment,
                                            std::uint32_t current_address, StepResult& result);

    GuestMemory& memory_;
    CpuConfig config_;
    std::array<std::uint32_t, 16> registers_{};
    std::uint32_t pc_{0};
    std::uint32_t cpsr_{mode_bits(CpuMode::Supervisor) | cpsr::I | cpsr::F};

    std::array<std::uint32_t, 5> user_r8_r12_{};
    std::array<std::uint32_t, 5> fiq_r8_r12_{};
    std::array<std::uint32_t, 2> user_sp_lr_{};
    std::array<std::uint32_t, 2> fiq_sp_lr_{};
    std::array<std::uint32_t, 2> irq_sp_lr_{};
    std::array<std::uint32_t, 2> supervisor_sp_lr_{};
    std::array<std::uint32_t, 2> abort_sp_lr_{};
    std::array<std::uint32_t, 2> undefined_sp_lr_{};
    std::array<std::uint32_t, 5> spsr_{};

    // The extension state belongs to this CPU object, hence to one guest thread.
    // 64 words provide D0-D31; S0-S31 alias the low 32 words.
    std::array<std::uint32_t, 64> vector_register_words_{};
    std::uint32_t fpscr_{0U};
    std::uint32_t fpexc_{0U};

    std::atomic_bool irq_pending_{false};
    std::atomic_bool fiq_pending_{false};
    std::uint64_t instruction_count_{0};
    bool halted_{false};
};

} // namespace vitabru::armv7
