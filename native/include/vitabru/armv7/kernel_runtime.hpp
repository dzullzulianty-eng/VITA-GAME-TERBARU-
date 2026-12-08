#pragma once
#include "vitabru/armv7/hle_registry.hpp"
#include "vitabru/armv7/import_patcher.hpp"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
namespace vitabru::armv7 {
enum class KernelRuntimeError : std::uint8_t {
 None, InvalidArgument, InvalidHandle, OutOfMemory, AddressSpaceExhausted,
 MappingFailure, PermissionFailure, ObjectBusy, ObjectNotOwned, WouldBlock,
 Overflow, InvalidState, ProcessNotFound, ThreadNotFound, ModuleNotFound,
 ModuleParseFailure, ImportResolutionFailure, ImportPatchFailure, DependencyBusy,
 EntryInvokerMissing, GuestExecutionFault, InstructionBudgetExceeded
};
struct KernelRuntimeResult { KernelRuntimeError error{KernelRuntimeError::None}; std::string message{}; [[nodiscard]] explicit operator bool() const noexcept { return error==KernelRuntimeError::None; } };
struct KernelMemoryBlock {
 std::uint32_t handle{},virtual_base{},physical_base{},size{};
 PhysicalMemoryKind kind{PhysicalMemoryKind::MainRam}; PagePermissions permissions{};
};
struct KernelMemoryResult { KernelRuntimeError error{KernelRuntimeError::None}; std::string message{}; KernelMemoryBlock block{}; [[nodiscard]] explicit operator bool() const noexcept { return error==KernelRuntimeError::None; } };
// Caller supplies physical and virtual arenas; addresses are never guessed.
class KernelMemoryManager final {
public:
 KernelMemoryManager(PhysicalMemory&,VirtualMemory&,std::uint32_t physical_base,std::uint64_t physical_size,std::uint32_t virtual_base,std::uint64_t virtual_size);
 [[nodiscard]] KernelMemoryResult allocate(std::size_t,PagePermissions,PhysicalMemoryKind=PhysicalMemoryKind::MainRam,std::string name={});
 [[nodiscard]] KernelRuntimeResult release(std::uint32_t handle);
 [[nodiscard]] std::optional<KernelMemoryBlock> find(std::uint32_t handle) const;
 [[nodiscard]] std::size_t allocation_count()const noexcept{return blocks_.size();}
 [[nodiscard]] std::uint64_t free_physical_bytes()const noexcept{return physical_allocator_.free_bytes();}
 [[nodiscard]] std::uint64_t free_virtual_bytes()const noexcept{return virtual_allocator_.free_bytes();}
private:
 PhysicalMemory& physical_;VirtualMemory& virtual_memory_;
 VirtualAddressAllocator physical_allocator_,virtual_allocator_;
 std::map<std::uint32_t,KernelMemoryBlock> blocks_{};
 std::uint32_t next_handle_{1U};
};
enum class KernelProcessState : std::uint8_t { Created,Running,Exited,Faulted };
struct KernelProcessInfo {std::uint32_t id{};std::string name{};std::uint32_t main_module_id{};KernelProcessState state{KernelProcessState::Created};std::int32_t exit_code{};std::string title{},title_id{},executable_path{};std::uint32_t entry_point{},main_thread_id{};bool address_space_isolated{false};};
struct KernelProcessResult {KernelRuntimeError error{KernelRuntimeError::None};std::string message{};std::uint32_t process_id{};[[nodiscard]]explicit operator bool()const noexcept{return error==KernelRuntimeError::None;}};
class KernelProcessTable final {
public:
 [[nodiscard]] KernelProcessResult create(std::string,std::uint32_t main_module_id=0U);
 [[nodiscard]] KernelRuntimeResult mark_running(std::uint32_t);
 [[nodiscard]] KernelRuntimeResult exit(std::uint32_t,std::int32_t);
 [[nodiscard]] KernelRuntimeResult fault(std::uint32_t);
 [[nodiscard]] KernelRuntimeResult configure_application(std::uint32_t,std::string,std::string,std::string,std::uint32_t);
 [[nodiscard]] KernelRuntimeResult set_main_thread(std::uint32_t,std::uint32_t);
 [[nodiscard]] KernelRuntimeResult destroy(std::uint32_t);
 [[nodiscard]] std::optional<KernelProcessInfo> find(std::uint32_t)const;
 [[nodiscard]] std::size_t size()const noexcept{return processes_.size();}
private:std::map<std::uint32_t,KernelProcessInfo> processes_{};std::uint32_t next_id_{1U};
};
enum class KernelThreadState : std::uint8_t { Ready,Running,Suspended,Terminated,Faulted };
struct KernelThreadInfo {
 std::uint32_t id{},process_id{};std::string name{};std::uint8_t priority{};
 KernelThreadState state{KernelThreadState::Ready};std::uint32_t entry_point{},stack_base{},stack_size{};
 std::uint64_t instruction_count{};CpuException last_exception{CpuException::None};
};
struct KernelThreadResult {KernelRuntimeError error{KernelRuntimeError::None};std::string message{};std::uint32_t thread_id{};[[nodiscard]]explicit operator bool()const noexcept{return error==KernelRuntimeError::None;}};
struct KernelThreadStepResult {KernelRuntimeError error{KernelRuntimeError::None};std::string message{};StepResult cpu_step{};bool hle_dispatched{false};};
struct KernelSchedulerResult {KernelRuntimeError error{KernelRuntimeError::None};std::string message{};std::size_t instructions_executed{},threads_faulted{};};
struct KernelGuestRunResult {KernelRuntimeError error{KernelRuntimeError::None};std::string message{};std::size_t instructions_executed{};std::uint32_t return_value{};bool returned{false};[[nodiscard]]explicit operator bool()const noexcept{return error==KernelRuntimeError::None&&returned;}};
class KernelThreadManager final {
public:
 KernelThreadManager(VirtualMemory&,const SceHleRegistry&);
 [[nodiscard]] KernelThreadResult create(std::uint32_t,std::string,std::uint32_t,std::uint32_t,std::uint32_t,std::uint8_t=128U);
 [[nodiscard]] KernelRuntimeResult suspend(std::uint32_t);[[nodiscard]]KernelRuntimeResult resume(std::uint32_t);[[nodiscard]]KernelRuntimeResult terminate(std::uint32_t);
 [[nodiscard]] KernelThreadStepResult step(std::uint32_t);
 [[nodiscard]] KernelRuntimeResult set_guest_register(std::uint32_t,unsigned,std::uint32_t);
 [[nodiscard]] KernelGuestRunResult run_until_return(std::uint32_t,std::uint32_t,std::size_t);
 [[nodiscard]] KernelGuestRunResult invoke_guest_entry(std::uint32_t,std::uint32_t,bool,std::uint32_t,std::uint32_t,std::size_t);
 [[nodiscard]] KernelRuntimeResult destroy(std::uint32_t);
 [[nodiscard]] KernelSchedulerResult run_round_robin(std::size_t instruction_budget);
 [[nodiscard]] std::optional<KernelThreadInfo> find(std::uint32_t)const;
 [[nodiscard]] std::optional<std::uint32_t> guest_register(std::uint32_t,unsigned)const;
 [[nodiscard]] std::optional<std::uint32_t> guest_pc(std::uint32_t)const;
 [[nodiscard]] std::size_t size()const noexcept{return threads_.size();}
private:
 struct ThreadRecord{KernelThreadInfo info{};std::unique_ptr<Armv7Cpu> cpu{};};
 VirtualMemory& memory_;const SceHleRegistry& hle_registry_;
 std::map<std::uint32_t,ThreadRecord> threads_{};std::uint32_t next_id_{1U};std::size_t next_schedule_index_{};
};
enum class KernelSyncStatus : std::uint8_t { Acquired,Released,Signaled,Satisfied,WouldBlock,InvalidHandle,InvalidArgument,NotOwner,Overflow };
struct KernelSyncResult {KernelSyncStatus status{KernelSyncStatus::InvalidArgument};std::uint32_t handle{},event_bits{};[[nodiscard]]bool succeeded()const noexcept{return status==KernelSyncStatus::Acquired||status==KernelSyncStatus::Released||status==KernelSyncStatus::Signaled||status==KernelSyncStatus::Satisfied;}};
// Non-blocking primitive state machines only; no waiter queues/timeouts yet.
class KernelSyncManager final {
public:
 [[nodiscard]] KernelSyncResult create_mutex();[[nodiscard]]KernelSyncResult try_lock_mutex(std::uint32_t,std::uint32_t);[[nodiscard]]KernelSyncResult unlock_mutex(std::uint32_t,std::uint32_t);
 [[nodiscard]] KernelSyncResult create_semaphore(std::uint32_t,std::uint32_t);[[nodiscard]]KernelSyncResult try_wait_semaphore(std::uint32_t,std::uint32_t=1U);[[nodiscard]]KernelSyncResult signal_semaphore(std::uint32_t,std::uint32_t=1U);
 [[nodiscard]] KernelSyncResult create_event_flag(std::uint32_t=0U);[[nodiscard]]KernelSyncResult set_event_flag(std::uint32_t,std::uint32_t);[[nodiscard]]KernelSyncResult clear_event_flag(std::uint32_t,std::uint32_t);
 [[nodiscard]] KernelSyncResult try_wait_event_flag(std::uint32_t,std::uint32_t,bool,bool=false);
 [[nodiscard]] KernelRuntimeResult destroy(std::uint32_t);
private:
 enum class Kind:std::uint8_t{Mutex,Semaphore,EventFlag};struct Object{Kind kind{Kind::Mutex};std::uint32_t owner{},count{},maximum{},bits{};};
 [[nodiscard]]std::uint32_t create(Object);std::map<std::uint32_t,Object> objects_{};std::uint32_t next_id_{1U};
};
enum class KernelModuleState : std::uint8_t { Loaded,Started,Stopped,Failed };
struct KernelModuleInfo {std::uint32_t id{};std::string name{};KernelModuleState state{KernelModuleState::Loaded};std::uint32_t module_start{},module_stop{};bool thumb_start{},thumb_stop{};std::vector<std::uint32_t> dependencies{};};
struct KernelModuleResult {KernelRuntimeError error{KernelRuntimeError::None};std::string message{};std::uint32_t module_id{};[[nodiscard]]explicit operator bool()const noexcept{return error==KernelRuntimeError::None;}};
using ModuleEntryInvoker=std::function<bool(std::uint32_t,bool)>;
// Coordinates loader, metadata, provider resolution and transactional imports.
// Entry execution is delegated until a guest-call trampoline is integrated.
class SceModuleManager final {
public:
 SceModuleManager(PhysicalMemory&,VirtualMemory&,const SceHleRegistry&);
 [[nodiscard]]KernelModuleResult load(std::string,std::span<const std::uint8_t>,ExecutableLoaderConfig);
 [[nodiscard]]KernelRuntimeResult start(std::uint32_t,const ModuleEntryInvoker&);
 [[nodiscard]]KernelRuntimeResult stop(std::uint32_t,const ModuleEntryInvoker&);
 [[nodiscard]]KernelRuntimeResult unload(std::uint32_t);
 [[nodiscard]]std::optional<KernelModuleInfo> find(std::uint32_t)const;
 // Borrowed pointer; valid until the module is unloaded.
 [[nodiscard]]const SceModuleImage* loaded_image(std::uint32_t)const noexcept;
 [[nodiscard]]std::size_t size()const noexcept{return modules_.size();}
private:
 struct ModuleRecord{KernelModuleInfo info{};SceModuleImage image{};std::unique_ptr<VitaExecutableLoader> loader{};};
 [[nodiscard]]static std::optional<std::pair<std::uint32_t,bool>> resolve_entry(std::uint32_t,std::span<const LoadedSegmentInfo>);
 PhysicalMemory& physical_;VirtualMemory& memory_;const SceHleRegistry& hle_registry_;
 std::map<std::uint32_t,ModuleRecord> modules_{};std::uint32_t next_id_{1U};
};
[[nodiscard]]const char* kernel_runtime_error_name(KernelRuntimeError)noexcept;
} // namespace vitabru::armv7
