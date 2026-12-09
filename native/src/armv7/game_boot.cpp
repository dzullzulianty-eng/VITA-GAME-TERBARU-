#include "vitabru/armv7/game_boot.hpp"
#include "vitabru/armv7/import_patcher.hpp"
#include "vitabru/armv7/module_linker.hpp"
#include "vitabru/armv7/system_module_provider.hpp"

#include <algorithm>
#include <array>
#include <fstream>
#include <iomanip>
#include <limits>
#include <new>
#include <system_error>
#include <sstream>
#include <utility>

namespace vitabru::armv7 {
namespace {
constexpr std::uint64_t kAddressEnd = std::uint64_t{1} << 32U;
constexpr std::uint32_t kGuestReturnSentinel = 0xFFFFF000U;

[[nodiscard]] bool overlaps(std::uint32_t a,std::uint64_t as,
                            std::uint32_t b,std::uint64_t bs)noexcept {
    const std::uint64_t ae=static_cast<std::uint64_t>(a)+as;
    const std::uint64_t be=static_cast<std::uint64_t>(b)+bs;
    return static_cast<std::uint64_t>(a)<be&&static_cast<std::uint64_t>(b)<ae;
}

[[nodiscard]] bool valid_arena(std::uint32_t base,std::uint64_t size)noexcept {
    return base!=0U&&size!=0U&&static_cast<std::uint64_t>(base)+size<=kAddressEnd;
}

[[nodiscard]] std::string load_error_message(const LoadResult& load) {
    return std::string(load_error_name(load.error))+": "+load.message;
}

[[nodiscard]] std::string hex_address(std::uint32_t value) {
    std::ostringstream stream;
    stream << "0x" << std::uppercase << std::hex << std::setw(8)
           << std::setfill('0') << value;
    return stream.str();
}

[[nodiscard]] std::string unresolved_message(const UnresolvedSymbolImport& symbol) {
    return "Unresolved import library '" + symbol.library_name + "' (library NID 0x" +
        [] (std::uint32_t value) {
            constexpr char hex[]="0123456789ABCDEF";
            std::string out(8U,'0');
            for(std::size_t i=0;i<8U;++i)out[7U-i]=hex[(value>>(i*4U))&0xFU];
            return out;
        }(symbol.library_nid) + "), symbol NID 0x" +
        [] (std::uint32_t value) {
            constexpr char hex[]="0123456789ABCDEF";
            std::string out(8U,'0');
            for(std::size_t i=0;i<8U;++i)out[7U-i]=hex[(value>>(i*4U))&0xFU];
            return out;
        }(symbol.symbol_nid);
}

[[nodiscard]] std::string read_file_exact(const std::filesystem::path& path,
                                          std::uint64_t expected_size,
                                          std::size_t maximum_size,
                                          std::vector<std::uint8_t>& output) {
    if(expected_size==0U||expected_size>maximum_size||
       expected_size>std::numeric_limits<std::size_t>::max()) {
        return "Executable size is empty or exceeds the configured loader file-size limit";
    }
    std::error_code ec;
    const auto actual=std::filesystem::file_size(path,ec);
    if(ec||actual!=expected_size)return "Executable size changed after application discovery";
    try {
        output.resize(static_cast<std::size_t>(expected_size));
    } catch(const std::bad_alloc&) {
        return "Host memory allocation failed while reading the executable";
    }
    std::ifstream file(path,std::ios::binary);
    if(!file||!file.read(reinterpret_cast<char*>(output.data()),
                         static_cast<std::streamsize>(output.size()))) {
        output.clear();
        return "Could not read the complete executable file";
    }
    return {};
}

[[nodiscard]] bool transition_allowed(BootStage from,BootStage to)noexcept {
    if(to==BootStage::Faulted) return from!=BootStage::Idle&&from!=BootStage::Exited&&from!=BootStage::Faulted;
    switch(from) {
    case BootStage::Idle:return to==BootStage::DiscoveringApplication;
    case BootStage::DiscoveringApplication:return to==BootStage::ValidatingMetadata;
    case BootStage::ValidatingMetadata:return to==BootStage::LoadingExecutable;
    case BootStage::LoadingExecutable:return to==BootStage::CreatingProcess;
    case BootStage::CreatingProcess:return to==BootStage::PreparingAddressSpace;
    case BootStage::PreparingAddressSpace:return to==BootStage::LoadingSystemModules;
    case BootStage::LoadingSystemModules:return to==BootStage::ResolvingDependencies;
    case BootStage::ResolvingDependencies:return to==BootStage::ApplyingRelocations;
    case BootStage::ApplyingRelocations:return to==BootStage::CreatingMainThread;
    case BootStage::CreatingMainThread:return to==BootStage::InitializingModules;
    case BootStage::InitializingModules:return to==BootStage::ExecutingGuestEntry;
    case BootStage::ExecutingGuestEntry:return to==BootStage::Running;
    case BootStage::Running:return to==BootStage::Exiting;
    case BootStage::Exiting:return to==BootStage::Exited;
    case BootStage::Exited:case BootStage::Faulted:return false;
    }
    return false;
}
} // namespace

const char* boot_stage_name(BootStage stage)noexcept {
    switch(stage) {
    case BootStage::Idle:return "idle";
    case BootStage::DiscoveringApplication:return "discovering-application";
    case BootStage::ValidatingMetadata:return "validating-metadata";
    case BootStage::LoadingExecutable:return "loading-executable";
    case BootStage::CreatingProcess:return "creating-process";
    case BootStage::PreparingAddressSpace:return "preparing-address-space";
    case BootStage::LoadingSystemModules:return "loading-system-modules";
    case BootStage::ResolvingDependencies:return "resolving-dependencies";
    case BootStage::ApplyingRelocations:return "applying-relocations";
    case BootStage::CreatingMainThread:return "creating-main-thread";
    case BootStage::InitializingModules:return "initializing-modules";
    case BootStage::ExecutingGuestEntry:return "executing-guest-entry";
    case BootStage::Running:return "running";
    case BootStage::Exiting:return "exiting";
    case BootStage::Exited:return "exited";
    case BootStage::Faulted:return "faulted";
    }
    return "unknown";
}

const char* boot_error_name(BootError error)noexcept {
    switch(error) {
    case BootError::None:return "none";
    case BootError::InvalidState:return "invalid-state";
    case BootError::InvalidConfiguration:return "invalid-configuration";
    case BootError::DiscoveryFailure:return "application-discovery-failure";
    case BootError::MetadataFailure:return "application-metadata-failure";
    case BootError::ExecutableReadFailure:return "executable-read-failure";
    case BootError::LoaderFailure:return "executable-loader-failure";
    case BootError::UnsupportedEncryptedContent:return "unsupported-encrypted-content";
    case BootError::ProcessCreationFailure:return "process-creation-failure";
    case BootError::AddressSpacePreparationFailure:return "address-space-preparation-failure";
    case BootError::ModuleMetadataFailure:return "module-metadata-failure";
    case BootError::DependencyMissing:return "missing-module-dependency";
    case BootError::ImportPatchFailure:return "import-patch-failure";
    case BootError::HleServiceInstallFailure:return "hle-service-install-failure";
    case BootError::MainThreadCreationFailure:return "main-thread-creation-failure";
    case BootError::ModuleInitializationFailure:return "module-initialization-failure";
    case BootError::GuestExecutionFailure:return "guest-execution-failure";
    case BootError::InstructionBudgetExceeded:return "instruction-budget-exceeded";
    case BootError::RollbackFailure:return "rollback-failure";
    }
    return "unknown";
}

GameBootPipeline::GameBootPipeline(PhysicalMemory& physical,VirtualMemory& memory,SceHleRegistry& hle)
    :physical_(physical),memory_(memory),hle_(hle),threads_(memory,hle) {}

void GameBootPipeline::record(BootError error,std::string message,std::string module,
    std::string library,std::uint32_t library_nid,std::uint32_t symbol_nid,
    std::uint32_t address,bool rollback_attempted,bool rollback_complete) {
    BootDiagnostic item;
    item.stage=stage_;
    item.error=error;
    item.message=std::move(message);
    item.application_id=application_.title_id;
    item.executable_path=application_.executable_path.string();
    item.module_name=std::move(module);
    item.library_name=std::move(library);
    item.library_nid=library_nid;
    item.symbol_nid=symbol_nid;
    item.guest_address=address;
    item.rollback_attempted=rollback_attempted;
    item.rollback_complete=rollback_complete;
    diagnostics_.push_back(std::move(item));
}

bool GameBootPipeline::transition(BootStage next) {
    if(!transition_allowed(stage_,next)) {
        record(BootError::InvalidState,
               std::string("Illegal boot state transition: ")+boot_stage_name(stage_)+" -> "+boot_stage_name(next));
        return false;
    }
    stage_=next;
    record(BootError::None,std::string("Entered boot stage ")+boot_stage_name(stage_));
    return true;
}

GameBootResult GameBootPipeline::result(BootError error,std::string message,bool rollback_complete)const {
    GameBootResult out;
    out.error=error;
    out.stage=stage_;
    out.message=std::move(message);
    out.process_id=process_id_;
    out.main_thread_id=reported_main_thread_id_;
    out.exit_code=exit_code_;
    out.guest_instructions=guest_instructions_;
    out.rollback_complete=rollback_complete;
    return out;
}

bool GameBootPipeline::cleanup_resources(bool discard_process,std::string& error_message) {
    bool complete=true;
    if(thread_id_!=0U) {
        const auto destroyed=threads_.destroy(thread_id_);
        if(!destroyed) {
            complete=false;
            error_message+="thread cleanup: "+destroyed.message+"; ";
        } else {
            thread_id_=0U;
        }
    }
    if(stack_memory_&&stack_handle_!=0U) {
        const auto released=stack_memory_->release(stack_handle_);
        if(!released) {
            complete=false;
            error_message+="stack cleanup: "+released.message+"; ";
        } else {
            stack_handle_=0U;
        }
    }
    if(stack_memory_&&stack_handle_==0U&&stack_memory_->allocation_count()==0U) {
        stack_memory_.reset();
    }
    if(loader_) {
        const auto unloaded=loader_->unload_checked();
        if(!unloaded) {
            complete=false;
            error_message+="executable cleanup: "+unloaded.message+"; ";
        } else {
            loader_.reset();
        }
    }
    if(discard_process&&process_id_!=0U) {
        const auto process=processes_.find(process_id_);
        if(process&&process->state==KernelProcessState::Running) {
            const auto faulted=processes_.fault(process_id_);
            if(!faulted) {
                complete=false;
                error_message+="process fault transition: "+faulted.message+"; ";
            }
        }
        const auto removed=processes_.destroy(process_id_);
        if(!removed) {
            complete=false;
            error_message+="process cleanup: "+removed.message+"; ";
        } else {
            process_id_=0U;
        }
    }
    return complete;
}

GameBootResult GameBootPipeline::fail(BootError error,std::string message,
    std::string module,std::string library,std::uint32_t library_nid,
    std::uint32_t symbol_nid,std::uint32_t address) {
    const BootStage failed_stage=stage_;
    if(stage_!=BootStage::Faulted) {
        stage_=BootStage::Faulted;
    }
    std::string cleanup_message;
    const bool rollback_complete=cleanup_resources(true,cleanup_message);
    if(!rollback_complete) {
        message+="; rollback incomplete: "+cleanup_message;
        error=BootError::RollbackFailure;
    }
    record(error,std::move(message),std::move(module),std::move(library),
           library_nid,symbol_nid,address,true,rollback_complete);
    (void)failed_stage;
    return result(error,diagnostics_.back().message,rollback_complete);
}

std::optional<std::pair<std::uint32_t,bool>> GameBootPipeline::resolve_module_entry(
    std::uint32_t encoded,const std::vector<LoadedSegmentInfo>& segments) {
    if(encoded==0U)return std::nullopt;
    const std::uint32_t index=encoded>>30U;
    const std::uint32_t offset=encoded&0x3FFFFFFFU;
    const auto segment=std::find_if(segments.begin(),segments.end(),
        [index](const LoadedSegmentInfo& item){return item.segment_index==index;});
    if(segment==segments.end()||offset>=segment->memory_size)return std::nullopt;
    const std::uint64_t resolved=static_cast<std::uint64_t>(segment->segment_virtual_address)+offset;
    if(resolved>std::numeric_limits<std::uint32_t>::max())return std::nullopt;
    const auto address=static_cast<std::uint32_t>(resolved);
    return std::pair<std::uint32_t,bool>{address&~1U,(address&1U)!=0U};
}

GameBootResult GameBootPipeline::boot(const std::filesystem::path& root,const GameBootConfig& config) {
    if(stage_!=BootStage::Idle)return result(BootError::InvalidState,"Pipeline must be reset to Idle before another boot attempt",true);
    if(!transition(BootStage::DiscoveringApplication))
        return fail(BootError::InvalidState,"Could not enter application discovery");

    if(config.loader.maximum_file_size==0U||config.guest_instruction_budget==0U||
       config.main_stack_size<0x100U||
       !valid_arena(config.loader.physical_pool_base,config.loader.physical_pool_size)||
       !valid_arena(config.stack_physical_base,config.stack_physical_size)||
       !valid_arena(config.stack_virtual_base,config.stack_virtual_size)||
       overlaps(config.loader.physical_pool_base,config.loader.physical_pool_size,
                config.stack_physical_base,config.stack_physical_size)||
       config.stack_physical_size<config.main_stack_size||
       config.stack_virtual_size<config.main_stack_size) {
        return fail(BootError::InvalidConfiguration,
                    "Loader/stack arenas must be valid, disjoint and large enough for the main stack");
    }

    const auto discovered=VitaApplicationDiscovery::discover(root,config.discovery);
    if(!discovered) {
        return fail(BootError::DiscoveryFailure,
                    std::string(application_error_name(discovered.error))+": "+discovered.message);
    }
    application_=discovered.application;
    if(!transition(BootStage::ValidatingMetadata))
        return fail(BootError::InvalidState,"Could not enter metadata validation");
    if(application_.title.empty()||application_.title_id.empty()||application_.executable_path.empty()||
       application_.executable_size>config.loader.maximum_file_size) {
        return fail(BootError::MetadataFailure,"Discovered application metadata is incomplete or executable exceeds loader limit");
    }
    record(BootError::None,"Application metadata validated; title ID="+application_.title_id);

    std::vector<std::uint8_t> executable_bytes;
    const std::string file_error=read_file_exact(application_.executable_path,
        application_.executable_size,config.loader.maximum_file_size,executable_bytes);
    if(!file_error.empty())return fail(BootError::ExecutableReadFailure,file_error);

    if(!transition(BootStage::LoadingExecutable))
        return fail(BootError::InvalidState,"Could not enter executable loading");
    try {
        loader_=std::make_unique<VitaExecutableLoader>(physical_,memory_,config.loader);
    } catch(const std::bad_alloc&) {
        return fail(BootError::LoaderFailure,"Could not allocate executable loader");
    }
    const LoadResult loaded=loader_->load(executable_bytes);
    if(!loaded) {
        const BootError boot_error=loaded.error==LoadError::UnsupportedEncryptedContent
            ?BootError::UnsupportedEncryptedContent:BootError::LoaderFailure;
        return fail(boot_error,load_error_message(loaded),{}, {},0U,0U,loaded.entry_point);
    }
    if(!loaded.has_entry_point||loaded.entry_point==0U) {
        return fail(BootError::LoaderFailure,"Loaded executable has no usable guest entry point");
    }
    record(BootError::None,
        std::string("Loaded ")+(loaded.format==ExecutableFormat::Elf32?"ELF32":"Vita SELF")+
        "; entry="+hex_address(loaded.entry_point)+
        "; segments="+std::to_string(loaded.loaded_segments),
        {},{},0U,0U,loaded.entry_point);
    for (const auto& segment : loader_->segments()) {
        record(BootError::None,
            "PT_LOAD guest="+hex_address(segment.segment_virtual_address)+
            " virtual_base="+hex_address(segment.virtual_base)+
            " physical_base="+hex_address(segment.physical_base)+
            " mapped_size="+std::to_string(segment.mapped_size)+
            " file_size="+std::to_string(segment.file_size)+
            " memory_size="+std::to_string(segment.memory_size)+
            " flags="+hex_address(segment.flags),
            {},{},0U,0U,segment.segment_virtual_address);
    }

    if(!transition(BootStage::CreatingProcess))
        return fail(BootError::InvalidState,"Could not enter process creation");
    const auto process=processes_.create(application_.title_id,0U);
    if(!process)return fail(BootError::ProcessCreationFailure,process.message);
    process_id_=process.process_id;
    const auto configured=processes_.configure_application(process_id_,application_.title,
        application_.title_id,application_.executable_path.string(),loaded.entry_point);
    if(!configured)return fail(BootError::ProcessCreationFailure,configured.message);

    if(!transition(BootStage::PreparingAddressSpace))
        return fail(BootError::InvalidState,"Could not enter address-space preparation");
    try {
        stack_memory_=std::make_unique<KernelMemoryManager>(physical_,memory_,
            config.stack_physical_base,config.stack_physical_size,
            config.stack_virtual_base,config.stack_virtual_size);
    } catch(const std::exception& error) {
        return fail(BootError::AddressSpacePreparationFailure,error.what());
    }
    const auto stack=stack_memory_->allocate(config.main_stack_size,PagePermissions::user_rw(),
        PhysicalMemoryKind::MainRam,application_.title_id+" main stack");
    if(!stack)return fail(BootError::AddressSpacePreparationFailure,stack.message);
    stack_handle_=stack.block.handle;

    if(!transition(BootStage::LoadingSystemModules))
        return fail(BootError::InvalidState,"Could not enter system-module loading");

    const auto hle_install = SceSystemModuleProvider::install_verified_catalog(
        config.firmware_version, hle_);
    if (!hle_install) {
        return fail(BootError::HleServiceInstallFailure,
            std::string(sce_system_provider_error_name(hle_install.error)) + ": " +
                hle_install.message);
    }
    record(BootError::None,
        "Verified firmware HLE catalogue " + config.firmware_version +
        ": registered=" + std::to_string(hle_install.registered_functions) +
        ", reused=" + std::to_string(hle_install.reused_functions) +
        ", skipped=" + std::to_string(hle_install.skipped_catalog_entries));
    record(BootError::None,config.preloaded_module_providers.empty()
        ?"No automatic firmware bootstrap is available; only pre-registered HLE services can satisfy imports"
        :"Using caller-supplied, already-loaded module providers; their lifecycle remains caller-owned");
    for (const auto& provider : config.preloaded_module_providers) {
        record(BootError::None,
            "Preloaded provider module NID="+hex_address(provider.info.module_nid)+
            " exports="+std::to_string(provider.exports.size())+
            " imports="+std::to_string(provider.imports.size()),
            provider.info.name);
    }

    if(!transition(BootStage::ResolvingDependencies))
        return fail(BootError::InvalidState,"Could not enter dependency resolution");
    has_module_metadata_=false;
    main_module_=SceModuleImage{};
    ModuleResolveResult import_plan;
    if(loader_->module_info_address()!=0U) {
        const auto parsed=SceModuleLinker::parse(memory_,loader_->module_info_address(),loader_->segments());
        if(!parsed)return fail(BootError::ModuleMetadataFailure,parsed.message,application_.title);
        main_module_=parsed.image;
        has_module_metadata_=true;
        import_plan=SceModuleLinker::resolve_imports(main_module_,config.preloaded_module_providers);
        if(import_plan.error!=ModuleLinkError::None) {
            return fail(BootError::DependencyMissing,import_plan.message,main_module_.info.name);
        }
    } else {
        record(BootError::None,"Executable has no SCE module_info; treating it as a standalone ELF32 process image");
    }

    if(!transition(BootStage::ApplyingRelocations))
        return fail(BootError::InvalidState,"Could not enter relocation/import patch stage");
    // PT_SCE_RELA relocations are applied transactionally by VitaExecutableLoader
    // before segment mapping. This stage applies import stubs/variable relocations.
    if(has_module_metadata_) {
        const auto patched=SceImportPatcher::apply(memory_,import_plan,{},&hle_);
        if(!patched) {
            for(const auto& unresolved:import_plan.unresolved) {
                if(!unresolved.weak||unresolved.kind==ImportedSymbolKind::Variable) {
                    return fail(BootError::DependencyMissing,unresolved_message(unresolved),
                        main_module_.info.name,unresolved.library_name,unresolved.library_nid,
                        unresolved.symbol_nid,unresolved.importing_entry_address);
                }
            }
            return fail(BootError::ImportPatchFailure,
                        std::string(import_patch_error_name(patched.error))+": "+patched.message,
                        main_module_.info.name);
        }
        record(BootError::None,"Import patching complete: functions="+
            std::to_string(patched.patched_functions)+", HLE="+
            std::to_string(patched.patched_hle_functions)+", variables="+
            std::to_string(patched.patched_variables)+", weak skipped="+
            std::to_string(patched.skipped_weak_functions));
    }

    if(!transition(BootStage::CreatingMainThread))
        return fail(BootError::InvalidState,"Could not enter main-thread creation");
    const auto created=threads_.create(process_id_,application_.title+" main",
        loaded.entry_point,stack.block.virtual_base,stack.block.size,config.main_thread_priority);
    if(!created)return fail(BootError::MainThreadCreationFailure,created.message,application_.title);
    thread_id_=created.thread_id;
    reported_main_thread_id_=thread_id_;
    record(BootError::None,
        "Created main thread id="+std::to_string(thread_id_)+
        " entry="+hex_address(loaded.entry_point)+
        " stack="+hex_address(stack.block.virtual_base)+
        " stack_size="+std::to_string(stack.block.size),
        application_.title,{},0U,0U,stack.block.virtual_base);
    const auto assigned=processes_.set_main_thread(process_id_,thread_id_);
    if(!assigned)return fail(BootError::MainThreadCreationFailure,assigned.message);

    if(!transition(BootStage::InitializingModules))
        return fail(BootError::InvalidState,"Could not enter module initialization");
    const auto running=processes_.mark_running(process_id_);
    if(!running)return fail(BootError::ProcessCreationFailure,running.message);
    if(has_module_metadata_&&main_module_.info.module_start!=0U) {
        const auto start=resolve_module_entry(main_module_.info.module_start,loader_->segments());
        if(!start)return fail(BootError::ModuleInitializationFailure,
            "sce_module_info.module_start does not resolve into a loaded segment",main_module_.info.name);
        const auto initialized=threads_.invoke_guest_entry(thread_id_,start->first,start->second,
            0U,0U,config.guest_instruction_budget);
        if(!initialized) {
            const BootError error=initialized.error==KernelRuntimeError::InstructionBudgetExceeded
                ?BootError::InstructionBudgetExceeded:BootError::ModuleInitializationFailure;
            return fail(error,initialized.message,main_module_.info.name,{},0U,0U,start->first);
        }
        if(initialized.return_value!=0U) {
            return fail(BootError::ModuleInitializationFailure,
                "Guest module_start returned non-zero status "+std::to_string(initialized.return_value),
                main_module_.info.name,{},0U,0U,start->first);
        }
        record(BootError::None,"Guest module_start returned success",main_module_.info.name);
    }

    if(!transition(BootStage::ExecutingGuestEntry))
        return fail(BootError::InvalidState,"Could not enter guest main execution");
    constexpr std::uint32_t kReturnSentinel=0xFFFFF000U;
    for(const auto [reg,value]:std::array<std::pair<unsigned,std::uint32_t>,3U>{
            std::pair<unsigned,std::uint32_t>{0U,0U},{1U,0U},{14U,kReturnSentinel}}) {
        const auto set=threads_.set_guest_register(thread_id_,reg,value);
        if(!set)return fail(BootError::MainThreadCreationFailure,set.message);
    }
    if(!transition(BootStage::Running))
        return fail(BootError::InvalidState,"Could not enter Running state");
    const auto executed=threads_.run_until_return(thread_id_,kReturnSentinel,config.guest_instruction_budget);
    guest_instructions_=executed.instructions_executed;
    if(!executed) {
        const BootError error=executed.error==KernelRuntimeError::InstructionBudgetExceeded
            ?BootError::InstructionBudgetExceeded:BootError::GuestExecutionFailure;
        return fail(error,executed.message,application_.title,{},0U,0U,loader_->entry_point());
    }
    exit_code_=executed.return_value;
    if(!transition(BootStage::Exiting))
        return fail(BootError::InvalidState,"Could not enter process exit");
    const auto exited=processes_.exit(process_id_,static_cast<std::int32_t>(exit_code_));
    if(!exited)return fail(BootError::ProcessCreationFailure,exited.message);
    if(!transition(BootStage::Exited))
        return fail(BootError::InvalidState,"Could not enter Exited state");

    std::string cleanup_message;
    const bool cleaned=cleanup_resources(false,cleanup_message);
    if(!cleaned) {
        stage_=BootStage::Faulted;
        record(BootError::RollbackFailure,"Guest exited but resource cleanup failed: "+cleanup_message,
               application_.title,{},0U,0U,0U,true,false);
        return result(BootError::RollbackFailure,diagnostics_.back().message,false);
    }
    record(BootError::None,"Guest entry returned; process exit code="+std::to_string(exit_code_));
    return result(BootError::None,"Homebrew guest completed and resources were released",true);
}

GameArchiveBootResult GameBootPipeline::boot_archive(
    const std::filesystem::path& archive,
    const std::filesystem::path& installation_root,
    const GameBootConfig& config,
    VitaArchiveConfig archive_config) {
    GameArchiveBootResult output;
    if (stage_ != BootStage::Idle) {
        output.boot = result(BootError::InvalidState,
            "Pipeline must be reset to Idle before importing or booting another archive", true);
        return output;
    }

    output.installation = VitaArchiveInstaller::install(
        archive, installation_root, std::move(archive_config));
    if (!output.installation) {
        output.boot = result(BootError::DiscoveryFailure,
            std::string("Archive import failed: ") +
                vita_archive_error_name(output.installation.error) + ": " +
                output.installation.message,
            true);
        return output;
    }

    output.boot = boot(output.installation.application_root, config);
    return output;
}

GameBootResult GameBootPipeline::reset() {
    if(stage_==BootStage::Idle)return result(BootError::None,"Pipeline is already Idle",true);
    if(stage_==BootStage::Running||stage_==BootStage::ExecutingGuestEntry)
        return result(BootError::InvalidState,"Cannot reset while guest code is executing",false);
    std::string message;
    if(!cleanup_resources(true,message)) {
        stage_=BootStage::Faulted;
        record(BootError::RollbackFailure,"Reset cleanup failed: "+message,{}, {},0U,0U,0U,true,false);
        return result(BootError::RollbackFailure,diagnostics_.back().message,false);
    }
    stage_=BootStage::Idle;
    diagnostics_.clear();
    application_=VitaApplicationMetadata{};
    main_module_=SceModuleImage{};
    has_module_metadata_=false;
    reported_main_thread_id_=0U;
    exit_code_=0U;
    guest_instructions_=0U;
    return result(BootError::None,"Pipeline reset to Idle",true);
}

} // namespace vitabru::armv7
