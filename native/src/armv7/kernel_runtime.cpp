#include "vitabru/armv7/kernel_runtime.hpp"
#include <algorithm>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace vitabru::armv7 {
namespace {
constexpr std::uint64_t kEnd32=std::uint64_t{1}<<32U;
constexpr std::uint64_t kPage=kArmv7SmallPageSize;
std::uint64_t aligned_size(std::size_t n){
 if(!n||static_cast<std::uint64_t>(n)>std::numeric_limits<std::uint64_t>::max()-(kPage-1U))
  throw std::invalid_argument("Invalid memory block size");
 return (static_cast<std::uint64_t>(n)+kPage-1U)&~(kPage-1U);
}
[[nodiscard]] bool guest_range_accessible(
 VirtualMemory& memory,std::uint32_t address,std::uint64_t size,MemoryAccess access) noexcept {
 if(!size)return false;
 const std::uint64_t end=static_cast<std::uint64_t>(address)+size;
 if(end>kEnd32)return false;
 std::uint64_t cursor=address;
 try{
  while(cursor<end){
   const auto translation=memory.translate(static_cast<std::uint32_t>(cursor),access,MemoryPrivilege::User);
   const std::uint64_t mapping_end=
    static_cast<std::uint64_t>(translation.virtual_mapping_base)+translation.mapping_size;
   if(mapping_end<=cursor||mapping_end>kEnd32)return false;
   cursor=std::min(end,mapping_end);
  }
 }catch(...){return false;}
 return true;
}
std::uint8_t physical_perms(const PagePermissions& p){
 std::uint8_t v=0;if(p.read)v|=PhysicalMemory::Read;if(p.write)v|=PhysicalMemory::Write;if(p.execute)v|=PhysicalMemory::Execute;return v;
}
KernelRuntimeResult kr(KernelRuntimeError e,std::string m){return {e,std::move(m)};}
KernelMemoryResult km(KernelRuntimeError e,std::string m){KernelMemoryResult r;r.error=e;r.message=std::move(m);return r;}
}
const char* kernel_runtime_error_name(KernelRuntimeError e) noexcept{
 switch(e){
 case KernelRuntimeError::None:return "none";case KernelRuntimeError::InvalidArgument:return "invalid-argument";
 case KernelRuntimeError::InvalidHandle:return "invalid-handle";case KernelRuntimeError::OutOfMemory:return "out-of-memory";
 case KernelRuntimeError::AddressSpaceExhausted:return "address-space-exhausted";case KernelRuntimeError::MappingFailure:return "mapping-failure";
 case KernelRuntimeError::PermissionFailure:return "permission-failure";case KernelRuntimeError::ObjectBusy:return "object-busy";
 case KernelRuntimeError::ObjectNotOwned:return "object-not-owned";case KernelRuntimeError::WouldBlock:return "would-block";
 case KernelRuntimeError::Overflow:return "overflow";case KernelRuntimeError::InvalidState:return "invalid-state";
 case KernelRuntimeError::ProcessNotFound:return "process-not-found";case KernelRuntimeError::ThreadNotFound:return "thread-not-found";
 case KernelRuntimeError::ModuleNotFound:return "module-not-found";case KernelRuntimeError::ModuleParseFailure:return "module-parse-failure";
 case KernelRuntimeError::ImportResolutionFailure:return "import-resolution-failure";case KernelRuntimeError::ImportPatchFailure:return "import-patch-failure";
 case KernelRuntimeError::DependencyBusy:return "dependency-busy";case KernelRuntimeError::EntryInvokerMissing:return "entry-invoker-missing";
 case KernelRuntimeError::GuestExecutionFault:return "guest-execution-fault";
 case KernelRuntimeError::InstructionBudgetExceeded:return "instruction-budget-exceeded";
 }return "unknown";
}

// Mapped block allocator.
KernelMemoryManager::KernelMemoryManager(PhysicalMemory& p,VirtualMemory& v,std::uint32_t pb,std::uint64_t ps,std::uint32_t vb,std::uint64_t vs)
 :physical_(p),virtual_memory_(v),physical_allocator_(pb,ps),virtual_allocator_(vb,vs){}
