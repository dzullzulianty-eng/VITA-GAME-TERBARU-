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

void put_elf16(std::vector<std::uint8_t>& bytes,std::size_t offset,std::uint16_t value){
 bytes[offset]=static_cast<std::uint8_t>(value&0xFFU);
 bytes[offset+1U]=static_cast<std::uint8_t>(value>>8U);
}
void put_elf32(std::vector<std::uint8_t>& bytes,std::size_t offset,std::uint32_t value){
 for(unsigned i=0;i<4U;++i)bytes[offset+i]=static_cast<std::uint8_t>(value>>(i*8U));
}
void write_test_elf_header(std::vector<std::uint8_t>& file,std::uint16_t type,
                           std::uint32_t entry,std::uint32_t phoff,std::uint16_t phnum){
 file[0]=0x7FU;file[1]='E';file[2]='L';file[3]='F';
 file[4]=1U;file[5]=1U;file[6]=1U;
 put_elf16(file,0x10U,type);put_elf16(file,0x12U,40U);
 put_elf32(file,0x14U,1U);put_elf32(file,0x18U,entry);put_elf32(file,0x1CU,phoff);
 put_elf32(file,0x20U,0U);put_elf32(file,0x24U,0x05000000U);
 put_elf16(file,0x28U,52U);put_elf16(file,0x2AU,32U);put_elf16(file,0x2CU,phnum);
 put_elf16(file,0x2EU,40U);put_elf16(file,0x30U,0U);put_elf16(file,0x32U,0U);
}
void write_test_load_header(std::vector<std::uint8_t>& file,std::size_t offset,
                            std::uint32_t file_offset,std::uint32_t vaddr,
                            std::uint32_t file_size,std::uint32_t memory_size,
                            std::uint32_t flags){
 put_elf32(file,offset,1U);put_elf32(file,offset+4U,file_offset);
 put_elf32(file,offset+8U,vaddr);put_elf32(file,offset+12U,vaddr);
 put_elf32(file,offset+16U,file_size);put_elf32(file,offset+20U,memory_size);
 put_elf32(file,offset+24U,flags);put_elf32(file,offset+28U,0x1000U);
}
std::vector<std::uint8_t> make_module_with_non_executable_stop(){
 constexpr std::uint32_t first=0x1000U,second=0x2000U,rela=0x3000U;
 std::vector<std::uint8_t> file(0x3014U,0U);
 write_test_elf_header(file,0xFE04U,0U,52U,3U);
 write_test_load_header(file,52U,first,0U,0x100U,0x1000U,5U);
 write_test_load_header(file,84U,second,0x1000U,8U,0x2000U,6U);
 put_elf32(file,116U,0x60000000U);put_elf32(file,120U,rela);
 put_elf32(file,124U,0U);put_elf32(file,128U,0U);
 put_elf32(file,132U,20U);put_elf32(file,136U,20U);put_elf32(file,140U,4U);
 put_elf32(file,first+0x44U,0x80U);
 put_elf32(file,first+0x48U,0x40000010U);
 put_elf32(file,first+0x80U,0xE3A0002AU);
 const std::uint32_t short_first=1U|(2U<<8U)|(1U<<16U);
 put_elf32(file,rela,short_first);put_elf32(file,rela+4U,0x09000000U);
 const std::uint32_t long_first=(3U<<8U)|(1U<<16U);
 put_elf32(file,rela+8U,long_first);put_elf32(file,rela+12U,0x90U);
 put_elf32(file,rela+16U,4U);
 return file;
}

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

