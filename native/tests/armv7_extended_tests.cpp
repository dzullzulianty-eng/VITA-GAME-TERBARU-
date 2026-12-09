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
        {"A32 SWP", test_a32_swp_word}, {"A32 SWPB", test_a32_swpb}, {"A32 QADD", test_a32_qadd},
        {"Thumb-2 MOVW/MOVT/ADDW", test_thumb2_movw_movt_addw},
        {"Thumb-2 wide loads/stores", test_thumb2_wide_load_store},
        {"Thumb-2 B.W", test_thumb2_b_wide_branch},
        {"Thumb-2 BL", test_thumb2_bl_sets_link_and_branches},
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