KernelMemoryResult KernelMemoryManager::allocate(std::size_t size,PagePermissions perms,PhysicalMemoryKind kind,std::string name){
 if(!size||!perms.valid())return km(KernelRuntimeError::InvalidArgument,"A non-zero size and valid permissions are required");
 std::uint32_t pa=0,va=0;bool pr=false,vr=false,region=false,mapped=false;std::size_t amount=0;
 try{
  const auto n=aligned_size(size);if(n>std::numeric_limits<std::uint32_t>::max()||n>std::numeric_limits<std::size_t>::max())return km(KernelRuntimeError::InvalidArgument,"Aligned size exceeds 32-bit guest limit");
  amount=static_cast<std::size_t>(n);pa=physical_allocator_.allocate(n,kArmv7SmallPageSize);pr=true;va=virtual_allocator_.allocate(n,kArmv7SmallPageSize);vr=true;
  physical_.add_region(pa,amount,kind,physical_perms(perms),name.empty()?"VITA BRU kernel block":std::move(name));region=true;
  virtual_memory_.map(va,pa,amount,perms,MappingSize::SmallPage4KiB);mapped=true;
  if(!next_handle_)throw std::overflow_error("Kernel memory handle space exhausted");
  KernelMemoryBlock b{next_handle_++,va,pa,static_cast<std::uint32_t>(amount),kind,perms};
  blocks_.emplace(b.handle,b);KernelMemoryResult r;r.block=b;return r;
 }catch(const std::bad_alloc&){
  try{if(mapped)virtual_memory_.unmap(va,amount);}catch(...){}try{if(region)physical_.remove_region(pa);}catch(...){}
  try{if(vr)virtual_allocator_.release(va);}catch(...){}try{if(pr)physical_allocator_.release(pa);}catch(...){}
  return km(KernelRuntimeError::OutOfMemory,"Physical or virtual arena is exhausted");
 }catch(const std::exception& e){
  try{if(mapped)virtual_memory_.unmap(va,amount);}catch(...){}try{if(region)physical_.remove_region(pa);}catch(...){}
  try{if(vr)virtual_allocator_.release(va);}catch(...){}try{if(pr)physical_allocator_.release(pa);}catch(...){}
  return km(KernelRuntimeError::MappingFailure,e.what());
 }
}
KernelRuntimeResult KernelMemoryManager::release(std::uint32_t h){
 auto it=blocks_.find(h);if(it==blocks_.end())return kr(KernelRuntimeError::InvalidHandle,"Unknown memory block handle");
 const auto b=it->second;
 try{
  virtual_memory_.unmap(b.virtual_base,b.size);
  try{physical_.remove_region(b.physical_base);}catch(...){
   try{virtual_memory_.map(b.virtual_base,b.physical_base,b.size,b.permissions,MappingSize::SmallPage4KiB);}catch(...){}
   throw;
  }
  virtual_allocator_.release(b.virtual_base);physical_allocator_.release(b.physical_base);blocks_.erase(it);return {};
 }catch(const std::exception& e){return kr(KernelRuntimeError::MappingFailure,e.what());}
}
std::optional<KernelMemoryBlock> KernelMemoryManager::find(std::uint32_t h)const{
 auto it=blocks_.find(h);return it==blocks_.end()?std::nullopt:std::optional<KernelMemoryBlock>{it->second};
}

// Process bookkeeping. This first runtime uses one shared VM, not isolated address spaces.
KernelProcessResult KernelProcessTable::create(std::string name,std::uint32_t module){
 if(name.empty())return {KernelRuntimeError::InvalidArgument,"Process name is empty",0};
 if(!next_id_)return {KernelRuntimeError::Overflow,"Process ID space exhausted",0};
 try{auto id=next_id_++;processes_.emplace(id,KernelProcessInfo{id,std::move(name),module,KernelProcessState::Created,0});return {KernelRuntimeError::None,{},id};}
 catch(const std::bad_alloc&){return {KernelRuntimeError::OutOfMemory,"Process record allocation failed",0};}
}
KernelRuntimeResult KernelProcessTable::mark_running(std::uint32_t id){
 auto i=processes_.find(id);if(i==processes_.end())return kr(KernelRuntimeError::ProcessNotFound,"Unknown process");
 if(i->second.state!=KernelProcessState::Created)return kr(KernelRuntimeError::InvalidState,"Process is not in Created state");
 i->second.state=KernelProcessState::Running;return {};
}
KernelRuntimeResult KernelProcessTable::exit(std::uint32_t id,std::int32_t code){
 auto i=processes_.find(id);if(i==processes_.end())return kr(KernelRuntimeError::ProcessNotFound,"Unknown process");
 if(i->second.state==KernelProcessState::Exited||i->second.state==KernelProcessState::Faulted)return kr(KernelRuntimeError::InvalidState,"Process already stopped");
 i->second.state=KernelProcessState::Exited;i->second.exit_code=code;return {};
}
KernelRuntimeResult KernelProcessTable::fault(std::uint32_t id){
 auto i=processes_.find(id);if(i==processes_.end())return kr(KernelRuntimeError::ProcessNotFound,"Unknown process");
 i->second.state=KernelProcessState::Faulted;return {};
}
KernelRuntimeResult KernelProcessTable::configure_application(std::uint32_t id,std::string title,std::string title_id,std::string executable,std::uint32_t entry){
 auto p=processes_.find(id);if(p==processes_.end())return kr(KernelRuntimeError::ProcessNotFound,"Unknown process");
 if(p->second.state!=KernelProcessState::Created)return kr(KernelRuntimeError::InvalidState,"Application identity must be attached before start");
 if(title.empty()||title_id.empty()||executable.empty()||!entry)return kr(KernelRuntimeError::InvalidArgument,"Application identity, executable path and entry are required");
 p->second.title=std::move(title);p->second.title_id=std::move(title_id);p->second.executable_path=std::move(executable);
 p->second.entry_point=entry;p->second.address_space_isolated=false;return {};
}
KernelRuntimeResult KernelProcessTable::set_main_thread(std::uint32_t id,std::uint32_t tid){
 auto p=processes_.find(id);if(p==processes_.end())return kr(KernelRuntimeError::ProcessNotFound,"Unknown process");
 if(p->second.state!=KernelProcessState::Created||!tid)return kr(KernelRuntimeError::InvalidState,"Main thread can only be assigned before process start");
 p->second.main_thread_id=tid;return {};
}
KernelRuntimeResult KernelProcessTable::destroy(std::uint32_t id){
 auto p=processes_.find(id);if(p==processes_.end())return kr(KernelRuntimeError::ProcessNotFound,"Unknown process");
 if(p->second.state==KernelProcessState::Running)return kr(KernelRuntimeError::ObjectBusy,"Cannot discard a running process record");
 processes_.erase(p);return {};
}
std::optional<KernelProcessInfo> KernelProcessTable::find(std::uint32_t id)const{
 auto i=processes_.find(id);return i==processes_.end()?std::nullopt:std::optional<KernelProcessInfo>{i->second};
}

