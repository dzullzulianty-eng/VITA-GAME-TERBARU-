#include "vitabru/armv7/cpu.hpp"
#include "vitabru/armv7/memory.hpp"

#include <bit>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace vitabru::armv7;
namespace {
struct TestFailure : std::runtime_error { using std::runtime_error::runtime_error; };
#define REQUIRE(condition) do { if (!(condition)) throw TestFailure(std::string("requirement failed: ") + #condition + " at " + __FILE__ + ":" + std::to_string(__LINE__)); } while (false)
void map_ram(AddressSpace& memory, std::size_t size = 0x4000U) { memory.map(0U, size, AddressSpace::ReadWriteExecute); }
void put_arm(AddressSpace& memory, std::uint32_t address, std::uint32_t instruction) { memory.write32(address, instruction); }
void put_thumb(AddressSpace& memory, std::uint32_t address, std::uint16_t instruction) { memory.write16(address, instruction); }
void put_thumb32(AddressSpace& memory, std::uint32_t address, std::uint16_t first, std::uint16_t second) {
    put_thumb(memory, address, first);
    put_thumb(memory, address + 2U, second);
}

void test_reset_and_register_banks() {
    AddressSpace memory; map_ram(memory); Armv7Cpu cpu(memory);
    REQUIRE(cpu.mode() == CpuMode::Supervisor); REQUIRE(cpu.pc() == 0U); REQUIRE(!cpu.thumb_state());
    cpu.set_register(13U, 0x11110000U);
    const std::uint32_t irq_cpsr = (cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::Irq);
    cpu.set_cpsr_value(irq_cpsr); cpu.set_register(13U, 0x22220000U);
    REQUIRE(cpu.register_value(13U) == 0x22220000U);
    const std::uint32_t svc_cpsr = (cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::Supervisor);
    cpu.set_cpsr_value(svc_cpsr); REQUIRE(cpu.register_value(13U) == 0x11110000U);
    cpu.set_cpsr_value(irq_cpsr); REQUIRE(cpu.register_value(13U) == 0x22220000U);
}
void test_arm_data_processing_and_flags() {
    AddressSpace memory; map_ram(memory);
    put_arm(memory,0x00U,0xE3A00005U); put_arm(memory,0x04U,0xE3A01007U);
    put_arm(memory,0x08U,0xE0802001U); put_arm(memory,0x0CU,0xE252300CU); put_arm(memory,0x10U,0xE352000CU);
    Armv7Cpu cpu(memory); for (unsigned i=0;i<5U;++i) REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.register_value(0U)==5U); REQUIRE(cpu.register_value(1U)==7U);
    REQUIRE(cpu.register_value(2U)==12U); REQUIRE(cpu.register_value(3U)==0U);
    REQUIRE((cpu.cpsr_value()&cpsr::Z)!=0U); REQUIRE((cpu.cpsr_value()&cpsr::C)!=0U);
}
void test_arm_rotated_immediate_and_condition_skip() {
    AddressSpace memory; map_ram(memory); put_arm(memory,0x00U,0xE3A004FFU); put_arm(memory,0x04U,0x02800001U);
    Armv7Cpu cpu(memory); REQUIRE(cpu.step().status==StepStatus::Executed); REQUIRE(cpu.register_value(0U)==0xFF000000U);
    const StepResult skipped=cpu.step(); REQUIRE(skipped.status==StepStatus::ConditionFailed); REQUIRE(cpu.register_value(0U)==0xFF000000U);
}
void test_arm_load_store() {
    AddressSpace memory; map_ram(memory);
    put_arm(memory,0x00U,0xE3A00C01U); put_arm(memory,0x04U,0xE3A01042U);
    put_arm(memory,0x08U,0xE5801000U); put_arm(memory,0x0CU,0xE5902000U);
    put_arm(memory,0x10U,0xE5C01004U); put_arm(memory,0x14U,0xE5D03004U);
    Armv7Cpu cpu(memory); for (unsigned i=0;i<6U;++i) REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.register_value(0U)==0x100U); REQUIRE(cpu.register_value(2U)==0x42U);
    REQUIRE(cpu.register_value(3U)==0x42U); REQUIRE(memory.read32(0x100U)==0x42U);
}
void test_arm_branch_and_link() {
    AddressSpace memory; map_ram(memory); put_arm(memory,0x00U,0xE3A00001U); put_arm(memory,0x04U,0xEB000000U);
    put_arm(memory,0x08U,0xE3A00002U); put_arm(memory,0x0CU,0xE3A01003U);
    Armv7Cpu cpu(memory); REQUIRE(cpu.step().status==StepStatus::Executed); REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.pc()==0x0CU); REQUIRE(cpu.register_value(14U)==0x08U); REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.register_value(0U)==1U); REQUIRE(cpu.register_value(1U)==3U);
}
void test_arm_block_transfer() {
    AddressSpace memory; map_ram(memory);
    put_arm(memory,0x00U,0xE3A00011U); put_arm(memory,0x04U,0xE3A01022U); put_arm(memory,0x08U,0xE3A02A01U);
    put_arm(memory,0x0CU,0xE8A20003U); put_arm(memory,0x10U,0xE3A00000U); put_arm(memory,0x14U,0xE3A01000U);
    put_arm(memory,0x18U,0xE3A02A01U); put_arm(memory,0x1CU,0xE8B20003U);
    Armv7Cpu cpu(memory); for (unsigned i=0;i<8U;++i) REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(memory.read32(0x1000U)==0x11U); REQUIRE(memory.read32(0x1004U)==0x22U);
    REQUIRE(cpu.register_value(0U)==0x11U); REQUIRE(cpu.register_value(1U)==0x22U); REQUIRE(cpu.register_value(2U)==0x1008U);
}
void test_thumb_arithmetic_and_stack() {
    AddressSpace memory; map_ram(memory);
    put_thumb(memory,0x100U,0x2005U); put_thumb(memory,0x102U,0x3003U); put_thumb(memory,0x104U,0x3802U);
    put_thumb(memory,0x106U,0xB401U); put_thumb(memory,0x108U,0xBC02U);
    Armv7Cpu cpu(memory); cpu.reset(0x100U,true); cpu.set_register(13U,0x2000U);
    for (unsigned i=0;i<5U;++i) REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.register_value(0U)==6U); REQUIRE(cpu.register_value(1U)==6U);
    REQUIRE(cpu.register_value(13U)==0x2000U); REQUIRE(memory.read32(0x1FFCU)==6U);
}
void test_thumb_bl_pair() {
    AddressSpace memory; map_ram(memory); put_thumb(memory,0x100U,0xF000U); put_thumb(memory,0x102U,0xF800U);
    Armv7Cpu cpu(memory); cpu.reset(0x100U,true); const StepResult step=cpu.step();
    REQUIRE(step.status==StepStatus::Executed); REQUIRE(step.instruction_size==4U);
    REQUIRE(cpu.pc()==0x104U); REQUIRE(cpu.register_value(14U)==0x105U); REQUIRE(cpu.thumb_state());
}
void test_irq_exception_entry_and_spsr() {
    AddressSpace memory; map_ram(memory); Armv7Cpu cpu(memory);
    const std::uint32_t before=cpu.cpsr_value()&~cpsr::I; cpu.set_cpsr_value(before); cpu.request_irq();
    const StepResult result=cpu.step(); REQUIRE(result.status==StepStatus::ExceptionTaken);
    REQUIRE(result.exception==CpuException::Irq); REQUIRE(cpu.mode()==CpuMode::Irq);
    REQUIRE(cpu.pc()==0x18U); REQUIRE(cpu.spsr_value().has_value()); REQUIRE(*cpu.spsr_value()==before);
}
void test_data_abort_on_unmapped_memory() {
    AddressSpace memory; memory.map(0U,0x100U,AddressSpace::ReadWriteExecute);
    put_arm(memory,0x00U,0xE3A00A02U); put_arm(memory,0x04U,0xE3A01001U); put_arm(memory,0x08U,0xE5801000U);
    Armv7Cpu cpu(memory); REQUIRE(cpu.step().status==StepStatus::Executed); REQUIRE(cpu.step().status==StepStatus::Executed);
    const StepResult fault=cpu.step(); REQUIRE(fault.status==StepStatus::ExceptionTaken);
    REQUIRE(fault.exception==CpuException::DataAbort); REQUIRE(cpu.mode()==CpuMode::Abort); REQUIRE(cpu.pc()==0x10U);
}
void test_mrs_msr_status_registers() {
    AddressSpace memory; map_ram(memory); put_arm(memory,0x00U,0xE10F0000U);
    put_arm(memory,0x04U,0xE128F001U); put_arm(memory,0x08U,0xE10F2000U);
    Armv7Cpu cpu(memory); cpu.set_register(1U,0x80000000U); REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.register_value(0U)==(mode_bits(CpuMode::Supervisor)|cpsr::I|cpsr::F));
    REQUIRE(cpu.step().status==StepStatus::Executed); REQUIRE((cpu.cpsr_value()&cpsr::N)!=0U);
    REQUIRE(cpu.step().status==StepStatus::Executed); REQUIRE((cpu.register_value(2U)&cpsr::N)!=0U);
}
void test_svc_and_exception_return() {
    AddressSpace memory; map_ram(memory); put_arm(memory,0x00U,0xEF000000U); put_arm(memory,0x08U,0xE1B0F00EU);
    Armv7Cpu cpu(memory); const std::uint32_t original_cpsr=cpu.cpsr_value();
    const StepResult svc=cpu.step(); REQUIRE(svc.status==StepStatus::ExceptionTaken);
    REQUIRE(svc.exception==CpuException::SupervisorCall); REQUIRE(cpu.pc()==0x08U); REQUIRE(cpu.register_value(14U)==0x04U);
    REQUIRE(cpu.spsr_value().has_value()); REQUIRE(*cpu.spsr_value()==original_cpsr);
    REQUIRE(cpu.step().status==StepStatus::Executed); REQUIRE(cpu.pc()==0x04U); REQUIRE(cpu.cpsr_value()==original_cpsr);
}
void test_thumb_it_block_conditions_and_flags() {
    AddressSpace memory; map_ram(memory); put_thumb(memory,0x100U,0xBF08U); put_thumb(memory,0x102U,0x2001U); put_thumb(memory,0x104U,0x2102U);
    Armv7Cpu cpu(memory); cpu.reset(0x100U,true); REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.step().status==StepStatus::ConditionFailed); REQUIRE(cpu.register_value(0U)==0U);
    REQUIRE(cpu.step().status==StepStatus::Executed); REQUIRE(cpu.register_value(1U)==2U);
    AddressSpace memory2; map_ram(memory2); put_thumb(memory2,0x100U,0xBF08U); put_thumb(memory2,0x102U,0x2001U);
    Armv7Cpu cpu2(memory2); cpu2.reset(0x100U,true); cpu2.set_cpsr_value(cpu2.cpsr_value()|cpsr::Z);
    REQUIRE(cpu2.step().status==StepStatus::Executed); REQUIRE(cpu2.step().status==StepStatus::Executed);
    REQUIRE(cpu2.register_value(0U)==1U); REQUIRE((cpu2.cpsr_value()&cpsr::Z)!=0U);
}
void test_strict_alignment_and_address_wrap() {
    AddressSpace memory; map_ram(memory); put_arm(memory,0x00U,0xE5901000U);
    CpuConfig config; config.strict_alignment=true; Armv7Cpu cpu(memory,config); cpu.set_register(0U,0x101U);
    const StepResult fault=cpu.step(); REQUIRE(fault.status==StepStatus::ExceptionTaken);
    REQUIRE(fault.exception==CpuException::DataAbort);
    AddressSpace end_memory; end_memory.map(0xFFFFFFFCU,4U,AddressSpace::ReadWriteExecute);
    bool wrap_rejected=false; try { (void)end_memory.read32(0xFFFFFFFDU); } catch (const MemoryFault&) { wrap_rejected=true; }
    REQUIRE(wrap_rejected);
}
void test_condition_code_truth_table() {
    for (unsigned flags = 0U; flags < 16U; ++flags) {
        const bool n = (flags & 8U) != 0U;
        const bool z = (flags & 4U) != 0U;
        const bool c = (flags & 2U) != 0U;
        const bool v = (flags & 1U) != 0U;
        const std::uint32_t flag_bits =
            (n ? cpsr::N : 0U) | (z ? cpsr::Z : 0U) |
            (c ? cpsr::C : 0U) | (v ? cpsr::V : 0U);
        const bool expected[15]{
            z, !z, c, !c, n, !n, v, !v,
            c && !z, !c || z, n == v, n != v,
            !z && (n == v), z || (n != v), true
        };
        for (unsigned condition = 0U; condition <= 14U; ++condition) {
            AddressSpace memory;
            map_ram(memory);
            put_arm(memory, 0U, (condition << 28U) | 0x03A00001U); // MOV{cond} r0,#1
            Armv7Cpu cpu(memory);
            cpu.set_cpsr_value(cpu.cpsr_value() | flag_bits);
            const StepResult result = cpu.step();
            REQUIRE(result.status == (expected[condition] ? StepStatus::Executed : StepStatus::ConditionFailed));
            REQUIRE(cpu.register_value(0U) == (expected[condition] ? 1U : 0U));
        }
    }
}
void test_arithmetic_flag_edges() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE0910002U); // ADDS r0,r1,r2
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0x7FFFFFFFU); cpu.set_register(2U, 1U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x80000000U);
        REQUIRE((cpu.cpsr_value() & (cpsr::N | cpsr::V | cpsr::C | cpsr::Z)) == (cpsr::N | cpsr::V));
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE0910002U); // ADDS r0,r1,r2
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0xFFFFFFFFU); cpu.set_register(2U, 1U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0U);
        REQUIRE((cpu.cpsr_value() & (cpsr::N | cpsr::Z | cpsr::C | cpsr::V)) == (cpsr::Z | cpsr::C));
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE0510002U); // SUBS r0,r1,r2
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0U); cpu.set_register(2U, 1U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xFFFFFFFFU);
        REQUIRE((cpu.cpsr_value() & (cpsr::N | cpsr::Z | cpsr::C | cpsr::V)) == cpsr::N);
    }
}
void test_thumb_high_register_destination_decode() {
    {
        AddressSpace memory; map_ram(memory); put_thumb(memory, 0x100U, 0x4408U); // ADD r0,r1
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_register(0U, 10U); cpu.set_register(1U, 5U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 15U);
        REQUIRE(cpu.register_value(8U) == 0U);
    }
    {
        AddressSpace memory; map_ram(memory); put_thumb(memory, 0x100U, 0x4678U); // MOV r0,PC
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x104U);
        REQUIRE(cpu.register_value(8U) == 0U);
    }
}
void test_thumb_interrupt_return_link_address() {
    {
        AddressSpace memory; map_ram(memory); put_thumb(memory, 0x100U, 0xBF00U);
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_cpsr_value(cpu.cpsr_value() & ~cpsr::I);
        cpu.request_irq();
        const StepResult result = cpu.step();
        REQUIRE(result.status == StepStatus::ExceptionTaken);
        REQUIRE(result.exception == CpuException::Irq);
        REQUIRE(cpu.mode() == CpuMode::Irq);
        REQUIRE(cpu.register_value(14U) == 0x104U);
        REQUIRE(cpu.spsr_value().has_value());
        REQUIRE((*cpu.spsr_value() & cpsr::T) != 0U);
    }
    {
        AddressSpace memory; map_ram(memory); put_thumb(memory, 0x100U, 0xBF00U);
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_cpsr_value(cpu.cpsr_value() & ~cpsr::F);
        cpu.request_fiq();
        const StepResult result = cpu.step();
        REQUIRE(result.status == StepStatus::ExceptionTaken);
        REQUIRE(result.exception == CpuException::Fiq);
        REQUIRE(cpu.mode() == CpuMode::Fiq);
        REQUIRE(cpu.register_value(14U) == 0x104U);
        REQUIRE(cpu.spsr_value().has_value());
        REQUIRE((*cpu.spsr_value() & cpsr::T) != 0U);
    }
}
void test_thumb32_prefix_length_and_undefined_exception() {
    for (const std::uint16_t prefix : {0xE800U, 0xF000U, 0xF800U}) {
        AddressSpace memory; map_ram(memory);
        put_thumb(memory, 0x100U, prefix);
        put_thumb(memory, 0x102U, 0x0000U);
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        const StepResult result = cpu.step();
        REQUIRE(result.status == StepStatus::ExceptionTaken);
        REQUIRE(result.exception == CpuException::UndefinedInstruction);
        REQUIRE(result.instruction_size == 4U);
        REQUIRE(result.opcode == ((static_cast<std::uint32_t>(prefix) << 16U) | 0x0000U));
        REQUIRE(cpu.mode() == CpuMode::Undefined);
        REQUIRE(cpu.register_value(14U) == 0x102U);
    }
}
void test_arm_and_thumb_pc_pipeline_values() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0x100U, 0xE1A0000FU); // MOV r0,PC
        Armv7Cpu cpu(memory); cpu.reset(0x100U, false);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x108U);
    }
    {
        AddressSpace memory; map_ram(memory); put_thumb(memory, 0x100U, 0x4678U); // MOV r0,PC
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x104U);
    }
}
void test_armv7_long_multiply_family() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE0810392U); // UMULL r0,r1,r2,r3
        Armv7Cpu cpu(memory); cpu.set_register(2U, 0xFFFFFFFFU); cpu.set_register(3U, 2U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xFFFFFFFEU);
        REQUIRE(cpu.register_value(1U) == 1U);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE0A10392U); // UMLAL r0,r1,r2,r3
        Armv7Cpu cpu(memory); cpu.set_register(0U, 1U); cpu.set_register(1U, 2U);
        cpu.set_register(2U, 2U); cpu.set_register(3U, 3U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 7U);
        REQUIRE(cpu.register_value(1U) == 2U);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE0C10392U); // SMULL r0,r1,r2,r3
        Armv7Cpu cpu(memory); cpu.set_register(2U, 0xFFFFFFFEU); cpu.set_register(3U, 3U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xFFFFFFFAU);
        REQUIRE(cpu.register_value(1U) == 0xFFFFFFFFU);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE0F10392U); // SMLALS r0,r1,r2,r3
        Armv7Cpu cpu(memory); cpu.set_register(0U, 10U); cpu.set_register(1U, 0U);
        cpu.set_register(2U, 0xFFFFFFFEU); cpu.set_register(3U, 3U);
        cpu.set_cpsr_value(cpu.cpsr_value() | cpsr::C | cpsr::V);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 4U);
        REQUIRE(cpu.register_value(1U) == 0U);
        REQUIRE((cpu.cpsr_value() & (cpsr::N | cpsr::Z | cpsr::C | cpsr::V)) == (cpsr::C | cpsr::V));
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE0800392U); // invalid RdHi==RdLo
        Armv7Cpu cpu(memory); cpu.set_register(2U, 1U); cpu.set_register(3U, 1U);
        cpu.set_register(0U, 0xAAAAAAAAU);
        REQUIRE(cpu.step().status == StepStatus::ExceptionTaken);
        REQUIRE(cpu.register_value(0U) == 0xAAAAAAAAU);
    }
}
void test_armv7_clz_reverse_and_extend() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE16F0F11U); // CLZ r0,r1
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0x0000FFFFU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 16U);
    }
    const std::pair<std::uint32_t, std::uint32_t> reverse_cases[]{
        {0xE6BF0F31U, 0x44332211U}, // REV
        {0xE6BF0FB1U, 0x44332211U}, // REV16
        {0xE6FF0F31U, 0x8844CC22U}, // RBIT
        {0xE6FF0FB1U, 0x000080FFU}  // REVSH
    };
    const std::uint32_t reverse_expected[]{0x11223344U, 0x33441122U, 0x44332211U, 0xFFFFFF80U};
    for (unsigned i = 0U; i < 4U; ++i) {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, reverse_cases[i].first);
        Armv7Cpu cpu(memory); cpu.set_register(1U, reverse_cases[i].second);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == reverse_expected[i]);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE6AF0471U); // SXTB r0,r1,ROR #8
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0x01807F00U);
        const std::uint32_t flags = cpu.cpsr_value() & cpsr::NZCV;
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x7FU);
        REQUIRE((cpu.cpsr_value() & cpsr::NZCV) == flags);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE6A20071U); // SXTAB r0,r2,r1
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0x80U); cpu.set_register(2U, 5U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xFFFFFF85U);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE6FF0071U); // UXTH r0,r1
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0xFFFF8001U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x8001U);
    }
}
void test_thumb_extend_and_reverse_16bit() {
    const std::pair<std::uint16_t, std::uint32_t> cases[]{
        {0xB248U, 0xFFFFFF80U}, // SXTB r0,r1
        {0xB208U, 0xFFFF8001U}, // SXTH r0,r1
        {0xB2C8U, 0x00000080U}, // UXTB r0,r1
        {0xB288U, 0x00008001U}  // UXTH r0,r1
    };
    const std::uint32_t values[]{0x80U, 0x8001U, 0x80U, 0x8001U};
    for (unsigned i = 0U; i < 4U; ++i) {
        AddressSpace memory; map_ram(memory); put_thumb(memory, 0x100U, cases[i].first);
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(1U, values[i]);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == cases[i].second);
    }
    const std::pair<std::uint16_t, std::uint32_t> reverse_cases[]{
        {0xBA08U, 0x44332211U}, // REV r0,r1
        {0xBA48U, 0x44332211U}, // REV16 r0,r1
        {0xBAC8U, 0x000080FFU}  // REVSH r0,r1
    };
    const std::uint32_t expected[]{0x11223344U, 0x33441122U, 0xFFFFFF80U};
    for (unsigned i = 0U; i < 3U; ++i) {
        AddressSpace memory; map_ram(memory); put_thumb(memory, 0x100U, reverse_cases[i].first);
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(1U, reverse_cases[i].second);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == expected[i]);
    }
}
void test_thumb2_immediate_and_clz_instructions() {
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF64AU, 0x30CDU); // MOVW r0,#0xABCD
        put_thumb32(memory, 0x104U, 0xF2C1U, 0x2034U); // MOVT r0,#0x1234
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xABCDU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x1234ABCDU);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF601U, 0x22BCU); // ADDW r2,r1,#0xABC
        put_thumb32(memory, 0x104U, 0xF2A1U, 0x1223U); // SUBW r2,r1,#0x123
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(1U, 0x1000U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(2U) == 0x1ABCU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(2U) == 0xEDDU);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x106U, 0xF20FU, 0x0420U); // ADR.W r4,PC,#0x20
        Armv7Cpu cpu(memory); cpu.reset(0x106U, true);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(4U) == 0x128U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xFAB1U, 0xF081U); // CLZ r0,r1
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(1U, 0x0000FFFFU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 16U);
    }
}
void test_thumb2_blx_aligns_pc_relative_base() {
    AddressSpace memory; map_ram(memory);
    put_thumb32(memory, 0x102U, 0xF000U, 0xE800U); // BLX immediate, zero displacement
    Armv7Cpu cpu(memory); cpu.reset(0x102U, true);
    const StepResult result = cpu.step();
    REQUIRE(result.status == StepStatus::Executed);
    REQUIRE(result.instruction_size == 4U);
    REQUIRE(cpu.pc() == 0x104U);
    REQUIRE(!cpu.thumb_state());
    REQUIRE(cpu.register_value(14U) == 0x107U);
}
void test_armv7_bitfield_and_saturating_families() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE7CF0411U); // BFI r0,r1,#8,#8
        Armv7Cpu cpu(memory); cpu.set_register(0U, 0xFFFFFFFFU); cpu.set_register(1U, 0x12345678U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xFFFF78FFU);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE7CF041FU); // BFC r0,#8,#8
        Armv7Cpu cpu(memory); cpu.set_register(0U, 0xFFFFFFFFU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xFFFF00FFU);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE7E70451U); // UBFX r0,r1,#8,#8
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0x12345678U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x56U);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE7A70451U); // SBFX r0,r1,#8,#8
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0x12348000U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xFFFFFF80U);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE1020051U); // QADD r0,r1,r2
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0x7FFFFFFFU); cpu.set_register(2U, 1U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x7FFFFFFFU);
        REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE1420051U); // QDADD r0,r1,r2
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0U); cpu.set_register(2U, 0x7FFFFFFFU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x7FFFFFFFU);
        REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE1220051U); // QSUB r0,r1,r2
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0x80000000U); cpu.set_register(2U, 1U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x80000000U);
        REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE1620051U); // QDSUB r0,r1,r2
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0x80000000U); cpu.set_register(2U, 0x7FFFFFFFU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x80000000U);
        REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xE7A10FD1U); // invalid SBFX r0,r1,#31,#2
        Armv7Cpu cpu(memory); cpu.set_register(1U, 0xFFFFFFFFU);
        REQUIRE(cpu.step().status == StepStatus::ExceptionTaken);
        REQUIRE(cpu.mode() == CpuMode::Undefined);
    }
}
void test_thumb2_wide_branch_bitfield_and_saturating_families() {
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF000U, 0xB802U); // B.W +4
        put_thumb(memory, 0x104U, 0x2001U); // skipped
        put_thumb(memory, 0x108U, 0x2002U); // target
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.pc() == 0x108U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 2U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF000U, 0x8002U); // BEQ.W +4
        put_thumb(memory, 0x104U, 0x2001U);
        put_thumb(memory, 0x108U, 0x2002U);
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_cpsr_value(cpu.cpsr_value() | cpsr::Z);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.pc() == 0x108U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 2U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF000U, 0x8002U); // BEQ.W not taken
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        REQUIRE(cpu.step().status == StepStatus::ConditionFailed);
        REQUIRE(cpu.pc() == 0x104U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF363U, 0x0200U); // BFI r2,r3,#0,#1
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_register(2U, 0xFFFFFFFEU); cpu.set_register(3U, 1U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(2U) == 0xFFFFFFFFU);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF36FU, 0x0842U); // BFC r8,#1,#2
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(8U, 0xFFFFFFFFU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(8U) == 0xFFFFFFF9U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF3C3U, 0x1207U); // UBFX r2,r3,#4,#8
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(3U, 0x1234U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(2U) == 0x23U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF347U, 0x16C8U); // SBFX r6,r7,#7,#9
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(7U, 0x8000U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(6U) == 0xFFFFFF00U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xFA82U, 0xF081U); // QADD r0,r1,r2
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_register(1U, 0x7FFFFFFFU); cpu.set_register(2U, 1U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x7FFFFFFFU);
        REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xFA82U, 0xF0A1U); // QSUB r0,r1,r2
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_register(1U, 0x80000000U); cpu.set_register(2U, 1U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x80000000U);
        REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xFA82U, 0xF091U); // QDADD r0,r1,r2
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_register(1U, 0U); cpu.set_register(2U, 0x7FFFFFFFU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x7FFFFFFFU);
        REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xFA82U, 0xF0B1U); // QDSUB r0,r1,r2
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_register(1U, 0x80000000U); cpu.set_register(2U, 0x7FFFFFFFU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0x80000000U);
        REQUIRE((cpu.cpsr_value() & cpsr::Q) != 0U);
    }
 }
