#include "vitabru/armv7/system_module_provider.hpp"
#include <algorithm>
#include <array>
namespace vitabru::armv7 {
namespace {
constexpr std::array<SceVerifiedNidEntry,1U> kCatalog{{
 {"3.60","SceLibKernel",0xF9C9C52FU,"SceLibKernel",0xCAE9ACE6U,"sceKernelGetThreadId",
  SceVerifiedSymbolKind::Function,0x0FB972F9U,1U,0U,"SceUID / int32",
  "AAPCS32 core registers; no arguments; result in r0","vitasdk/vita-headers db/360/SceLibKernel.yml"}
}};
bool user_range(VirtualMemory& memory,std::uint32_t address,std::uint64_t size,MemoryAccess access) noexcept{
 if(!address||!size)return false;const std::uint64_t end=static_cast<std::uint64_t>(address)+size;
 if(end>(std::uint64_t{1}<<32U))return false;std::uint64_t cursor=address;
 try{while(cursor<end){const auto tr=memory.translate(static_cast<std::uint32_t>(cursor),access,MemoryPrivilege::User);
  const auto next=static_cast<std::uint64_t>(tr.virtual_mapping_base)+tr.mapping_size;
  if(next<=cursor||next>(std::uint64_t{1}<<32U))return false;cursor=std::min(end,next);}}
 catch(...){return false;}return true;
}
}
std::span<const SceVerifiedNidEntry> SceSystemModuleProvider::verified_catalog() noexcept{return kCatalog;}
const char* sce_system_provider_error_name(SceSystemProviderError e) noexcept{
 switch(e){
 case SceSystemProviderError::None:return "none";
 case SceSystemProviderError::UnsupportedFirmware:return "unsupported-firmware";
 case SceSystemProviderError::ModuleIdentityMismatch:return "module-identity-mismatch";
 case SceSystemProviderError::MissingLibraryExport:return "missing-library-export";
 case SceSystemProviderError::LibraryNotImportable:return "library-not-importable";
 case SceSystemProviderError::MissingFunctionExport:return "missing-function-export";
 case SceSystemProviderError::MissingVariableExport:return "missing-variable-export";
 case SceSystemProviderError::AmbiguousExport:return "ambiguous-export";
 case SceSystemProviderError::ExportNotExecutable:return "export-not-executable";
 case SceSystemProviderError::VariableExportNotReadable:return "variable-export-not-readable";
 case SceSystemProviderError::RegistryRejected:return "registry-rejected";}
 return "unknown";
}
SceSystemProviderResult SceSystemModuleProvider::install_verified_handlers(const std::string& firmware,const SceModuleImage& module,VirtualMemory& memory,SceHleRegistry& registry){
 SceSystemProviderResult out;bool firmware_match=false,module_match=false;
 for(const auto& entry:kCatalog){
  if(firmware!=entry.firmware){++out.skipped_catalog_entries;continue;}firmware_match=true;
  if(module.info.name!=entry.module_name||module.info.module_nid!=entry.module_nid)continue;module_match=true;
  const SceLibraryExport* lib=nullptr;bool non_importable=false;
  for(const auto& candidate:module.exports){
   if(candidate.library_nid!=entry.library_nid||candidate.name!=entry.library_name||candidate.version<entry.minimum_library_version)continue;
   if((candidate.flags&0x0001U)==0U){non_importable=true;continue;}
   if(!lib||candidate.version>lib->version){lib=&candidate;continue;}
   if(candidate.version==lib->version){out.error=SceSystemProviderError::AmbiguousExport;out.message="Duplicate importable library at highest compatible version";return out;}
  }
  if(!lib){out.error=non_importable?SceSystemProviderError::LibraryNotImportable:SceSystemProviderError::MissingLibraryExport;
   out.message=non_importable?"Library export is not marked importable":"Required importable library export is missing or too old";return out;}
  const auto& symbols=entry.symbol_kind==SceVerifiedSymbolKind::Function?lib->functions:lib->variables;
  const SceSymbolExport* symbol=nullptr;
  for(const auto& candidate:symbols)if(candidate.nid==entry.symbol_nid){if(symbol){out.error=SceSystemProviderError::AmbiguousExport;out.message="Duplicate matching symbol NID";return out;}symbol=&candidate;}
  if(!symbol||!symbol->address){out.error=entry.symbol_kind==SceVerifiedSymbolKind::Function?SceSystemProviderError::MissingFunctionExport:SceSystemProviderError::MissingVariableExport;out.message="Catalogued symbol absent from loaded module exports";return out;}
  if(entry.symbol_kind==SceVerifiedSymbolKind::Function){
   const bool thumb=(symbol->address&1U)!=0U;const auto address=symbol->address&~1U;
   if((!thumb&&(address&3U))||!user_range(memory,address,thumb?2U:4U,MemoryAccess::Execute)){out.error=SceSystemProviderError::ExportNotExecutable;out.message="Function export is not fully User-executable or is misaligned";return out;}
   const auto r=registry.register_context_function(entry.library_nid,entry.library_name,lib->version,entry.symbol_nid,
    [](HleCallContext& c){return static_cast<std::int32_t>(c.thread_id);});
   if(!r){out.error=SceSystemProviderError::RegistryRejected;out.message=r.message;return out;}++out.registered_functions;
  }else{
   if(!user_range(memory,symbol->address,1U,MemoryAccess::Read)){out.error=SceSystemProviderError::VariableExportNotReadable;out.message="Variable export is not User-readable";return out;}
   const auto r=registry.register_variable(entry.library_nid,entry.library_name,lib->version,entry.symbol_nid,symbol->address);
   if(!r){out.error=SceSystemProviderError::RegistryRejected;out.message=r.message;return out;}++out.registered_variables;
  }
 }
 if(!firmware_match){out.error=SceSystemProviderError::UnsupportedFirmware;out.message="No verified NID catalogue for this firmware";}
 else if(!module_match){out.error=SceSystemProviderError::ModuleIdentityMismatch;out.message="Module identity does not match the selected firmware catalogue";}
 return out;
}
} // namespace vitabru::armv7
