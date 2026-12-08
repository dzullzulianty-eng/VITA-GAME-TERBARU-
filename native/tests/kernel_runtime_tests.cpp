#include "vitabru/armv7/kernel_runtime.hpp"
#include <array>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
using namespace vitabru::armv7;
namespace {
struct Failure:std::runtime_error{using std::runtime_error::runtime_error;};
#define CHECK(x) do{if(!(x))throw Failure(std::string("failed: ")+#x+" at line "+std::to_string(__LINE__));}while(false)

void test_kernel_memory_manager_allocates_maps_and_releases_transactionally(){
 PhysicalMemory physical;VirtualMemory vm(physical);
 KernelMemoryManager manager(physical,vm,0x60000000U,0x10000U,0x81000000U,0x10000U);
 const auto allocated=manager.allocate(0x2500U,PagePermissions::user_rw(),PhysicalMemoryKind::MainRam,"test block");
 CHECK(static_cast<bool>(allocated));CHECK(allocated.block.size==0x3000U);
 CHECK(manager.allocation_count()==1U);CHECK(vm.is_mapped(allocated.block.virtual_base,MemoryAccess::Read,MemoryPrivilege::User));
 CHECK(vm.is_mapped(allocated.block.virtual_base,MemoryAccess::Write,MemoryPrivilege::User));
 CHECK(!vm.is_mapped(allocated.block.virtual_base,MemoryAccess::Execute,MemoryPrivilege::User));
 CHECK(manager.release(allocated.block.handle));
 CHECK(manager.allocation_count()==0U);CHECK(!vm.is_mapped(allocated.block.virtual_base,MemoryAccess::Read,MemoryPrivilege::User));
 CHECK(physical.region_count()==0U);
}

void test_kernel_memory_manager_rolls_back_when_virtual_mapping_conflicts(){
 PhysicalMemory physical;VirtualMemory vm(physical);
 physical.add_region(0x50000000U,0x1000U,PhysicalMemoryKind::MainRam,PhysicalMemory::ReadWriteExecute,"conflict");
 vm.map(0x82000000U,0x50000000U,0x1000U,PagePermissions::user_rw());
 KernelMemoryManager manager(physical,vm,0x60000000U,0x4000U,0x82000000U,0x4000U);
 const auto result=manager.allocate(0x1000U,PagePermissions::user_rw());
 CHECK(!static_cast<bool>(result));CHECK(manager.allocation_count()==0U);
 CHECK(physical.region_count()==1U);CHECK(vm.is_mapped(0x82000000U,MemoryAccess::Read,MemoryPrivilege::User));
}

void test_process_table_lifecycle(){
 KernelProcessTable processes;const auto p=processes.create("fixture",7U);
 CHECK(static_cast<bool>(p));CHECK(p.process_id!=0U);
 CHECK(processes.find(p.process_id)->state==KernelProcessState::Created);
 CHECK(processes.mark_running(p.process_id));
 CHECK(processes.find(p.process_id)->state==KernelProcessState::Running);
 CHECK(processes.exit(p.process_id,42));
 const auto ended=processes.find(p.process_id);CHECK(ended->state==KernelProcessState::Exited);CHECK(ended->exit_code==42);
 CHECK(!static_cast<bool>(processes.mark_running(p.process_id)));
}

void test_mutex_semaphore_and_event_flag_state_machines(){
 KernelSyncManager sync;
 const auto mutex=sync.create_mutex();CHECK(mutex.succeeded());
 CHECK(sync.try_lock_mutex(mutex.handle,11U).status==KernelSyncStatus::Acquired);
 CHECK(sync.try_lock_mutex(mutex.handle,12U).status==KernelSyncStatus::WouldBlock);
 CHECK(sync.unlock_mutex(mutex.handle,12U).status==KernelSyncStatus::NotOwner);
 CHECK(sync.unlock_mutex(mutex.handle,11U).status==KernelSyncStatus::Released);
 CHECK(sync.destroy(mutex.handle));

 const auto sema=sync.create_semaphore(1U,2U);CHECK(sema.succeeded());
 CHECK(sync.try_wait_semaphore(sema.handle).status==KernelSyncStatus::Acquired);
 CHECK(sync.try_wait_semaphore(sema.handle).status==KernelSyncStatus::WouldBlock);
 CHECK(sync.signal_semaphore(sema.handle,2U).status==KernelSyncStatus::Signaled);
 CHECK(sync.signal_semaphore(sema.handle).status==KernelSyncStatus::Overflow);
 CHECK(sync.try_wait_semaphore(sema.handle,2U).status==KernelSyncStatus::Acquired);

 const auto event=sync.create_event_flag();CHECK(event.succeeded());
 CHECK(sync.set_event_flag(event.handle,0x5U).status==KernelSyncStatus::Signaled);
 CHECK(sync.try_wait_event_flag(event.handle,0x7U,true).status==KernelSyncStatus::WouldBlock);
 CHECK(sync.try_wait_event_flag(event.handle,0x5U,true,true).status==KernelSyncStatus::Satisfied);
 CHECK(sync.try_wait_event_flag(event.handle,0x1U,false).status==KernelSyncStatus::WouldBlock);
 CHECK(sync.set_event_flag(event.handle,0xFU).status==KernelSyncStatus::Signaled);
 CHECK(sync.clear_event_flag(event.handle,0x5U).event_bits==0xAU);
 CHECK(sync.try_wait_event_flag(event.handle,0xAU,true).status==KernelSyncStatus::Satisfied);
}

struct GuestFixture{
 PhysicalMemory physical;VirtualMemory vm;
 static constexpr std::uint32_t va=0x82000000U,pa=0x30000000U;
 GuestFixture():vm(physical){
  physical.add_region(pa,0x5000U,PhysicalMemoryKind::MainRam,PhysicalMemory::ReadWriteExecute,"guest thread fixture");
  vm.map(va,pa,0x5000U,PagePermissions{true,true,true,true});
 }
 void put32(std::uint32_t addr,std::uint32_t value){
  const auto p=pa+(addr-va);for(unsigned i=0;i<4U;++i)physical.write8(p+i,static_cast<std::uint8_t>(value>>(i*8U)));
 }
};

void test_thread_manager_executes_user_svc_and_dispatches_hle(){
 GuestFixture guest;SceHleRegistry hle;
 const auto registered=hle.register_function(0x1111U,"SceFixtureLib",1U,0x2222U,
  [](const std::array<std::uint32_t,4U>&,VirtualMemory&){return 77;});
 CHECK(static_cast<bool>(registered));
 guest.put32(GuestFixture::va+0x100U,0xEF000000U|registered.dispatch_token);
 KernelThreadManager threads(guest.vm,hle);
 const auto thread=threads.create(1U,"main",GuestFixture::va+0x100U,GuestFixture::va+0x3000U,0x1000U,64U);
 CHECK(static_cast<bool>(thread));
 const auto step=threads.step(thread.thread_id);
 CHECK(step.error==KernelRuntimeError::None);CHECK(step.hle_dispatched);
 CHECK(threads.find(thread.thread_id)->state==KernelThreadState::Ready);
 CHECK(threads.guest_register(thread.thread_id,0U).value()==77U);
 CHECK(threads.guest_pc(thread.thread_id).value()==GuestFixture::va+0x104U);
 CHECK(threads.find(thread.thread_id)->instruction_count==1U);
}

void test_thread_manager_marks_unhandled_svc_as_faulted(){
 GuestFixture guest;SceHleRegistry hle;guest.put32(GuestFixture::va+0x100U,0xEF000099U);
 KernelThreadManager threads(guest.vm,hle);
 const auto thread=threads.create(1U,"bad-svc",GuestFixture::va+0x100U,GuestFixture::va+0x3000U,0x1000U);
 CHECK(static_cast<bool>(thread));const auto step=threads.step(thread.thread_id);
 CHECK(step.error==KernelRuntimeError::GuestExecutionFault);
 CHECK(threads.find(thread.thread_id)->state==KernelThreadState::Faulted);
}

void test_module_manager_rejects_invalid_image_without_leaking_mapping(){
 PhysicalMemory physical;VirtualMemory vm(physical);SceHleRegistry hle;SceModuleManager modules(physical,vm,hle);
 ExecutableLoaderConfig config;config.physical_pool_base=0x70000000U;config.physical_pool_size=0x4000U;
 const std::array<std::uint8_t,4U> invalid{0U,1U,2U,3U};
 const auto result=modules.load("invalid",invalid,config);
 CHECK(!static_cast<bool>(result));CHECK(result.module_id==0U);
 CHECK(modules.size()==0U);CHECK(physical.region_count()==0U);CHECK(vm.mapping_count()==0U);
}
}
int main(){
 const std::vector<std::pair<const char*,void(*)()>> tests{
  {"kernel memory manager allocate/release",test_kernel_memory_manager_allocates_maps_and_releases_transactionally},
  {"kernel memory manager rollback",test_kernel_memory_manager_rolls_back_when_virtual_mapping_conflicts},
  {"process lifecycle",test_process_table_lifecycle},
  {"mutex semaphore event flags",test_mutex_semaphore_and_event_flag_state_machines},
  {"user SVC HLE thread",test_thread_manager_executes_user_svc_and_dispatches_hle},
  {"unhandled SVC thread fault",test_thread_manager_marks_unhandled_svc_as_faulted},
  {"module loader invalid image rollback",test_module_manager_rejects_invalid_image_without_leaking_mapping}
 };
 unsigned passed=0;for(const auto& [name,test]:tests){try{test();++passed;std::cout<<"[PASS] "<<name<<'\n';}catch(const std::exception& e){std::cerr<<"[FAIL] "<<name<<": "<<e.what()<<'\n';return 1;}}
 std::cout<<passed<<"/"<<tests.size()<<" tests passed\n";return 0;
}