void test_thumb2_immediate_load_store_families() {
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF8D1U, 0x0004U); // LDR.W r0,[r1,#4]
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(1U, 0x2000U);
        memory.write32(0x2004U, 0xCAFEBABEU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xCAFEBABEU);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF8C1U, 0x2008U); // STR.W r2,[r1,#8]
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(1U, 0x2000U);
        cpu.set_register(2U, 0x12345678U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(memory.read32(0x2008U) == 0x12345678U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF894U, 0x3005U); // LDRB.W r3,[r4,#5]
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(4U, 0x2000U);
        memory.write8(0x2005U, 0xA5U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(3U) == 0xA5U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF8ABU, 0xA00CU); // STRH.W r10,[r11,#12]
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(11U, 0x2000U);
        cpu.set_register(10U, 0x1234ABCDU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(memory.read16(0x200CU) == 0xABCDU);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF887U, 0x6006U); // STRB.W r6,[r7,#6]
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        cpu.set_register(7U, 0x2000U); cpu.set_register(6U, 0xABCDEF42U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(memory.read8(0x2006U) == 0x42U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF8B9U, 0x800AU); // LDRH.W r8,[r9,#10]
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(9U, 0x2000U);
        memory.write16(0x200AU, 0xBEEFU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(8U) == 0xBEEFU);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF991U, 0x0002U); // LDRSB.W r0,[r1,#2]
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(1U, 0x2000U);
        memory.write8(0x2002U, 0x80U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(0U) == 0xFFFFFF80U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF9B3U, 0x2004U); // LDRSH.W r2,[r3,#4]
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_register(3U, 0x2000U);
        memory.write16(0x2004U, 0x8001U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(2U) == 0xFFFF8001U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xF8DFU, 0x4020U); // LDR.W r4,[PC,#0x20]
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true);
        memory.write32(0x124U, 0xBADC0DEU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(4U) == 0xBADC0DEU);
    }
}
void test_vfp_d16_register_aliases_and_reset() {
    AddressSpace memory; map_ram(memory);
    Armv7Cpu cpu(memory);
    REQUIRE(cpu.fpscr_value() == 0U);
    REQUIRE(cpu.fpexc_value() == 0U);
    for (unsigned index = 0U; index < 32U; ++index)
        REQUIRE(cpu.vfp_single_register(index) == 0U);
    cpu.set_vfp_single_register(0U, 0x11223344U);
    cpu.set_vfp_single_register(1U, 0x55667788U);
    REQUIRE(cpu.vfp_double_register(0U) == 0x5566778811223344ULL);
    cpu.set_vfp_double_register(15U, 0xFFEEDDCCBBAA9988ULL);
    REQUIRE(cpu.vfp_single_register(30U) == 0xBBAA9988U);
    REQUIRE(cpu.vfp_single_register(31U) == 0xFFEEDDCCU);
    bool single_range_rejected = false;
    bool double_range_rejected = false;
    try { (void)cpu.vfp_single_register(32U); } catch (const std::out_of_range&) { single_range_rejected = true; }
    try { (void)cpu.vfp_double_register(16U); } catch (const std::out_of_range&) { double_range_rejected = true; }
    REQUIRE(single_range_rejected);
    REQUIRE(double_range_rejected);
    cpu.reset();
    REQUIRE(cpu.vfp_single_register(0U) == 0U);
    REQUIRE(cpu.vfp_double_register(15U) == 0U);
    REQUIRE(cpu.fpscr_value() == 0U);
    REQUIRE(cpu.fpexc_value() == 0U);
}
void test_vfp_fpexc_enable_and_feature_gate() {
    {
        AddressSpace memory; map_ram(memory);
        put_arm(memory, 0U, 0xEE300A81U); // VADD.F32 s0,s1,s2
        Armv7Cpu cpu(memory);
        cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(1.0F));
        cpu.set_vfp_single_register(2U, std::bit_cast<std::uint32_t>(2.0F));
        const StepResult disabled = cpu.step();
        REQUIRE(disabled.status == StepStatus::ExceptionTaken);
        REQUIRE(disabled.exception == CpuException::UndefinedInstruction);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_arm(memory, 0U, 0xEEE80A10U); // VMSR FPEXC,r0
        put_arm(memory, 4U, 0xEE300A81U); // VADD.F32 s0,s1,s2
        Armv7Cpu cpu(memory);
        cpu.set_register(0U, 1U << 30U);
        cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(1.0F));
        cpu.set_vfp_single_register(2U, std::bit_cast<std::uint32_t>(2.0F));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE((cpu.fpexc_value() & (1U << 30U)) != 0U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(std::bit_cast<float>(cpu.vfp_single_register(0U)) == 3.0F);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_arm(memory, 0U, 0xEE300A81U);
        CpuConfig config; config.enable_vfp = false;
        Armv7Cpu cpu(memory, config);
        bool rejected = false;
        try { cpu.set_fpexc_enabled(true); } catch (const std::logic_error&) { rejected = true; }
        REQUIRE(rejected);
        REQUIRE(cpu.step().status == StepStatus::ExceptionTaken);
    }
}
void test_vfp_fpscr_requires_fpexc_enable_and_preserves_control_fields() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEEF10A10U); // VMRS r0,FPSCR
        Armv7Cpu cpu(memory);
        const StepResult disabled = cpu.step();
        REQUIRE(disabled.status == StepStatus::ExceptionTaken);
        REQUIRE(disabled.exception == CpuException::UndefinedInstruction);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEEE10A10U); // VMSR FPSCR,r0
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        const std::uint32_t control = cpsr::N | cpsr::C | (1U << 27U) |
                                      (1U << 25U) | (1U << 24U) | (2U << 22U) |
                                      (3U << 16U) | 0x9F9FU;
        cpu.set_register(0U, control);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.fpscr_value() == control);
    }
}
void test_vfp_f32_f64_conversions() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEEB70AE0U); // VCVT.F64.F32 d0,s1
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(1.25F));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(std::bit_cast<double>(cpu.vfp_double_register(0U)) == 1.25);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEEB70BC1U); // VCVT.F32.F64 s0,d1
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_double_register(1U, std::bit_cast<std::uint64_t>(-3.5));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(std::bit_cast<float>(cpu.vfp_single_register(0U)) == -3.5F);
    }
}
void test_vfp_single_and_double_arithmetic() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEE300A81U); // VADD.F32 s0,s1,s2
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(1.25F));
        cpu.set_vfp_single_register(2U, std::bit_cast<std::uint32_t>(2.5F));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(std::bit_cast<float>(cpu.vfp_single_register(0U)) == 3.75F);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEE310B02U); // VADD.F64 d0,d1,d2
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_double_register(1U, std::bit_cast<std::uint64_t>(1.5));
        cpu.set_vfp_double_register(2U, std::bit_cast<std::uint64_t>(2.25));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(std::bit_cast<double>(cpu.vfp_double_register(0U)) == 3.75);
    }
    const std::pair<std::uint32_t, float> single_cases[]{
        {0xEE300AC1U, 1.0F}, // VSUB.F32 s0,s1,s2
        {0xEE200A81U, 6.0F}, // VMUL.F32 s0,s1,s2
        {0xEE800A81U, 2.0F}  // VDIV.F32 s0,s1,s2
    };
    const float lhs[]{5.0F, 2.0F, 8.0F};
    const float rhs[]{4.0F, 3.0F, 4.0F};
    for (unsigned i = 0U; i < 3U; ++i) {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, single_cases[i].first);
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(lhs[i]));
        cpu.set_vfp_single_register(2U, std::bit_cast<std::uint32_t>(rhs[i]));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(std::bit_cast<float>(cpu.vfp_single_register(0U)) == single_cases[i].second);
    }
}
void test_vfp_unary_compare_and_fpscr_flags() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEEB00AE0U); // VABS.F32 s0,s1
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(-3.5F));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(std::bit_cast<float>(cpu.vfp_single_register(0U)) == 3.5F);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEEB10A60U); // VNEG.F32 s0,s1
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(3.5F));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(std::bit_cast<float>(cpu.vfp_single_register(0U)) == -3.5F);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEEB10AE0U); // VSQRT.F32 s0,s1
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(9.0F));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(std::bit_cast<float>(cpu.vfp_single_register(0U)) == 3.0F);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEEB40A60U); // VCMP.F32 s0,s1
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_single_register(0U, std::bit_cast<std::uint32_t>(2.0F));
        cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(1.0F));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE((cpu.fpscr_value() & cpsr::NZCV) == cpsr::C);
    }
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xEEB40AE0U); // VCMPE.F32 s0,s1
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_vfp_single_register(0U, 0x7FC00000U); // quiet NaN
        cpu.set_vfp_single_register(1U, 0U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE((cpu.fpscr_value() & cpsr::NZCV) == (cpsr::C | cpsr::V));
        REQUIRE((cpu.fpscr_value() & 1U) != 0U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_arm(memory, 0U, 0xEEE80A10U); // VMSR FPEXC,r0
        put_arm(memory, 4U, 0xEEE11A10U); // VMSR FPSCR,r1
        put_arm(memory, 8U, 0xEEF12A10U); // VMRS r2,FPSCR
        put_arm(memory, 12U, 0xEEF1FA10U); // VMRS APSR_nzcv,FPSCR

        Armv7Cpu cpu(memory);
        cpu.set_register(0U, 1U << 30U);
        cpu.set_register(1U, cpsr::N | cpsr::C | (1U << 24U));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.fpscr_value() == (cpsr::N | cpsr::C | (1U << 24U)));
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(2U) == cpu.fpscr_value());
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE((cpu.cpsr_value() & cpsr::NZCV) == (cpsr::N | cpsr::C));
    }
}
void test_vfp_fpscr_rounding_mode_is_applied() {
    AddressSpace memory; map_ram(memory);
    put_arm(memory, 0U, 0xEEE10A10U); // VMSR FPSCR,r0
    put_arm(memory, 4U, 0xEE800A81U); // VDIV.F32 s0,s1,s2
    Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
    cpu.set_register(0U, 2U << 22U); // round toward minus infinity
    cpu.set_vfp_single_register(1U, std::bit_cast<std::uint32_t>(1.0F));
    cpu.set_vfp_single_register(2U, std::bit_cast<std::uint32_t>(3.0F));
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE((cpu.fpscr_value() & (3U << 22U)) == (2U << 22U));
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.vfp_single_register(0U) == 0x3EAAAAAAU);
    REQUIRE((cpu.fpscr_value() & (1U << 4U)) != 0U); // IXC cumulative status
}