// Cooperative ARM thread manager. One host CPU context is retained per guest thread.
KernelThreadManager::KernelThreadManager(VirtualMemory& m,const SceHleRegistry& h):memory_(m),hle_registry_(h){}
KernelThreadResult KernelThreadManager::create(std::uint32_t pid,std::string name,std::uint32_t entry,std::uint32_t stack,std::uint32_t stack_size,std::uint8_t priority){
 const std::uint64_t stack_end=static_cast<std::uint64_t>(stack)+stack_size;
 const bool thumb_entry=(entry&1U)!=0U;
 const std::uint32_t start=entry&~1U;
 const std::uint64_t entry_width=thumb_entry?2U:4U;
 if(!pid||name.empty()||stack_size<0x100U||(stack&7U)||
    stack_end>std::numeric_limits<std::uint32_t>::max()||
    (!thumb_entry&&(start&3U)!=0U))
  return {KernelRuntimeError::InvalidArgument,"Invalid thread name, entry alignment or stack range",0};
 const std::uint32_t stack_top=static_cast<std::uint32_t>(stack_end&~std::uint64_t{7U});
 if(stack_top<=stack)
  return {KernelRuntimeError::InvalidArgument,"Thread stack is too small after ABI alignment",0};
 if(!guest_range_accessible(memory_,start,entry_width,MemoryAccess::Execute))
  return {KernelRuntimeError::PermissionFailure,"Thread entry instruction is not fully user-executable",0};
 if(!guest_range_accessible(memory_,stack,stack_size,MemoryAccess::Write))
  return {KernelRuntimeError::PermissionFailure,"Complete thread stack range is not user-writable",0};
 if(!next_id_)return {KernelRuntimeError::Overflow,"Thread ID space exhausted",0};
 try{
  auto cpu=std::make_unique<Armv7Cpu>(memory_);cpu->reset(start,thumb_entry);
  cpu->set_fpexc_enabled(true);
  cpu->set_cpsr_value((cpu->cpsr_value()&~cpsr::ModeMask)|mode_bits(CpuMode::User));
  cpu->set_register(13U,stack_top);cpu->set_register(14U,0U);
  const auto id=next_id_++;ThreadRecord r;r.info={id,pid,std::move(name),priority,KernelThreadState::Ready,entry,stack,stack_size,0,CpuException::None};r.cpu=std::move(cpu);
  threads_.emplace(id,std::move(r));return {KernelRuntimeError::None,{},id};
 }catch(const std::bad_alloc&){return {KernelRuntimeError::OutOfMemory,"Thread context allocation failed",0};}
 catch(const std::exception& e){return {KernelRuntimeError::InvalidArgument,e.what(),0};}
}
KernelRuntimeResult KernelThreadManager::suspend(std::uint32_t id){
 auto i=threads_.find(id);if(i==threads_.end())return kr(KernelRuntimeError::ThreadNotFound,"Unknown thread");
 if(i->second.info.state!=KernelThreadState::Ready)return kr(KernelRuntimeError::InvalidState,"Only Ready threads can be suspended");
 i->second.info.state=KernelThreadState::Suspended;return {};
}
KernelRuntimeResult KernelThreadManager::resume(std::uint32_t id){
 auto i=threads_.find(id);if(i==threads_.end())return kr(KernelRuntimeError::ThreadNotFound,"Unknown thread");
 if(i->second.info.state!=KernelThreadState::Suspended)return kr(KernelRuntimeError::InvalidState,"Thread is not Suspended");
 i->second.info.state=KernelThreadState::Ready;return {};
}
KernelRuntimeResult KernelThreadManager::terminate(std::uint32_t id){
 auto i=threads_.find(id);if(i==threads_.end())return kr(KernelRuntimeError::ThreadNotFound,"Unknown thread");
 if(i->second.info.state==KernelThreadState::Terminated)return kr(KernelRuntimeError::InvalidState,"Thread already terminated");
 i->second.info.state=KernelThreadState::Terminated;i->second.cpu->set_halted(true);return {};
}
KernelThreadStepResult KernelThreadManager::step(std::uint32_t id){
 auto i=threads_.find(id);if(i==threads_.end())return {KernelRuntimeError::ThreadNotFound,"Unknown thread",{},false};
 auto& t=i->second;if(t.info.state!=KernelThreadState::Ready&&t.info.state!=KernelThreadState::Running)
  return {KernelRuntimeError::InvalidState,"Thread is not runnable",{},false};
 t.info.state=KernelThreadState::Running;const auto cpu_step=t.cpu->step();t.info.instruction_count=t.cpu->instruction_count();t.info.last_exception=cpu_step.exception;
 bool dispatched=false;
 if(cpu_step.status==StepStatus::ExceptionTaken&&cpu_step.exception==CpuException::SupervisorCall){
  const auto h=hle_registry_.dispatch(*t.cpu,memory_,cpu_step,t.info.id,t.info.process_id);dispatched=h.handled&&t.cpu->mode()!=CpuMode::Supervisor;
  if(!dispatched){t.info.state=KernelThreadState::Faulted;return {KernelRuntimeError::GuestExecutionFault,h.message.empty()?"Unhandled SVC trap":h.message,cpu_step,false};}
 }else if(cpu_step.status==StepStatus::ExceptionTaken){
  t.info.state=KernelThreadState::Faulted;return {KernelRuntimeError::GuestExecutionFault,cpu_step.detail.empty()?exception_name(cpu_step.exception):cpu_step.detail,cpu_step,false};
 }
 t.info.state=KernelThreadState::Ready;return {KernelRuntimeError::None,{},cpu_step,dispatched};
}
KernelSchedulerResult KernelThreadManager::run_round_robin(std::size_t budget){
 KernelSchedulerResult out;if(!budget){out.error=KernelRuntimeError::InvalidArgument;out.message="Instruction budget is zero";return out;}
 while(out.instructions_executed<budget){
  std::vector<std::uint32_t> ready;try{for(const auto& [id,t]:threads_)if(t.info.state==KernelThreadState::Ready)ready.push_back(id);}
  catch(const std::bad_alloc&){out.error=KernelRuntimeError::OutOfMemory;out.message="Run queue allocation failed";return out;}
  if(ready.empty())break;
  std::sort(ready.begin(),ready.end(),[&](auto a,auto b){const auto& x=threads_.at(a).info;const auto& y=threads_.at(b).info;return x.priority==y.priority?a<b:x.priority<y.priority;});
  const std::uint8_t highest_priority=threads_.at(ready.front()).info.priority;
  ready.erase(std::remove_if(ready.begin(),ready.end(),[&](std::uint32_t id){
   return threads_.at(id).info.priority!=highest_priority;
  }),ready.end());
  const auto index=next_schedule_index_%ready.size();next_schedule_index_=(index+1U)%ready.size();
  const auto step_result=step(ready[index]);if(step_result.error==KernelRuntimeError::GuestExecutionFault){++out.threads_faulted;++out.instructions_executed;}
  else if(step_result.error==KernelRuntimeError::None)++out.instructions_executed;
  else{out.error=step_result.error;out.message=step_result.message;return out;}
 }
 return out;
}
std::optional<KernelThreadInfo> KernelThreadManager::find(std::uint32_t id)const{
 auto i=threads_.find(id);return i==threads_.end()?std::nullopt:std::optional<KernelThreadInfo>{i->second.info};
}
std::optional<std::uint32_t> KernelThreadManager::guest_register(std::uint32_t id,unsigned index)const{
 auto i=threads_.find(id);if(i==threads_.end()||index>15U)return std::nullopt;
 return i->second.cpu->register_value(index);
}
std::optional<std::uint32_t> KernelThreadManager::guest_pc(std::uint32_t id)const{
 auto i=threads_.find(id);return i==threads_.end()?std::nullopt:std::optional<std::uint32_t>{i->second.cpu->pc()};
}

