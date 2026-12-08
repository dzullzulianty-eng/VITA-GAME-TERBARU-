#include "vitabru/armv7/cpu.hpp"
#include "vitabru/armv7/virtual_memory.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>

using namespace vitabru::armv7;
namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void set_user_mode(Armv7Cpu& cpu) {
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User));
}
void test_user_cpu_executes_through_virtual_memory() {
    PhysicalMemory physical;
    physical.add_region(0x10000000U, 0x2000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWriteExecute);
    VirtualMemory memory(physical);
    memory.map(0x81000000U, 0x10000000U, 0x1000U, PagePermissions::user_rw());
    memory.map(0x81001000U, 0x10001000U, 0x1000U, PagePermissions::user_rw());
    memory.write32(0x81000000U, 0xE3A0002AU); // MOV r0,#42
    memory.write32(0x81000004U, 0xE5810000U); // STR r0,[r1]
    memory.write32(0x81000008U, 0xE5912000U); // LDR r2,[r1]
    memory.protect(0x81000000U, 0x1000U, PagePermissions::user_rx());

    Armv7Cpu cpu(memory);
    cpu.reset(0x81000000U, false);
    cpu.set_register(1U, 0x81001000U);
    set_user_mode(cpu);
    require(cpu.step().status == StepStatus::Executed, "MOV must execute in user mode");
    require(cpu.step().status == StepStatus::Executed, "STR must write to mapped user data");
    require(cpu.step().status == StepStatus::Executed, "LDR must read mapped user data");
    require(cpu.register_value(2U) == 42U, "CPU must observe the stored value");
    require(physical.read8(0x10001000U) == 42U, "translated physical RAM must receive the store");
}
void test_user_cpu_cannot_fetch_privileged_only_code() {
    PhysicalMemory physical;
    physical.add_region(0x10000000U, 0x1000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWriteExecute);
    VirtualMemory memory(physical);
    memory.map(0x81000000U, 0x10000000U, 0x1000U, PagePermissions::kernel_rw());
    memory.write32(0x81000000U, 0xE3A00001U);
    memory.protect(0x81000000U, 0x1000U, PagePermissions::kernel_rx());
    Armv7Cpu cpu(memory);
    cpu.reset(0x81000000U, false);
    set_user_mode(cpu);
    const auto result = cpu.step();
    require(result.status == StepStatus::ExceptionTaken, "privileged-only fetch must fault");
    require(result.exception == CpuException::PrefetchAbort, "fetch fault must become prefetch abort");
    require(cpu.mode() == CpuMode::Abort, "prefetch abort must enter Abort mode");
}
void test_user_cpu_store_to_read_only_mapping_aborts() {
    PhysicalMemory physical;
    physical.add_region(0x10000000U, 0x2000U, PhysicalMemoryKind::MainRam, PhysicalMemory::ReadWriteExecute);
    VirtualMemory memory(physical);
    memory.map(0x81000000U, 0x10000000U, 0x1000U, PagePermissions::user_rw());
    memory.map(0x81001000U, 0x10001000U, 0x1000U, PagePermissions::user_ro());
    memory.write32(0x81000000U, 0xE5810000U); // STR r0,[r1]
    memory.protect(0x81000000U, 0x1000U, PagePermissions::user_rx());
    Armv7Cpu cpu(memory);
    cpu.reset(0x81000000U, false);
    cpu.set_register(0U, 0x11223344U);
    cpu.set_register(1U, 0x81001000U);
    set_user_mode(cpu);
    const auto result = cpu.step();
    require(result.status == StepStatus::ExceptionTaken, "write to read-only page must fault");
    require(result.exception == CpuException::DataAbort, "store fault must become data abort");
    require(physical.read8(0x10001000U) == 0U, "read-only backing memory must remain unchanged");
}
}
int main() {
    try {
        test_user_cpu_executes_through_virtual_memory();
        std::cout << "[PASS] CPU user-mode execution and translated data access\n";
        test_user_cpu_cannot_fetch_privileged_only_code();
        std::cout << "[PASS] CPU privilege prevents execute access\n";
        test_user_cpu_store_to_read_only_mapping_aborts();
        std::cout << "[PASS] CPU memory permission fault enters Data Abort\n";
        std::cout << "3/3 CPU-memory integration tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "[FAIL] " << error.what() << '\n';
        return 1;
    }
}
