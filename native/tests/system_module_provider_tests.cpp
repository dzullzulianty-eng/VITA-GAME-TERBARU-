#include "vitabru/armv7/kernel_runtime.hpp"
#include "vitabru/armv7/system_module_provider.hpp"
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
using namespace vitabru::armv7;
namespace {
struct Failure:std::runtime_error{using std::runtime_error::runtime_error;};
#define CHECK(v) do{if(!(v))throw Failure(std::string("failed: ")+#v+" line "+std::to_string(__LINE__));}while(false)
constexpr std::uint32_t va=0x82000000U,pa=0x52000000U,size=0x4000U,svc=va+0x100U,stack=va+0x3000U;
struct Fixture{
 PhysicalMemory physical;VirtualMemory memory;
 Fixture():memory(physical){physical.add_region(pa,size,PhysicalMemoryKind::MainRam,PhysicalMemory::ReadWriteExecute,"HLE fixture");memory.map(va,pa,size,PagePermissions{true,true,true,true});}
 void put32(std::uint32_t address,std::uint32_t value){memory.write32(address,value,MemoryPrivilege::Kernel);}
};
SceModuleImage make_module(std::uint16_t flags=1U){
 SceModuleImage image;image.info.name="SceLibKernel";image.info.module_nid=0xF9C9C52FU;
 SceLibraryExport lib;lib.name="SceLibKernel";lib.library_nid=0xCAE9ACE6U;lib.version=1U;lib.flags=flags;
 lib.functions.push_back({0x0FB972F9U,va+0x200U});image.exports.push_back(std::move(lib));return image;
}
void provider_uses_actual_importable_export(){
 Fixture f;SceHleRegistry h;auto r=SceSystemModuleProvider::install_verified_handlers("3.60",make_module(),f.memory,h);
 CHECK(r);CHECK(r.registered_functions==1U);CHECK(h.function_count()==1U);
 auto token=h.find_function_token(0xCAE9ACE6U,"SceLibKernel",1U,0x0FB972F9U);CHECK(token);
 f.put32(svc,0xEF000000U|*token);Armv7Cpu cpu(f.memory);cpu.reset(svc,false);
 cpu.set_cpsr_value((cpu.cpsr_value()&~cpsr::ModeMask)|mode_bits(CpuMode::User));cpu.set_register(13U,stack);
 auto step=cpu.step();auto result=h.dispatch(cpu,f.memory,step,0x1234U,0x55U);
 CHECK(result);CHECK(cpu.register_value(0U)==0x1234U);CHECK(cpu.mode()==CpuMode::User);
}
void provider_rejects_non_importable_export(){
 Fixture f;SceHleRegistry h;auto r=SceSystemModuleProvider::install_verified_handlers("3.60",make_module(0U),f.memory,h);
 CHECK(r.error==SceSystemProviderError::LibraryNotImportable);CHECK(h.function_count()==0U);
}
void provider_rejects_unknown_firmware_and_wrong_module(){
 Fixture f;SceHleRegistry h;auto image=make_module();
 auto r=SceSystemModuleProvider::install_verified_handlers("3.65",image,f.memory,h);CHECK(r.error==SceSystemProviderError::UnsupportedFirmware);
 image.info.module_nid^=1U;r=SceSystemModuleProvider::install_verified_handlers("3.60",image,f.memory,h);
 CHECK(r.error==SceSystemProviderError::ModuleIdentityMismatch);CHECK(h.function_count()==0U);
}
void thread_manager_passes_thread_and_process_ids(){
 Fixture f;SceHleRegistry h;
 auto reg=h.register_context_function(0x1234U,"SceContextFixture",1U,0x5678U,[](HleCallContext& c){return static_cast<std::int32_t>(c.thread_id+c.process_id);});
 CHECK(reg);f.put32(svc,0xEF000000U|reg.dispatch_token);
 KernelThreadManager threads(f.memory,h);auto t=threads.create(0x40U,"main",svc,stack,0x800U);CHECK(t);
 auto r=threads.step(t.thread_id);CHECK(r.error==KernelRuntimeError::None);CHECK(r.hle_dispatched);
 CHECK(threads.guest_register(t.thread_id,0U).value()==t.thread_id+0x40U);CHECK(threads.guest_pc(t.thread_id).value()==svc+4U);
}
void callback_failure_does_not_commit_staged_return(){
 Fixture f;SceHleRegistry h;
 auto reg=h.register_context_function(0x1234U,"SceThrowFixture",1U,0x9ABCDEF0U,[](HleCallContext& c)->std::int32_t{c.set_return_u64(0x1122334455667788ULL);throw std::runtime_error("expected");});
 CHECK(reg);f.put32(svc,0xEF000000U|reg.dispatch_token);Armv7Cpu cpu(f.memory);cpu.reset(svc,false);
 cpu.set_cpsr_value((cpu.cpsr_value()&~cpsr::ModeMask)|mode_bits(CpuMode::User));cpu.set_register(0U,0xAABBCCDDU);
 cpu.set_register(1U,0x55667788U);cpu.set_register(13U,stack);auto step=cpu.step();auto r=h.dispatch(cpu,f.memory,step,9U,3U);
 CHECK(r.error==HleDispatchError::HandlerFailure);CHECK(!r.handled);CHECK(cpu.mode()==CpuMode::Supervisor);
 CHECK(cpu.register_value(0U)==0xAABBCCDDU);CHECK(cpu.register_value(1U)==0x55667788U);
}

void successful_64bit_result_is_returned_in_r0_r1() {
    Fixture fixture;
    SceHleRegistry registry;
    const auto registration = registry.register_context_function(
        0x1234U, "Sce64BitReturnFixture", 1U, 0xABCDEF01U,
        [](HleCallContext& context) {
            context.set_return_u64(0x1122334455667788ULL);
            return 0;
        });
    CHECK(registration);
    fixture.put32(svc, 0xEF000000U | registration.dispatch_token);

    Armv7Cpu cpu(fixture.memory);
    cpu.reset(svc, false);
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User));
    cpu.set_register(13U, stack);

    const auto step = cpu.step();
    CHECK(step.status == StepStatus::ExceptionTaken);
    const auto result = registry.dispatch(cpu, fixture.memory, step, 7U, 3U);
    CHECK(result);
    CHECK(cpu.register_value(0U) == 0x55667788U);
    CHECK(cpu.register_value(1U) == 0x11223344U);
    CHECK(cpu.mode() == CpuMode::User);
}