KernelRuntimeResult KernelThreadManager::set_guest_register(std::uint32_t id,unsigned index,std::uint32_t value){
 auto t=threads_.find(id);if(t==threads_.end())return kr(KernelRuntimeError::ThreadNotFound,"Unknown thread");
 if(t->second.info.state==KernelThreadState::Running)return kr(KernelRuntimeError::InvalidState,"Cannot edit a running CPU context");
 if(index>14U)return kr(KernelRuntimeError::InvalidArgument,"Only R0-R14 can be set");
 try{t->second.cpu->set_register(index,value);return {};}catch(const std::exception&e){return kr(KernelRuntimeError::InvalidArgument,e.what());}
}
KernelGuestRunResult KernelThreadManager::run_until_return(std::uint32_t id,std::uint32_t sentinel,std::size_t budget){
 KernelGuestRunResult out;
 if(!sentinel||!budget){out.error=KernelRuntimeError::InvalidArgument;out.message="Return sentinel and instruction budget are required";return out;}
 auto t=threads_.find(id);if(t==threads_.end()){out.error=KernelRuntimeError::ThreadNotFound;out.message="Unknown thread";return out;}
 if(t->second.info.state!=KernelThreadState::Ready){out.error=KernelRuntimeError::InvalidState;out.message="Thread must be Ready";return out;}
 for(std::size_t i=0;i<budget;++i){
  if(t->second.cpu->pc()==sentinel){t->second.info.state=KernelThreadState::Terminated;t->second.cpu->set_halted(true);out.returned=true;out.return_value=t->second.cpu->register_value(0U);out.instructions_executed=i;return out;}
  const auto step_result=step(id);
  if(step_result.error!=KernelRuntimeError::None){out.error=step_result.error;out.message=step_result.message;out.instructions_executed=i+1U;return out;}
 }
 out.error=KernelRuntimeError::InstructionBudgetExceeded;out.message="Guest thread did not return within the instruction budget";out.instructions_executed=budget;return out;
}
KernelGuestRunResult KernelThreadManager::invoke_guest_entry(std::uint32_t tid,std::uint32_t entry,bool thumb,std::uint32_t arg0,std::uint32_t arg1,std::size_t budget){
 KernelGuestRunResult out;
 if(!entry||!budget){out.error=KernelRuntimeError::InvalidArgument;out.message="Guest entry and instruction budget are required";return out;}
 auto thread=threads_.find(tid);if(thread==threads_.end()){out.error=KernelRuntimeError::ThreadNotFound;out.message="Unknown invoking thread";return out;}
 if(thread->second.info.state!=KernelThreadState::Ready){out.error=KernelRuntimeError::InvalidState;out.message="Invoking thread must be Ready";return out;}
 const auto& info=thread->second.info;const std::uint64_t stack_end=static_cast<std::uint64_t>(info.stack_base)+info.stack_size;
 if(stack_end>std::numeric_limits<std::uint32_t>::max()){out.error=KernelRuntimeError::InvalidArgument;out.message="Guest invocation stack overflows";return out;}
 const auto sp=static_cast<std::uint32_t>(stack_end&~std::uint64_t{7U});
 constexpr std::uint32_t sentinel=0xFFFFF000U;const auto address=entry&~1U;
 if((!thumb&&(address&3U))||!guest_range_accessible(memory_,address,thumb?2U:4U,MemoryAccess::Execute)||
    !guest_range_accessible(memory_,info.stack_base,info.stack_size,MemoryAccess::Write)){
  out.error=KernelRuntimeError::PermissionFailure;out.message="Entry is not executable or invocation stack is not User-writable";return out;
 }
 try{
  Armv7Cpu cpu(memory_);cpu.reset(address,thumb);cpu.set_fpexc_enabled(true);
  cpu.set_cpsr_value((cpu.cpsr_value()&~cpsr::ModeMask)|mode_bits(CpuMode::User));
  cpu.set_register(0U,arg0);cpu.set_register(1U,arg1);cpu.set_register(13U,sp);cpu.set_register(14U,sentinel);
  for(std::size_t i=0;i<budget;++i){
   if(cpu.pc()==sentinel){out.returned=true;out.return_value=cpu.register_value(0U);out.instructions_executed=i;return out;}
   const auto step_result=cpu.step();
   if(step_result.status==StepStatus::ExceptionTaken&&step_result.exception==CpuException::SupervisorCall){
    const auto dispatched=hle_registry_.dispatch(cpu,memory_,step_result,tid,info.process_id);
    if(!dispatched){out.error=KernelRuntimeError::GuestExecutionFault;out.message=dispatched.message.empty()?"Guest entry SVC is not handled":dispatched.message;out.instructions_executed=i+1U;return out;}
   }else if(step_result.status==StepStatus::ExceptionTaken){
    out.error=KernelRuntimeError::GuestExecutionFault;out.message=step_result.detail.empty()?exception_name(step_result.exception):step_result.detail;out.instructions_executed=i+1U;return out;
   }
  }
  out.error=KernelRuntimeError::InstructionBudgetExceeded;out.message="Guest module entry did not return within budget";out.instructions_executed=budget;return out;
 }catch(const std::bad_alloc&){out.error=KernelRuntimeError::OutOfMemory;out.message="Guest execution CPU context allocation failed";return out;}
 catch(const std::exception&e){out.error=KernelRuntimeError::GuestExecutionFault;out.message=e.what();return out;}
}
KernelRuntimeResult KernelThreadManager::destroy(std::uint32_t id){
 auto t=threads_.find(id);if(t==threads_.end())return kr(KernelRuntimeError::ThreadNotFound,"Unknown thread");
 if(t->second.info.state==KernelThreadState::Running)return kr(KernelRuntimeError::ObjectBusy,"Cannot destroy a Running thread");
 threads_.erase(t);if(threads_.empty())next_schedule_index_=0U;else next_schedule_index_%=threads_.size();return {};
}

