#include "vitabru/armv7/cpu.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace vitabru::armv7;

namespace {
struct TestFailure : std::runtime_error { using std::runtime_error::runtime_error; };
#define REQUIRE(x) do { if (!(x)) throw TestFailure(std::string("REQUIRE failed: ") + #x + " at line " + std::to_string(__LINE__)); } while (false)

void test_a32_clz() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE16F0F11U);
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0x00001000U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 19U);
}
void test_a32_umull() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE0810293U);
    Armv7Cpu cpu(memory);
    cpu.set_register(2U, 0xFFFFFFFFU);
    cpu.set_register(3U, 2U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0xFFFFFFFEU);
    REQUIRE(cpu.register_value(1U) == 1U);
}
void test_a32_umlal() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE0A10293U);
    Armv7Cpu cpu(memory);
    cpu.set_register(0U, 5U); cpu.set_register(1U, 1U);
    cpu.set_register(2U, 7U); cpu.set_register(3U, 3U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    const std::uint64_t expected = ((std::uint64_t{1} << 32U) | 5U) + 21U;
    REQUIRE(cpu.register_value(0U) == static_cast<std::uint32_t>(expected));
    REQUIRE(cpu.register_value(1U) == static_cast<std::uint32_t>(expected >> 32U));
}
void test_a32_swp_word() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.map(0x1000U, 0x100U, AddressSpace::ReadWrite);
    memory.write32(0x0000U, 0xE1010092U);
    memory.write32(0x1000U, 0x11223344U);
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0x1000U); cpu.set_register(2U, 0xAABBCCDDU);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0x11223344U);
    REQUIRE(memory.read32(0x1000U) == 0xAABBCCDDU);
}
void test_a32_swpb() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.map(0x1000U, 0x100U, AddressSpace::ReadWrite);
    memory.write32(0x0000U, 0xE1410092U);
    memory.write8(0x1000U, 0x5AU);
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0x1000U); cpu.set_register(2U, 0x1C3U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0x5AU);
    REQUIRE(memory.read8(0x1000U) == 0xC3U);
}
void test_a32_qadd() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE1010052U);
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0x7FFFFFFFU); cpu.set_register(2U, 1U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0x7FFFFFFFU);
    REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
}
void test_a32_smull_signed() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE0C10293U); // SMULL r1, r0, r3, r2
    Armv7Cpu cpu(memory);
    cpu.set_register(2U, 3U);
    cpu.set_register(3U, 0xFFFFFFFEU); // -2
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0xFFFFFFFAU); // low word of -6
    REQUIRE(cpu.register_value(1U) == 0xFFFFFFFFU); // high word of -6
}
void test_a32_qsub() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE1210052U); // QSUB r0, r1, r2
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 3U);
    cpu.set_register(2U, 10U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 7U);
    REQUIRE((cpu.cpsr_value() & cpsr::Q) == 0U);
}
void test_a32_qdadd() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE1410052U); // QDADD r0, r1, r2
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 3U);
    cpu.set_register(2U, 5U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 11U);
    REQUIRE((cpu.cpsr_value() & cpsr::Q) == 0U);
}
void test_a32_qdadd_saturates_both_stages() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE1410052U); // QDADD r0, r1, r2
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0x40000000U);
    cpu.set_register(2U, 5U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0x7FFFFFFFU);
    REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
}
void test_a32_qdadd_intermediate_saturation_sets_q() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE1410052U); // QDADD r0, r1, r2
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0x40000000U);
    cpu.set_register(2U, 0x80000001U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0U);
    REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
}
void test_a32_qdsub_intermediate_saturation_sets_q() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE1610052U); // QDSUB r0, r1, r2
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0xBFFFFFFFU);
    cpu.set_register(2U, 0x80000000U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0U);
    REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
}
void test_a32_qdsub_saturates_negative_result() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE1610052U); // QDSUB r0, r1, r2
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0x40000000U);
    cpu.set_register(2U, 0x80000000U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0x80000000U);
    REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
}
void test_a32_q_flag_is_sticky() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE1010052U); // QADD r0, r1, r2 (saturates)
    memory.write32(0x0004U, 0xE1010052U); // QADD r0, r1, r2 (does not saturate)
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0x7FFFFFFFU);
    cpu.set_register(2U, 1U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
    cpu.set_register(1U, 2U);
    cpu.set_register(2U, 3U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 5U);
    REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
}
void test_a32_reverse_instruction_family() {
    AddressSpace memory;
    memory.map(0x0000U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write32(0x0000U, 0xE6BF0F31U); // REV r0, r1
    memory.write32(0x0004U, 0xE6BF0FB1U); // REV16 r0, r1
    memory.write32(0x0008U, 0xE6FF0FB1U); // REVSH r0, r1
    memory.write32(0x000CU, 0xE6FF0F31U); // RBIT r0, r1
    Armv7Cpu cpu(memory);
    cpu.set_register(1U, 0x1234AB80U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0x80AB3412U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0x341280ABU);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0xFFFF80ABU);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0x01D52C48U);
}
void test_thumb2_movw_movt_addw() {
    AddressSpace memory;
    memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write16(0x0100U, 0xF241U); memory.write16(0x0102U, 0x2034U);
    memory.write16(0x0104U, 0xF6CAU); memory.write16(0x0106U, 0x30CDU);
    memory.write16(0x0108U, 0xF201U); memory.write16(0x010AU, 0x1123U);
    Armv7Cpu cpu(memory); cpu.reset(0x0100U, true); cpu.set_register(1U, 0x1000U);
    REQUIRE(cpu.step().status == StepStatus::Executed); REQUIRE(cpu.register_value(0U) == 0x1234U);
    REQUIRE(cpu.step().status == StepStatus::Executed); REQUIRE(cpu.register_value(0U) == 0xABCD1234U);
    REQUIRE(cpu.step().status == StepStatus::Executed); REQUIRE(cpu.register_value(1U) == 0x1123U);
}
void test_thumb2_wide_load_store() {
    AddressSpace memory;
    memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.map(0x2000U, 0x100U, AddressSpace::ReadWrite);
    memory.write16(0x0100U, 0xF8D1U); memory.write16(0x0102U, 0x0004U);
    memory.write16(0x0104U, 0xF8C1U); memory.write16(0x0106U, 0x2008U);
    memory.write32(0x2004U, 0xCAFEBABEU);
    Armv7Cpu cpu(memory); cpu.reset(0x0100U, true);
    cpu.set_register(1U, 0x2000U); cpu.set_register(2U, 0x12345678U);
    REQUIRE(cpu.step().status == StepStatus::Executed); REQUIRE(cpu.register_value(0U) == 0xCAFEBABEU);
    REQUIRE(cpu.step().status == StepStatus::Executed); REQUIRE(memory.read32(0x2008U) == 0x12345678U);
}
void test_thumb2_b_wide_branch() {
    AddressSpace memory;
    memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write16(0x0100U, 0xF000U); memory.write16(0x0102U, 0xB802U); // B.W +4
    memory.write16(0x0104U, 0x2001U); // skipped
    memory.write16(0x0108U, 0x2002U); // target
    Armv7Cpu cpu(memory); cpu.reset(0x0100U, true);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.pc() == 0x0108U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 2U);
}
void test_thumb2_bl_sets_link_and_branches() {
    AddressSpace memory;
    memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write16(0x0100U, 0xF000U); memory.write16(0x0102U, 0xF802U); // BL +4
    Armv7Cpu cpu(memory); cpu.reset(0x0100U, true);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.pc() == 0x0108U);
    REQUIRE(cpu.register_value(14U) == 0x0105U);
    REQUIRE(cpu.thumb_state());
}
void test_thumb2_add_shifted_register() {
    AddressSpace memory;
    memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write16(0x0100U, 0xEB01U); memory.write16(0x0102U, 0x0002U); // ADD.W r0, r1, r2
    Armv7Cpu cpu(memory); cpu.reset(0x0100U, true);
    cpu.set_register(1U, 10U); cpu.set_register(2U, 20U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 30U);
}
void test_thumb2_blx_immediate_switches_to_a32() {
    AddressSpace memory;
    memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write16(0x0100U, 0xF000U);
    memory.write16(0x0102U, 0xE800U); // BLX immediate, zero displacement (J1=J2=1)
    memory.write32(0x0104U, 0xE3A00009U); // MOV r0, #9 in A32 state
    Armv7Cpu cpu(memory);
    cpu.reset(0x0100U, true);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(!cpu.thumb_state());
    REQUIRE(cpu.pc() == 0x0104U);
    REQUIRE(cpu.register_value(14U) == 0x0105U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 9U);
}
void test_thumb2_conditional_branch_taken_and_not_taken() {
    AddressSpace taken_memory;
    taken_memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    taken_memory.write16(0x0100U, 0xF000U); taken_memory.write16(0x0102U, 0x8002U); // B.EQ.W +4
    taken_memory.write16(0x0104U, 0x2001U); // skipped
    taken_memory.write16(0x0108U, 0x2002U); // target
    Armv7Cpu taken(taken_memory);
    taken.reset(0x0100U, true);
    taken.set_cpsr_value(taken.cpsr_value() | cpsr::Z);
    REQUIRE(taken.step().status == StepStatus::Executed);
    REQUIRE(taken.pc() == 0x0108U);
    REQUIRE(taken.step().status == StepStatus::Executed);
    REQUIRE(taken.register_value(0U) == 2U);

    AddressSpace not_taken_memory;
    not_taken_memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    not_taken_memory.write16(0x0100U, 0xF000U); not_taken_memory.write16(0x0102U, 0x8002U);
    not_taken_memory.write16(0x0104U, 0x2001U);
    Armv7Cpu not_taken(not_taken_memory);
    not_taken.reset(0x0100U, true);
    REQUIRE(not_taken.step().status == StepStatus::ConditionFailed);
    REQUIRE(not_taken.pc() == 0x0104U);
    REQUIRE(not_taken.step().status == StepStatus::Executed);
    REQUIRE(not_taken.register_value(0U) == 1U);
}
void test_thumb2_byte_halfword_and_signed_transfers() {
    AddressSpace memory;
    memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.map(0x2000U, 0x100U, AddressSpace::ReadWrite);
    memory.write16(0x0100U, 0xF891U); memory.write16(0x0102U, 0x0001U); // LDRB r0, [r1, #1]
    memory.write16(0x0104U, 0xF991U); memory.write16(0x0106U, 0x2002U); // LDRSB r2, [r1, #2]
    memory.write16(0x0108U, 0xF8B1U); memory.write16(0x010AU, 0x3004U); // LDRH r3, [r1, #4]
    memory.write16(0x010CU, 0xF9B1U); memory.write16(0x010EU, 0x4004U); // LDRSH r4, [r1, #4]
    memory.write16(0x0110U, 0xF881U); memory.write16(0x0112U, 0x5008U); // STRB r5, [r1, #8]
    memory.write16(0x0114U, 0xF8A1U); memory.write16(0x0116U, 0x600AU); // STRH r6, [r1, #10]
    memory.write8(0x2001U, 0xABU);
    memory.write8(0x2002U, 0x80U);
    memory.write16(0x2004U, 0x80ABU);
    Armv7Cpu cpu(memory);
    cpu.reset(0x0100U, true);
    cpu.set_register(1U, 0x2000U);
    cpu.set_register(5U, 0x12345678U);
    cpu.set_register(6U, 0x89ABCDEFU);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(0U) == 0xABU);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(2U) == 0xFFFFFF80U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(3U) == 0x80ABU);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.register_value(4U) == 0xFFFF80ABU);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(memory.read8(0x2008U) == 0x78U);
    REQUIRE(memory.read16(0x200AU) == 0xCDEFU);
}
void test_thumb2_unknown_wide_consumes_four_bytes() {
    AddressSpace memory;
    memory.map(0x0100U, 0x100U, AddressSpace::ReadWriteExecute);
    memory.write16(0x0100U, 0xF3AFU); memory.write16(0x0102U, 0x8000U);
    Armv7Cpu cpu(memory); cpu.reset(0x0100U, true);
    const StepResult result = cpu.step();
    REQUIRE(result.instruction_size == 4U);
    REQUIRE(result.status == StepStatus::ExceptionTaken);
    REQUIRE(cpu.pc() == 0x0004U);
}
}
int main() {
    const struct { const char* name; void (*run)(); } test_cases[] = {
        {"A32 CLZ", test_a32_clz}, {"A32 UMULL", test_a32_umull}, {"A32 UMLAL", test_a32_umlal},
        {"A32 SMULL", test_a32_smull_signed},
        {"A32 SWP", test_a32_swp_word}, {"A32 SWPB", test_a32_swpb},
        {"A32 QADD", test_a32_qadd}, {"A32 QSUB", test_a32_qsub},
        {"A32 QDADD", test_a32_qdadd}, {"A32 QDADD saturation", test_a32_qdadd_saturates_both_stages},
        {"A32 QDADD intermediate-only saturation", test_a32_qdadd_intermediate_saturation_sets_q},
        {"A32 QDSUB intermediate-only saturation", test_a32_qdsub_intermediate_saturation_sets_q},
        {"A32 QDSUB saturation", test_a32_qdsub_saturates_negative_result},
        {"A32 sticky Q flag", test_a32_q_flag_is_sticky},
        {"A32 REV family", test_a32_reverse_instruction_family},
        {"Thumb-2 MOVW/MOVT/ADDW", test_thumb2_movw_movt_addw},
        {"Thumb-2 wide word loads/stores", test_thumb2_wide_load_store},
        {"Thumb-2 byte/halfword/signed transfers", test_thumb2_byte_halfword_and_signed_transfers},
        {"Thumb-2 B.W", test_thumb2_b_wide_branch},
        {"Thumb-2 BL", test_thumb2_bl_sets_link_and_branches},
        {"Thumb-2 BLX immediate", test_thumb2_blx_immediate_switches_to_a32},
        {"Thumb-2 conditional B.W", test_thumb2_conditional_branch_taken_and_not_taken},
        {"Thumb-2 ADD.W register", test_thumb2_add_shifted_register},
        {"Thumb-2 unknown wide instruction", test_thumb2_unknown_wide_consumes_four_bytes}
    };
    unsigned passed = 0U;
    for (const auto& test : test_cases) {
        try { test.run(); ++passed; std::cout << "[PASS] " << test.name << '\n'; }
        catch (const std::exception& error) { std::cerr << "[FAIL] " << test.name << ": " << error.what() << '\n'; return 1; }
    }
    std::cout << passed << " ARMv7 extension tests passed\n";
    return 0;
}