void test_thread_vfp_register_state_isolated_across_scheduler_interleaving(){
 GuestFixture guest;SceHleRegistry hle;
 guest.put32(GuestFixture::va+0x100U,0xEE000A10U); // VMOV s0,r0
 guest.put32(GuestFixture::va+0x104U,0xED810A00U); // VSTR s0,[r1]
 KernelThreadManager threads(guest.vm,hle);
 const auto first=threads.create(21U,"vfp-first",GuestFixture::va+0x100U,
                                 GuestFixture::va+0x3000U,0x1000U,32U);
 const auto second=threads.create(21U,"vfp-second",GuestFixture::va+0x100U,
                                  GuestFixture::va+0x3000U,0x1000U,32U);
 CHECK(first&&second);
 constexpr std::uint32_t first_value=0x3F800001U;
 constexpr std::uint32_t second_value=0x40000002U;
 CHECK(threads.set_guest_register(first.thread_id,0U,first_value));
 CHECK(threads.set_guest_register(first.thread_id,1U,GuestFixture::va+0x500U));
 CHECK(threads.set_guest_register(second.thread_id,0U,second_value));
 CHECK(threads.set_guest_register(second.thread_id,1U,GuestFixture::va+0x504U));
 CHECK(threads.step(first.thread_id).error==KernelRuntimeError::None);
 CHECK(threads.step(second.thread_id).error==KernelRuntimeError::None);
 CHECK(threads.step(first.thread_id).error==KernelRuntimeError::None);
 CHECK(threads.step(second.thread_id).error==KernelRuntimeError::None);
 auto read_guest_word=[&](std::uint32_t address){
  const std::uint32_t physical=GuestFixture::pa+(address-GuestFixture::va);
  return static_cast<std::uint32_t>(guest.physical.read8(physical)) |
         (static_cast<std::uint32_t>(guest.physical.read8(physical+1U))<<8U) |
         (static_cast<std::uint32_t>(guest.physical.read8(physical+2U))<<16U) |
         (static_cast<std::uint32_t>(guest.physical.read8(physical+3U))<<24U);
 };
 CHECK(read_guest_word(GuestFixture::va+0x500U)==first_value);
 CHECK(read_guest_word(GuestFixture::va+0x504U)==second_value);
}

void test_thread_neon_register_state_isolated_across_scheduler_interleaving(){
 GuestFixture guest;SceHleRegistry hle;
 guest.put32(GuestFixture::va+0x100U,0xF420070FU); // VLD1.8 {D0},[R0]
 guest.put32(GuestFixture::va+0x104U,0xF401070FU); // VST1.8 {D0},[R1]
 guest.put32(GuestFixture::va+0x500U,0x11223344U);
 guest.put32(GuestFixture::va+0x504U,0x55667788U);
 guest.put32(GuestFixture::va+0x510U,0xAABBCCDDU);
 guest.put32(GuestFixture::va+0x514U,0xEEFF0011U);
 KernelThreadManager threads(guest.vm,hle);
 const auto first=threads.create(22U,"neon-first",GuestFixture::va+0x100U,
                                 GuestFixture::va+0x3000U,0x1000U,32U);
 const auto second=threads.create(22U,"neon-second",GuestFixture::va+0x100U,
                                  GuestFixture::va+0x3000U,0x1000U,32U);
 CHECK(first&&second);
 CHECK(threads.set_guest_register(first.thread_id,0U,GuestFixture::va+0x500U));
 CHECK(threads.set_guest_register(first.thread_id,1U,GuestFixture::va+0x600U));
 CHECK(threads.set_guest_register(second.thread_id,0U,GuestFixture::va+0x510U));
 CHECK(threads.set_guest_register(second.thread_id,1U,GuestFixture::va+0x610U));
 CHECK(threads.step(first.thread_id).error==KernelRuntimeError::None);
 CHECK(threads.step(second.thread_id).error==KernelRuntimeError::None);
 CHECK(threads.step(first.thread_id).error==KernelRuntimeError::None);
 CHECK(threads.step(second.thread_id).error==KernelRuntimeError::None);
 auto read_guest_word=[&](std::uint32_t address){
  const std::uint32_t physical=GuestFixture::pa+(address-GuestFixture::va);
  return static_cast<std::uint32_t>(guest.physical.read8(physical)) |
         (static_cast<std::uint32_t>(guest.physical.read8(physical+1U))<<8U) |
         (static_cast<std::uint32_t>(guest.physical.read8(physical+2U))<<16U) |
         (static_cast<std::uint32_t>(guest.physical.read8(physical+3U))<<24U);
 };
 CHECK(read_guest_word(GuestFixture::va+0x600U)==0x11223344U);
 CHECK(read_guest_word(GuestFixture::va+0x604U)==0x55667788U);
 CHECK(read_guest_word(GuestFixture::va+0x610U)==0xAABBCCDDU);
 CHECK(read_guest_word(GuestFixture::va+0x614U)==0xEEFF0011U);
}