// Immediate, non-blocking mutex/semaphore/event-flag operations.
std::uint32_t KernelSyncManager::create(Object object) {
    if (!next_id_) throw std::overflow_error("Sync object IDs exhausted");
    const std::uint32_t id = next_id_++;
    objects_.emplace(id, object);
    return id;
}

KernelSyncResult KernelSyncManager::create_mutex() {
    try {
        return {KernelSyncStatus::Acquired, create(Object{Kind::Mutex}), 0U};
    } catch (...) {
        return {KernelSyncStatus::Overflow, 0U, 0U};
    }
}

KernelSyncResult KernelSyncManager::try_lock_mutex(std::uint32_t handle, std::uint32_t thread_id) {
    auto object = objects_.find(handle);
    if (object == objects_.end() || object->second.kind != Kind::Mutex || thread_id == 0U) {
        return {KernelSyncStatus::InvalidHandle, handle, 0U};
    }
    if (object->second.owner != 0U) {
        return {KernelSyncStatus::WouldBlock, handle, 0U};
    }
    object->second.owner = thread_id;
    return {KernelSyncStatus::Acquired, handle, 0U};
}

KernelSyncResult KernelSyncManager::unlock_mutex(std::uint32_t handle, std::uint32_t thread_id) {
    auto object = objects_.find(handle);
    if (object == objects_.end() || object->second.kind != Kind::Mutex) {
        return {KernelSyncStatus::InvalidHandle, handle, 0U};
    }
    if (thread_id == 0U || object->second.owner != thread_id) {
        return {KernelSyncStatus::NotOwner, handle, 0U};
    }
    object->second.owner = 0U;
    return {KernelSyncStatus::Released, handle, 0U};
}

