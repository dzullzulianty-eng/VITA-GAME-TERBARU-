#include "vitabru/armv7/cpu.hpp"
#include "vitabru/armv7/memory.hpp"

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