void stack_argument_index_overflow_is_rejected() {
    Fixture fixture;
    Armv7Cpu cpu(fixture.memory);
    cpu.reset();
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User));
    cpu.set_register(13U, stack);

    HleCallContext context{cpu, fixture.memory, 1U, 1U};
    const std::size_t overflowing_index =
        static_cast<std::size_t>(std::numeric_limits<std::uint64_t>::max() / 4U + 4U);
    CHECK(!context.argument_word(overflowing_index));
}

void stack_argument_reads_banked_user_sp(){
 Fixture f;SceHleRegistry h;auto reg=h.register_context_function(0x1234U,"SceStackFixture",1U,0x1111U,[](HleCallContext& c){auto v=c.argument_word(4U);if(!v)throw std::runtime_error("missing");return static_cast<std::int32_t>(*v+c.thread_id);});
 CHECK(reg);f.put32(svc,0xEF000000U|reg.dispatch_token);f.put32(stack,0x1234U);
 Armv7Cpu cpu(f.memory);cpu.reset(svc,false);cpu.set_cpsr_value((cpu.cpsr_value()&~cpsr::ModeMask)|mode_bits(CpuMode::User));
 cpu.set_register(13U,stack);auto step=cpu.step();auto r=h.dispatch(cpu,f.memory,step,0x40U,0x20U);
 CHECK(r);CHECK(cpu.register_value(0U)==0x1274U);
}
}
int main(){
 const std::vector<std::pair<const char*,void(*)()>> tests{
  {"verified importable export",provider_uses_actual_importable_export},
  {"non-importable export rejected",provider_rejects_non_importable_export},
  {"firmware/module identity",provider_rejects_unknown_firmware_and_wrong_module},
  {"thread/process context propagation",thread_manager_passes_thread_and_process_ids},
  {"callback failure atomicity",callback_failure_does_not_commit_staged_return},
  {"banked User SP argument",stack_argument_reads_banked_user_sp},
  {"stack argument index overflow",stack_argument_index_overflow_is_rejected},
  {"successful 64-bit return R0/R1",successful_64bit_result_is_returned_in_r0_r1}
 };
 unsigned passed=0;for(const auto& [name,test]:tests){try{test();++passed;std::cout<<"[PASS] "<<name<<'\n';}
 catch(const std::exception& e){std::cerr<<"[FAIL] "<<name<<": "<<e.what()<<'\n';return 1;}}
 std::cout<<passed<<"/"<<tests.size()<<" tests passed\n";return 0;
}
