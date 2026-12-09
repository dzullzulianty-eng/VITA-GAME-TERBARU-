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

std::pair<HleDispatchResult, std::uint32_t> invoke_catalog(
    Fixture& fixture, SceHleRegistry& registry, std::uint32_t library_nid,
    const char* library_name, std::uint32_t function_nid,
    const std::array<std::uint32_t, 4U>& arguments,
    std::uint32_t thread_id = 0x1234U, std::uint32_t process_id = 0x55U) {
    const auto token = registry.find_function_token(library_nid, library_name, 1U, function_nid);
    if (!token) throw Failure("verified catalog function token was not installed");
    fixture.put32(svc, 0xEF000000U | *token);
    Armv7Cpu cpu(fixture.memory);
    cpu.reset(svc, false);
    cpu.set_cpsr_value((cpu.cpsr_value() & ~cpsr::ModeMask) | mode_bits(CpuMode::User));
    cpu.set_register(0U, arguments[0]);
    cpu.set_register(1U, arguments[1]);
    cpu.set_register(2U, arguments[2]);
    cpu.set_register(3U, arguments[3]);
    cpu.set_register(13U, stack);
    const auto step = cpu.step();
    const auto result = registry.dispatch(cpu, fixture.memory, step, thread_id, process_id);
    return {result, cpu.register_value(0U)};
}

void verified_catalog_installs_idempotently_and_dispatches_context_services() {
    Fixture fixture;
    SceHleRegistry registry;
    const auto installed = SceSystemModuleProvider::install_verified_catalog("3.60", registry);
    CHECK(installed);
    CHECK(installed.registered_functions == 6U);
    CHECK(installed.reused_functions == 0U);
    CHECK(registry.function_count() == 6U);

    const auto repeated = SceSystemModuleProvider::install_verified_catalog("3.60", registry);
    CHECK(repeated);
    CHECK(repeated.registered_functions == 0U);
    CHECK(repeated.reused_functions == 6U);
    CHECK(registry.function_count() == 6U);

    const auto tid = invoke_catalog(fixture, registry, 0xCAE9ACE6U, "SceLibKernel",
                                    0x0FB972F9U, {});
    CHECK(tid.first);
    CHECK(tid.second == 0x1234U);
    const auto pid = invoke_catalog(fixture, registry, 0x859A24B1U, "SceThreadmgr",
                                    0x9DCB4B7AU, {});
    CHECK(pid.first);
    CHECK(pid.second == 0x55U);
}

void verified_catalog_memory_services_validate_and_preserve_guest_semantics() {
    Fixture fixture;
    SceHleRegistry registry;
    CHECK(SceSystemModuleProvider::install_verified_catalog("3.60", registry));

    constexpr std::uint32_t source = va + 0x500U;
    constexpr std::uint32_t destination = va + 0x510U;
    for (std::uint32_t i = 0U; i < 8U; ++i)
        fixture.memory.write8(source + i, static_cast<std::uint8_t>(i + 1U), MemoryPrivilege::Kernel);

    auto copied = invoke_catalog(fixture, registry, 0xCAE9ACE6U, "SceLibKernel",
                                 0x14E9DBD7U, {destination, source, 8U, 0U});
    CHECK(copied.first);
    CHECK(copied.second == destination);
    for (std::uint32_t i = 0U; i < 8U; ++i)
        CHECK(fixture.memory.read8(destination + i, MemoryPrivilege::Kernel) == i + 1U);

    auto moved = invoke_catalog(fixture, registry, 0xCAE9ACE6U, "SceLibKernel",
                                0x736753C8U, {source + 2U, source, 6U, 0U});
    CHECK(moved.first);
    const std::array<std::uint8_t, 8U> expected{{1U, 2U, 1U, 2U, 3U, 4U, 5U, 6U}};
    for (std::uint32_t i = 0U; i < expected.size(); ++i)
        CHECK(fixture.memory.read8(source + i, MemoryPrivilege::Kernel) == expected[i]);

    auto filled = invoke_catalog(fixture, registry, 0xCAE9ACE6U, "SceLibKernel",
                                 0x632980D7U, {destination, 0x1ABU, 4U, 0U});
    CHECK(filled.first);
    CHECK(filled.second == destination);
    for (std::uint32_t i = 0U; i < 4U; ++i)
        CHECK(fixture.memory.read8(destination + i, MemoryPrivilege::Kernel) == 0xABU);

    auto equal = invoke_catalog(fixture, registry, 0xCAE9ACE6U, "SceLibKernel",
                                0x9CC2BFDFU, {source, source, 8U, 0U});
    CHECK(equal.first);
    CHECK(equal.second == 0U);
    auto different = invoke_catalog(fixture, registry, 0xCAE9ACE6U, "SceLibKernel",
                                    0x9CC2BFDFU, {source, destination, 4U, 0U});
    CHECK(different.first);
    CHECK(static_cast<std::int32_t>(different.second) < 0);
}

void verified_catalog_rejects_unmapped_memory_and_unknown_firmware() {
    Fixture fixture;
    SceHleRegistry registry;
    const auto unsupported = SceSystemModuleProvider::install_verified_catalog("3.65", registry);
    CHECK(unsupported.error == SceSystemProviderError::UnsupportedFirmware);
    CHECK(registry.function_count() == 0U);
    CHECK(SceSystemModuleProvider::install_verified_catalog("3.60", registry));

    constexpr std::uint32_t source = va + 0x600U;
    constexpr std::uint32_t destination = va + 0x3FFCU;
    fixture.memory.write32(source, 0xAABBCCDDU, MemoryPrivilege::Kernel);
    const auto failed = invoke_catalog(fixture, registry, 0xCAE9ACE6U, "SceLibKernel",
                                       0x14E9DBD7U, {destination, source, 8U, 0U});
    CHECK(failed.first.error == HleDispatchError::HandlerFailure);
    CHECK(fixture.memory.read32(destination, MemoryPrivilege::Kernel) == 0U);

    const auto oversized = invoke_catalog(fixture, registry, 0xCAE9ACE6U, "SceLibKernel",
        0x632980D7U, {destination, 0xAAU, 64U * 1024U * 1024U + 1U, 0U});
    CHECK(oversized.first.error == HleDispatchError::HandlerFailure);
    CHECK(fixture.memory.read32(destination, MemoryPrivilege::Kernel) == 0U);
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
  {"successful 64-bit return R0/R1",successful_64bit_result_is_returned_in_r0_r1},
  {"verified HLE catalog installation and idempotence",verified_catalog_installs_idempotently_and_dispatches_context_services},
  {"verified HLE guest memory services",verified_catalog_memory_services_validate_and_preserve_guest_semantics},
  {"verified HLE memory validation and firmware gate",verified_catalog_rejects_unmapped_memory_and_unknown_firmware}
 };
 unsigned passed=0;for(const auto& [name,test]:tests){try{test();++passed;std::cout<<"[PASS] "<<name<<'\n';}
 catch(const std::exception& e){std::cerr<<"[FAIL] "<<name<<": "<<e.what()<<'\n';return 1;}}
 std::cout<<passed<<"/"<<tests.size()<<" tests passed\n";return 0;
}