void test_vfp_core_register_transfer_and_memory() {
    {
        AddressSpace memory; map_ram(memory);
        put_arm(memory, 0U, 0xEE000A10U); // VMOV s0,r0
        put_arm(memory, 4U, 0xEE101A10U); // VMOV r1,s0
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_register(0U, 0xA5C35A3CU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.vfp_single_register(0U) == 0xA5C35A3CU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(1U) == 0xA5C35A3CU);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_arm(memory, 0U, 0xEE000A90U); // VMOV s1,r0 (extension low bit in opcode[7])
        put_arm(memory, 4U, 0xEE102A90U); // VMOV r2,s1
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_register(0U, 0xC001D00DU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.vfp_single_register(1U) == 0xC001D00DU);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.register_value(2U) == 0xC001D00DU);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_arm(memory, 0U, 0xED910A01U); // VLDR s0,[r1,#4]
        put_arm(memory, 4U, 0xED810A02U); // VSTR s0,[r1,#8]
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_register(1U, 0x200U);
        memory.write32(0x204U, 0x3F800000U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.vfp_single_register(0U) == 0x3F800000U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(memory.read32(0x208U) == 0x3F800000U);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_arm(memory, 0U, 0xED910B01U); // VLDR d0,[r1,#4]
        put_arm(memory, 4U, 0xED810B02U); // VSTR d0,[r1,#8]
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
        cpu.set_register(1U, 0x200U);
        memory.write32(0x204U, 0x89ABCDEFU);
        memory.write32(0x208U, 0x01234567U);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(cpu.vfp_double_register(0U) == 0x0123456789ABCDEFULL);
        REQUIRE(cpu.step().status == StepStatus::Executed);
        REQUIRE(memory.read32(0x208U) == 0x89ABCDEFU);
        REQUIRE(memory.read32(0x20CU) == 0x01234567U);
    }
}
void test_vfp_scalar_memory_rejects_postindex_and_writeback() {
    for (const std::uint32_t opcode : {0xEC910A01U, 0xEDB10A01U}) {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, opcode);
        Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true); cpu.set_register(1U, 0x200U);
        const StepResult result = cpu.step();
        REQUIRE(result.status == StepStatus::ExceptionTaken);
        REQUIRE(result.exception == CpuException::UndefinedInstruction);
    }
}