KernelSyncResult KernelSyncManager::create_semaphore(std::uint32_t initial, std::uint32_t maximum) {
    if (maximum == 0U || initial > maximum) {
        return {KernelSyncStatus::InvalidArgument, 0U, 0U};
    }
    try {
        Object object;
        object.kind = Kind::Semaphore;
        object.count = initial;
        object.maximum = maximum;
        return {KernelSyncStatus::Signaled, create(object), 0U};
    } catch (...) {
        return {KernelSyncStatus::Overflow, 0U, 0U};
    }
}

KernelSyncResult KernelSyncManager::try_wait_semaphore(std::uint32_t handle, std::uint32_t count) {
    auto object = objects_.find(handle);
    if (object == objects_.end() || object->second.kind != Kind::Semaphore || count == 0U) {
        return {KernelSyncStatus::InvalidHandle, handle, 0U};
    }
    if (object->second.count < count) {
        return {KernelSyncStatus::WouldBlock, handle, 0U};
    }
    object->second.count -= count;
    return {KernelSyncStatus::Acquired, handle, 0U};
}

KernelSyncResult KernelSyncManager::signal_semaphore(std::uint32_t handle, std::uint32_t count) {
    auto object = objects_.find(handle);
    if (object == objects_.end() || object->second.kind != Kind::Semaphore || count == 0U) {
        return {KernelSyncStatus::InvalidHandle, handle, 0U};
    }
    if (count > object->second.maximum - object->second.count) {
        return {KernelSyncStatus::Overflow, handle, 0U};
    }
    object->second.count += count;
    return {KernelSyncStatus::Signaled, handle, 0U};
}

KernelSyncResult KernelSyncManager::create_event_flag(std::uint32_t bits) {
    try {
        Object object;
        object.kind = Kind::EventFlag;
        object.bits = bits;
        return {KernelSyncStatus::Signaled, create(object), bits};
    } catch (...) {
        return {KernelSyncStatus::Overflow, 0U, 0U};
    }
}

KernelSyncResult KernelSyncManager::set_event_flag(std::uint32_t handle, std::uint32_t bits) {
    auto object = objects_.find(handle);
    if (object == objects_.end() || object->second.kind != Kind::EventFlag || bits == 0U) {
        return {KernelSyncStatus::InvalidHandle, handle, 0U};
    }
    object->second.bits |= bits;
    return {KernelSyncStatus::Signaled, handle, object->second.bits};
}

KernelSyncResult KernelSyncManager::clear_event_flag(std::uint32_t handle, std::uint32_t mask) {
    auto object = objects_.find(handle);
    if (object == objects_.end() || object->second.kind != Kind::EventFlag) {
        return {KernelSyncStatus::InvalidHandle, handle, 0U};
    }
    object->second.bits &= ~mask;
    return {KernelSyncStatus::Released, handle, object->second.bits};
}

KernelSyncResult KernelSyncManager::try_wait_event_flag(
    std::uint32_t handle, std::uint32_t mask, bool wait_all, bool clear) {
    auto object = objects_.find(handle);
    if (object == objects_.end() || object->second.kind != Kind::EventFlag || mask == 0U) {
        return {KernelSyncStatus::InvalidHandle, handle, 0U};
    }
    const std::uint32_t matched = object->second.bits & mask;
    const bool satisfied = wait_all ? matched == mask : matched != 0U;
    if (!satisfied) {
        return {KernelSyncStatus::WouldBlock, handle, object->second.bits};
    }
    if (clear) object->second.bits &= ~matched;
    return {KernelSyncStatus::Satisfied, handle, matched};
}