void test_thread_manager_marks_unhandled_svc_as_faulted(){
 GuestFixture guest;SceHleRegistry hle;guest.put32(GuestFixture::va+0x100U,0xEF000099U);
 KernelThreadManager threads(guest.vm,hle);
 const auto thread=threads.create(1U,"bad-svc",GuestFixture::va+0x100U,GuestFixture::va+0x3000U,0x1000U);
 CHECK(static_cast<bool>(thread));const auto step=threads.step(thread.thread_id);
 CHECK(step.error==KernelRuntimeError::GuestExecutionFault);
 CHECK(threads.find(thread.thread_id)->state==KernelThreadState::Faulted);
}

void test_thread_creation_rejects_stack_with_unmapped_middle_page(){
 GuestFixture guest;SceHleRegistry hle;
 guest.vm.unmap(GuestFixture::va+0x3000U,0x1000U);
 KernelThreadManager threads(guest.vm,hle);
 const auto thread=threads.create(2U,"stack-hole",GuestFixture::va+0x100U,
                                  GuestFixture::va+0x2000U,0x3000U);
 CHECK(!static_cast<bool>(thread));
 CHECK(thread.error==KernelRuntimeError::PermissionFailure);
 CHECK(!threads.find(thread.thread_id).has_value());
}

void test_thread_creation_rejects_unaligned_arm_entry(){
 GuestFixture guest;SceHleRegistry hle;
 KernelThreadManager threads(guest.vm,hle);
 const auto thread=threads.create(3U,"unaligned-arm",GuestFixture::va+0x102U,
                                  GuestFixture::va+0x3000U,0x1000U);
 CHECK(!static_cast<bool>(thread));
 CHECK(thread.error==KernelRuntimeError::InvalidArgument);
}

void test_thread_manager_faults_when_hle_handler_throws(){
 GuestFixture guest;SceHleRegistry hle;
 const auto registered=hle.register_function(0x1111U,"SceFixtureLib",1U,0x3333U,
  [](const std::array<std::uint32_t,4U>&,VirtualMemory&)->std::int32_t{
   throw std::runtime_error("intentional fixture failure");
  });
 CHECK(static_cast<bool>(registered));
 guest.put32(GuestFixture::va+0x100U,0xEF000000U|registered.dispatch_token);
 KernelThreadManager threads(guest.vm,hle);
 const auto thread=threads.create(4U,"hle-failure",GuestFixture::va+0x100U,
                                  GuestFixture::va+0x3000U,0x1000U);
 CHECK(static_cast<bool>(thread));
 const auto step=threads.step(thread.thread_id);
 CHECK(step.error==KernelRuntimeError::GuestExecutionFault);
 CHECK(!step.hle_dispatched);
 CHECK(step.message.find("intentional fixture failure")!=std::string::npos);
 CHECK(threads.find(thread.thread_id)->state==KernelThreadState::Faulted);
}

void test_scheduler_obeys_priority_and_round_robins_within_priority(){
 GuestFixture guest;SceHleRegistry hle;
 guest.put32(GuestFixture::va+0x100U,0xE3A00001U);
 guest.put32(GuestFixture::va+0x200U,0xE3A00002U);
 guest.put32(GuestFixture::va+0x300U,0xE3A00003U);
 KernelThreadManager threads(guest.vm,hle);
 const auto first=threads.create(5U,"priority-first",GuestFixture::va+0x100U,
                                 GuestFixture::va+0x3000U,0x1000U,10U);
 const auto second=threads.create(5U,"priority-second",GuestFixture::va+0x200U,
                                  GuestFixture::va+0x3000U,0x1000U,10U);
 const auto lower=threads.create(5U,"lower-priority",GuestFixture::va+0x300U,
                                 GuestFixture::va+0x3000U,0x1000U,20U);
 CHECK(first&&second&&lower);
 const auto first_run=threads.run_round_robin(1U);CHECK(first_run.instructions_executed==1U);
 CHECK(threads.find(first.thread_id)->instruction_count==1U);
 CHECK(threads.find(second.thread_id)->instruction_count==0U);
 CHECK(threads.find(lower.thread_id)->instruction_count==0U);
 const auto second_run=threads.run_round_robin(1U);CHECK(second_run.instructions_executed==1U);
 CHECK(threads.find(first.thread_id)->instruction_count==1U);
 CHECK(threads.find(second.thread_id)->instruction_count==1U);
 CHECK(threads.find(lower.thread_id)->instruction_count==0U);
}