void test_vfp_strict_alignment_and_unimplemented_thumb_gate() {
    {
        AddressSpace memory; map_ram(memory); put_arm(memory, 0U, 0xED910A00U);
        CpuConfig config; config.strict_alignment = true;
        Armv7Cpu cpu(memory, config); cpu.set_fpexc_enabled(true); cpu.set_register(1U, 0x201U);
        const StepResult result = cpu.step();
        REQUIRE(result.status == StepStatus::ExceptionTaken);
        REQUIRE(result.exception == CpuException::DataAbort);
    }
    {
        AddressSpace memory; map_ram(memory);
        put_thumb32(memory, 0x100U, 0xEE30U, 0x0A81U); // VFP Thumb-2 remains outside CPU-C.
        Armv7Cpu cpu(memory); cpu.reset(0x100U, true); cpu.set_fpexc_enabled(true);
        const StepResult result = cpu.step();
        REQUIRE(result.status == StepStatus::ExceptionTaken);
        REQUIRE(result.exception == CpuException::UndefinedInstruction);
        REQUIRE(result.instruction_size == 4U);
    }
}
void test_memory_permissions_and_overlap() {
    AddressSpace memory; memory.map(0x1000U,0x100U,AddressSpace::ReadExecute);
    REQUIRE(memory.is_mapped(0x1000U,MemoryAccess::Read)); REQUIRE(memory.is_mapped(0x1000U,MemoryAccess::Execute));
    REQUIRE(!memory.is_mapped(0x1000U,MemoryAccess::Write));
    bool write_fault=false; try { memory.write8(0x1000U,1U); } catch (const MemoryFault&) { write_fault=true; }
    REQUIRE(write_fault); bool overlap_rejected=false;
    try { memory.map(0x1080U,0x100U,AddressSpace::ReadWrite); } catch (const std::invalid_argument&) { overlap_rejected=true; }
    REQUIRE(overlap_rejected);
}
}
int main() {
    const std::vector<std::pair<const char*,void(*)()>> tests{
        {"reset and banked registers",test_reset_and_register_banks},
        {"ARM data processing and flags",test_arm_data_processing_and_flags},
        {"ARM rotated immediate and condition skip",test_arm_rotated_immediate_and_condition_skip},
        {"ARM load/store",test_arm_load_store},
        {"ARM branch and link",test_arm_branch_and_link},
        {"ARM block transfer",test_arm_block_transfer},
        {"Thumb arithmetic and stack",test_thumb_arithmetic_and_stack},
        {"Thumb BL pair",test_thumb_bl_pair},
        {"IRQ exception and SPSR",test_irq_exception_entry_and_spsr},
        {"MRS/MSR status registers",test_mrs_msr_status_registers},
        {"SVC and exception return",test_svc_and_exception_return},
        {"Thumb IT block",test_thumb_it_block_conditions_and_flags},
        {"strict alignment and address wrap",test_strict_alignment_and_address_wrap},
        {"VFP D16 register aliases and reset",test_vfp_d16_register_aliases_and_reset},
        {"VFP FPEXC enable and feature gate",test_vfp_fpexc_enable_and_feature_gate},
        {"VFP FPSCR FPEXC gate and control fields",test_vfp_fpscr_requires_fpexc_enable_and_preserves_control_fields},
        {"VFP F32/F64 conversions",test_vfp_f32_f64_conversions},
        {"VFP single and double arithmetic",test_vfp_single_and_double_arithmetic},
        {"VFP unary, compare and FPSCR flags",test_vfp_unary_compare_and_fpscr_flags},
        {"VFP FPSCR rounding mode",test_vfp_fpscr_rounding_mode_is_applied},
        {"VFP core transfer and memory",test_vfp_core_register_transfer_and_memory},
        {"VFP strict alignment and Thumb gate",test_vfp_strict_alignment_and_unimplemented_thumb_gate},
        {"VFP scalar memory rejects post-index/writeback",test_vfp_scalar_memory_rejects_postindex_and_writeback},
        {"ARMv7 long multiply family",test_armv7_long_multiply_family},
        {"ARMv7 CLZ, reverse and extend",test_armv7_clz_reverse_and_extend},
        {"Thumb extend and reverse 16-bit",test_thumb_extend_and_reverse_16bit},
        {"Thumb-2 immediate and CLZ instructions",test_thumb2_immediate_and_clz_instructions},
        {"Thumb-2 BLX aligned PC base",test_thumb2_blx_aligns_pc_relative_base},
        {"ARMv7 bitfield and saturating families",test_armv7_bitfield_and_saturating_families},
        {"Thumb-2 wide branch, bitfield and saturating families",test_thumb2_wide_branch_bitfield_and_saturating_families},
        {"Thumb-2 immediate load/store families",test_thumb2_immediate_load_store_families},
        {"condition-code truth table",test_condition_code_truth_table},
        {"arithmetic flag edges",test_arithmetic_flag_edges},
        {"Thumb high-register destination decode",test_thumb_high_register_destination_decode},
        {"Thumb interrupt return link address",test_thumb_interrupt_return_link_address},
        {"Thumb-2 prefix length and undefined exception",test_thumb32_prefix_length_and_undefined_exception},
        {"ARM and Thumb PC pipeline values",test_arm_and_thumb_pc_pipeline_values},
        {"data abort",test_data_abort_on_unmapped_memory},
        {"memory permissions",test_memory_permissions_and_overlap},
    };
    unsigned passed=0U;
    for (const auto& [name,test]:tests) {
        try { test(); ++passed; std::cout << "[PASS] " << name << '\n'; }
        catch (const std::exception& error) { std::cerr << "[FAIL] " << name << ": " << error.what() << '\n'; return 1; }
    }
    std::cout << passed << "/" << tests.size() << " tests passed\n";
    return 0;
}
