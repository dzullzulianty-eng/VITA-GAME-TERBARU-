#pragma once
#include "vitabru/armv7/application.hpp"
#include "vitabru/armv7/kernel_runtime.hpp"
#include "vitabru/armv7/vita_archive.hpp"
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>
namespace vitabru::armv7 {

enum class BootStage : std::uint8_t {
 Idle, DiscoveringApplication, ValidatingMetadata, LoadingExecutable,
 CreatingProcess, PreparingAddressSpace, LoadingSystemModules,
 ResolvingDependencies, ApplyingRelocations, CreatingMainThread,
 InitializingModules, ExecutingGuestEntry, Running, Exiting, Exited, Faulted
};

enum class BootError : std::uint8_t {
 None, InvalidState, InvalidConfiguration, DiscoveryFailure, MetadataFailure,
 ExecutableReadFailure, LoaderFailure, UnsupportedEncryptedContent,
 ProcessCreationFailure, AddressSpacePreparationFailure, ModuleMetadataFailure,
 DependencyMissing, ImportPatchFailure, HleServiceInstallFailure, MainThreadCreationFailure,
 ModuleInitializationFailure, GuestExecutionFailure, InstructionBudgetExceeded,
 RollbackFailure
};

struct BootDiagnostic {
 BootStage stage{BootStage::Idle};
 BootError error{BootError::None};
 std::string message{};
 std::string application_id{};
 std::string executable_path{};
 std::string module_name{};
 std::string library_name{};
 std::uint32_t library_nid{};
 std::uint32_t symbol_nid{};
 std::uint32_t guest_address{};
 bool rollback_attempted{false};
 bool rollback_complete{true};
};

struct GameBootConfig {
 ApplicationDiscoveryConfig discovery{};
 ExecutableLoaderConfig loader{};
 std::uint32_t stack_physical_base{};
 std::uint64_t stack_physical_size{};
 std::uint32_t stack_virtual_base{};
 std::uint64_t stack_virtual_size{};
 std::uint32_t main_stack_size{0x10000U};
 std::uint8_t main_thread_priority{64U};
 std::size_t guest_instruction_budget{1000000U};
 std::string firmware_version{"3.60"};
 // A small verified firmware HLE catalog is installed automatically for the selected version.
 // Caller-owned module providers must already be loaded and mapped in the same VM;
 // full firmware-module discovery/bootstrap is not implemented.
 std::vector<SceModuleImage> preloaded_module_providers{};
};

struct GameBootResult {
 BootError error{BootError::None};
 BootStage stage{BootStage::Idle};
 std::string message{};
 std::uint32_t process_id{};
 std::uint32_t main_thread_id{};
 std::uint32_t exit_code{};
 std::size_t guest_instructions{};
 bool rollback_complete{true};
 [[nodiscard]] explicit operator bool() const noexcept { return error==BootError::None; }
};

struct GameArchiveBootResult {
 VitaArchiveInstallResult installation{};
 GameBootResult boot{};
 [[nodiscard]] explicit operator bool() const noexcept {
  return static_cast<bool>(installation) && static_cast<bool>(boot);
 }
};

class GameBootPipeline final {
public:
 GameBootPipeline(PhysicalMemory&,VirtualMemory&,SceHleRegistry&);
 [[nodiscard]] GameBootResult boot(const std::filesystem::path&,const GameBootConfig&);
 [[nodiscard]] GameArchiveBootResult boot_archive(
     const std::filesystem::path& archive,const std::filesystem::path& installation_root,
     const GameBootConfig&,VitaArchiveConfig archive_config={});
 [[nodiscard]] GameBootResult reset();
 [[nodiscard]] BootStage stage()const noexcept{return stage_;}
 [[nodiscard]] const std::vector<BootDiagnostic>& diagnostics()const noexcept{return diagnostics_;}
 [[nodiscard]] std::optional<KernelProcessInfo> process_info(std::uint32_t id)const{return processes_.find(id);}
private:
 [[nodiscard]] bool transition(BootStage next);
 void record(BootError,std::string,std::string module={},std::string library={},
             std::uint32_t library_nid=0U,std::uint32_t symbol_nid=0U,
             std::uint32_t address=0U,bool rollback_attempted=false,bool rollback_complete=true);
 [[nodiscard]] GameBootResult fail(BootError,std::string,std::string module={},
                                   std::string library={},std::uint32_t library_nid=0U,
                                   std::uint32_t symbol_nid=0U,std::uint32_t address=0U);
 [[nodiscard]] bool cleanup_resources(bool discard_process,std::string& error_message);
 [[nodiscard]] GameBootResult result(BootError,std::string,bool rollback_complete=true)const;
 [[nodiscard]] static std::optional<std::pair<std::uint32_t,bool>> resolve_module_entry(
     std::uint32_t,const std::vector<LoadedSegmentInfo>&);

 PhysicalMemory& physical_;
 VirtualMemory& memory_;
 SceHleRegistry& hle_;
 KernelProcessTable processes_{};
 KernelThreadManager threads_;
 BootStage stage_{BootStage::Idle};
 std::vector<BootDiagnostic> diagnostics_{};
 std::unique_ptr<VitaExecutableLoader> loader_{};
 std::unique_ptr<KernelMemoryManager> stack_memory_{};
 VitaApplicationMetadata application_{};
 SceModuleImage main_module_{};
 bool has_module_metadata_{false};
 std::uint32_t process_id_{};
 std::uint32_t thread_id_{};
 std::uint32_t reported_main_thread_id_{};
 std::uint32_t stack_handle_{};
 std::uint32_t exit_code_{};
 std::size_t guest_instructions_{};
};

[[nodiscard]] const char* boot_stage_name(BootStage)noexcept;
[[nodiscard]] const char* boot_error_name(BootError)noexcept;

} // namespace vitabru::armv7