KernelRuntimeResult KernelSyncManager::destroy(std::uint32_t handle) {
    auto object = objects_.find(handle);
    if (object == objects_.end()) {
        return kr(KernelRuntimeError::InvalidHandle, "Unknown sync object");
    }
    if (object->second.kind == Kind::Mutex && object->second.owner != 0U) {
        return kr(KernelRuntimeError::ObjectBusy, "Mutex is still owned");
    }
    objects_.erase(object);
    return {};
}

// Module metadata -> provider linking -> imports. A module start/stop callback must
// execute guest code; this manager never calls a host function pretending to be a guest entry.
SceModuleManager::SceModuleManager(PhysicalMemory& p,VirtualMemory& m,const SceHleRegistry& h):physical_(p),memory_(m),hle_registry_(h){}
std::optional<std::pair<std::uint32_t, bool>> SceModuleManager::resolve_entry(
    std::uint32_t encoded, std::span<const LoadedSegmentInfo> segments) {
    if (encoded == 0U) return std::nullopt;

    const auto segment_index = static_cast<std::uint8_t>(encoded >> 30U);
    const std::uint32_t offset = encoded & 0x3FFFFFFFU;
    const auto segment = std::find_if(
        segments.begin(), segments.end(),
        [segment_index](const LoadedSegmentInfo& candidate) {
            return candidate.segment_index == segment_index;
        });
    if (segment == segments.end() || offset >= segment->memory_size) return std::nullopt;

    const std::uint64_t address =
        static_cast<std::uint64_t>(segment->segment_virtual_address) + offset;
    if (address >= kEnd32) return std::nullopt;

    const auto guest_address = static_cast<std::uint32_t>(address);
    return std::pair<std::uint32_t, bool>{
        guest_address & ~1U, (guest_address & 1U) != 0U
    };
}
KernelModuleResult SceModuleManager::load(std::string name,std::span<const std::uint8_t> file,ExecutableLoaderConfig config){
 if(name.empty()||file.empty())return {KernelRuntimeError::InvalidArgument,"Module name or file is empty",0};
 if(!next_id_)return {KernelRuntimeError::Overflow,"Module ID space exhausted",0};
 try{
  auto loader=std::make_unique<VitaExecutableLoader>(physical_,memory_,config);const auto lr=loader->load(file);
  if(!lr)return {KernelRuntimeError::ModuleParseFailure,lr.message,0};
  if(!loader->module_info_address()){loader->unload();return {KernelRuntimeError::ModuleParseFailure,"Image has no SCE module_info",0};}
  const auto parsed=SceModuleLinker::parse(memory_,loader->module_info_address(),loader->segments());
  if(!parsed){loader->unload();return {KernelRuntimeError::ModuleParseFailure,parsed.message,0};}
  std::vector<SceModuleImage> providers;std::vector<std::uint32_t> provider_ids;providers.reserve(modules_.size());provider_ids.reserve(modules_.size());
  for(const auto& [id,m]:modules_){providers.push_back(m.image);provider_ids.push_back(id);}
  const auto plan=SceModuleLinker::resolve_imports(parsed.image,providers);
  if(plan.error!=ModuleLinkError::None){loader->unload();return {KernelRuntimeError::ImportResolutionFailure,plan.message,0};}
  const auto patch=SceImportPatcher::apply(memory_,plan,{},&hle_registry_);
  if(!patch){loader->unload();return {KernelRuntimeError::ImportPatchFailure,patch.message,0};}
  std::vector<std::uint32_t> deps;
  for(const auto& b:plan.resolved)for(std::size_t p=0;p<providers.size();++p){
   bool match=false;for(const auto& lib:providers[p].exports){
    if(lib.library_nid!=b.library_nid||lib.name!=b.library_name||lib.version<b.library_version)continue;
    const auto& symbols=b.kind==ImportedSymbolKind::Function?lib.functions:lib.variables;
    for(const auto& s:symbols)if(s.nid==b.symbol_nid&&s.address==b.target_address){match=true;break;}
    if(match)break;
   }
   if(match)deps.push_back(provider_ids[p]);
  }
  std::sort(deps.begin(),deps.end());deps.erase(std::unique(deps.begin(),deps.end()),deps.end());
  const auto start=resolve_entry(parsed.image.info.module_start,loader->segments());
  const auto stop=resolve_entry(parsed.image.info.module_stop,loader->segments());
  const auto validate_module_entry=[&](std::uint32_t encoded,
                                       const std::optional<std::pair<std::uint32_t,bool>>& entry,
                                       const char* label)->std::string{
   if(encoded==0U)return {};
   if(!entry)return std::string(label)+" does not resolve to a loaded PT_LOAD segment";
   const auto [address,thumb]=*entry;
   if(!thumb&&(address&3U)!=0U)return std::string(label)+" is not ARM word-aligned";
   const std::uint64_t width=thumb?2U:4U;
   if(!guest_range_accessible(memory_,address,width,MemoryAccess::Execute))
    return std::string(label)+" is not fully user-executable";
   return {};
  };
  const std::string start_error=validate_module_entry(parsed.image.info.module_start,start,"module_start");
  if(!start_error.empty()){
   loader->unload();
   return {KernelRuntimeError::ModuleParseFailure,start_error,0};
  }
  const std::string stop_error=validate_module_entry(parsed.image.info.module_stop,stop,"module_stop");
  if(!stop_error.empty()){
   loader->unload();
   return {KernelRuntimeError::ModuleParseFailure,stop_error,0};
  }
  const auto id=next_id_++;KernelModuleInfo info;
  info.id=id;info.name=std::move(name);info.state=KernelModuleState::Loaded;
  info.module_start=start?start->first:0;info.module_stop=stop?stop->first:0;
  info.thumb_start=start?start->second:false;info.thumb_stop=stop?stop->second:false;info.dependencies=std::move(deps);
  ModuleRecord record;record.info=info;record.image=parsed.image;record.loader=std::move(loader);modules_.emplace(id,std::move(record));
  return {KernelRuntimeError::None,{},id};
 }catch(const std::bad_alloc&){return {KernelRuntimeError::OutOfMemory,"Host memory allocation failed loading module",0};}
 catch(const std::exception& e){return {KernelRuntimeError::ModuleParseFailure,e.what(),0};}
}
KernelRuntimeResult SceModuleManager::start(std::uint32_t id,const ModuleEntryInvoker& invoke){
 auto i=modules_.find(id);if(i==modules_.end())return kr(KernelRuntimeError::ModuleNotFound,"Unknown module");
 if(i->second.info.state!=KernelModuleState::Loaded&&i->second.info.state!=KernelModuleState::Stopped)return kr(KernelRuntimeError::InvalidState,"Module is not startable");
 if(i->second.info.module_start){
  if(!invoke)return kr(KernelRuntimeError::EntryInvokerMissing,"Guest module-start invoker is required");
  try{
   if(!invoke(i->second.info.module_start,i->second.info.thumb_start)){
    i->second.info.state=KernelModuleState::Failed;
    return kr(KernelRuntimeError::GuestExecutionFault,"module_start guest invocation failed");
   }
  }catch(const std::exception& e){
   i->second.info.state=KernelModuleState::Failed;
   return kr(KernelRuntimeError::GuestExecutionFault,std::string("module_start invoker threw: ")+e.what());
  }catch(...){
   i->second.info.state=KernelModuleState::Failed;
   return kr(KernelRuntimeError::GuestExecutionFault,"module_start invoker threw an unknown exception");
  }
 }
 i->second.info.state=KernelModuleState::Started;return {};
}
KernelRuntimeResult SceModuleManager::stop(std::uint32_t id,const ModuleEntryInvoker& invoke){
 auto i=modules_.find(id);if(i==modules_.end())return kr(KernelRuntimeError::ModuleNotFound,"Unknown module");
 if(i->second.info.state!=KernelModuleState::Started)return kr(KernelRuntimeError::InvalidState,"Module is not Started");
 if(i->second.info.module_stop){
  if(!invoke)return kr(KernelRuntimeError::EntryInvokerMissing,"Guest module-stop invoker is required");
  try{
   if(!invoke(i->second.info.module_stop,i->second.info.thumb_stop))
    return kr(KernelRuntimeError::GuestExecutionFault,"module_stop guest invocation failed");
  }catch(const std::exception& e){
   return kr(KernelRuntimeError::GuestExecutionFault,std::string("module_stop invoker threw: ")+e.what());
  }catch(...){
   return kr(KernelRuntimeError::GuestExecutionFault,"module_stop invoker threw an unknown exception");
  }
 }
 i->second.info.state=KernelModuleState::Stopped;return {};
}
KernelRuntimeResult SceModuleManager::unload(std::uint32_t id){
 auto i=modules_.find(id);if(i==modules_.end())return kr(KernelRuntimeError::ModuleNotFound,"Unknown module");
 if(i->second.info.state==KernelModuleState::Started)return kr(KernelRuntimeError::InvalidState,"Stop module before unloading");
 for(const auto& [other,m]:modules_)if(other!=id&&std::find(m.info.dependencies.begin(),m.info.dependencies.end(),id)!=m.info.dependencies.end())
  return kr(KernelRuntimeError::DependencyBusy,"Another loaded module still depends on this provider");
 i->second.loader->unload();modules_.erase(i);return {};
}
std::optional<KernelModuleInfo> SceModuleManager::find(std::uint32_t id)const{
 auto i=modules_.find(id);return i==modules_.end()?std::nullopt:std::optional<KernelModuleInfo>{i->second.info};
}
const SceModuleImage* SceModuleManager::loaded_image(std::uint32_t id)const noexcept{
 auto i=modules_.find(id);return i==modules_.end()?nullptr:&i->second.image;
}
} // namespace vitabru::armv7