void test_module_manager_rejects_invalid_image_without_leaking_mapping(){
 PhysicalMemory physical;VirtualMemory vm(physical);SceHleRegistry hle;SceModuleManager modules(physical,vm,hle);
 ExecutableLoaderConfig config;config.physical_pool_base=0x70000000U;config.physical_pool_size=0x4000U;
 const std::array<std::uint8_t,4U> invalid{0U,1U,2U,3U};
 const auto result=modules.load("invalid",invalid,config);
 CHECK(!static_cast<bool>(result));CHECK(result.module_id==0U);
 CHECK(modules.size()==0U);CHECK(physical.region_count()==0U);CHECK(vm.mapping_count()==0U);
}

void test_module_manager_rejects_non_executable_module_stop_and_rolls_back(){
 PhysicalMemory physical;VirtualMemory vm(physical);SceHleRegistry hle;SceModuleManager modules(physical,vm,hle);
 ExecutableLoaderConfig config;config.physical_pool_base=0x70000000U;config.physical_pool_size=0x4000U;
 const auto image=make_module_with_non_executable_stop();
 const auto result=modules.load("bad-module-stop",image,config);
 CHECK(!static_cast<bool>(result));
 CHECK(result.error==KernelRuntimeError::ModuleParseFailure);
 CHECK(result.module_id==0U);CHECK(modules.size()==0U);
 CHECK(physical.region_count()==0U);CHECK(vm.mapping_count()==0U);
}
}
int main(){
 const std::vector<std::pair<const char*,void(*)()>> tests{
  {"kernel memory manager allocate/release",test_kernel_memory_manager_allocates_maps_and_releases_transactionally},
  {"kernel memory manager rollback",test_kernel_memory_manager_rolls_back_when_virtual_mapping_conflicts},
  {"process lifecycle",test_process_table_lifecycle},
  {"mutex semaphore event flags",test_mutex_semaphore_and_event_flag_state_machines},
  {"user SVC HLE thread",test_thread_manager_executes_user_svc_and_dispatches_hle},
  {"per-thread VFP state through scheduler interleaving",test_thread_vfp_register_state_isolated_across_scheduler_interleaving},
  {"per-thread NEON register state through scheduler interleaving",test_thread_neon_register_state_isolated_across_scheduler_interleaving},
  {"unhandled SVC thread fault",test_thread_manager_marks_unhandled_svc_as_faulted},
  {"thread stack full-range validation",test_thread_creation_rejects_stack_with_unmapped_middle_page},
  {"ARM thread entry alignment",test_thread_creation_rejects_unaligned_arm_entry},
  {"HLE callback exception fails closed",test_thread_manager_faults_when_hle_handler_throws},
  {"priority scheduler and equal-priority rotation",test_scheduler_obeys_priority_and_round_robins_within_priority},
  {"module loader invalid image rollback",test_module_manager_rejects_invalid_image_without_leaking_mapping},
  {"non-executable module_stop rollback",test_module_manager_rejects_non_executable_module_stop_and_rolls_back}
 };
 unsigned passed=0;for(const auto& [name,test]:tests){try{test();++passed;std::cout<<"[PASS] "<<name<<'\n';}catch(const std::exception& e){std::cerr<<"[FAIL] "<<name<<": "<<e.what()<<'\n';return 1;}}
 std::cout<<passed<<"/"<<tests.size()<<" tests passed\n";return 0;
}
