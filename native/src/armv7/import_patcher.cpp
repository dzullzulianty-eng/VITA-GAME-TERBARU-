#include "vitabru/armv7/import_patcher.hpp"
#include "vitabru/armv7/hle_registry.hpp"
#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <new>
#include <utility>
#include <vector>
namespace vitabru::armv7 {
namespace {
struct MappingProtection { std::uint32_t base{},size{}; PagePermissions original{},writable{}; };
struct PreparedWrite { std::uint32_t address{}; std::vector<std::uint8_t> before{},after{}; };
struct FunctionBinding { std::uint32_t site{},nid{},target{},token{}; };
struct VariableBinding { std::uint32_t target{}; std::vector<SceVariableRelocation> refs{}; };
ImportPatchResult fail(ImportPatchError e,std::string m){ImportPatchResult r;r.error=e;r.message=std::move(m);return r;}
std::uint32_t movw(std::uint16_t x){return 0xE300C000U|((static_cast<std::uint32_t>(x)&0xF000U)<<4U)|(x&0x0FFFU);}
std::uint32_t movt(std::uint16_t x){return 0xE340C000U|((static_cast<std::uint32_t>(x)&0xF000U)<<4U)|(x&0x0FFFU);}
std::uint8_t width(std::uint8_t code){
 switch(code){case 0:case 40:case 255:return 0;case 8:return 1;case 2:case 3:case 38:case 41:case 42:return 4;default:return 0xFF;}
}
std::uint32_t read32(const std::vector<std::uint8_t>& b){
 return static_cast<std::uint32_t>(b[0])|(static_cast<std::uint32_t>(b[1])<<8U)|(static_cast<std::uint32_t>(b[2])<<16U)|(static_cast<std::uint32_t>(b[3])<<24U);
}
void append32(std::vector<std::uint8_t>& b,std::uint32_t x){
 b.push_back(static_cast<std::uint8_t>(x));b.push_back(static_cast<std::uint8_t>(x>>8U));b.push_back(static_cast<std::uint8_t>(x>>16U));b.push_back(static_cast<std::uint8_t>(x>>24U));
}
}
const char* import_patch_error_name(ImportPatchError e) noexcept{
 switch(e){
 case ImportPatchError::None:return "none";case ImportPatchError::InvalidPlan:return "invalid-plan";
 case ImportPatchError::InvalidConfiguration:return "invalid-configuration";case ImportPatchError::UnresolvedStrongImport:return "unresolved-strong-import";
 case ImportPatchError::UnresolvedVariableImport:return "unresolved-variable-import";case ImportPatchError::UnsupportedVariableRelocation:return "unsupported-variable-relocation";
 case ImportPatchError::TooManyPatches:return "too-many-patches";case ImportPatchError::InvalidStubAddress:return "invalid-stub-address";
 case ImportPatchError::InvalidTargetAddress:return "invalid-target-address";case ImportPatchError::InvalidVariableAddress:return "invalid-variable-address";
 case ImportPatchError::OverlappingPatches:return "overlapping-patches";case ImportPatchError::MemoryAccessFailure:return "memory-access-failure";
 case ImportPatchError::TemporaryWriteEnableFailed:return "temporary-write-enable-failed";case ImportPatchError::PermissionRestoreFailed:return "permission-restore-failed";
 case ImportPatchError::OutOfMemory:return "out-of-memory";case ImportPatchError::RollbackFailed:return "rollback-failed";
 } return "unknown";
}
ImportPatchResult SceImportPatcher::apply(VirtualMemory& memory,const ModuleResolveResult& plan,
 ImportPatchConfig config,const SceHleRegistry* hle){
 if(plan.error!=ModuleLinkError::None)return fail(ImportPatchError::InvalidPlan,"NID resolver returned an error");
 if(!config.maximum_function_patches||!config.maximum_variable_relocations)
  return fail(ImportPatchError::InvalidConfiguration,"Patch limits must be non-zero");
 try{
  ImportPatchResult result;
  std::vector<FunctionBinding> funcs;
  std::vector<VariableBinding> vars;
  std::size_t relocation_count=0;
  funcs.reserve(plan.resolved.size()+plan.unresolved.size());
  for(const auto& b:plan.resolved){
   if(b.kind==ImportedSymbolKind::Function){
    // A verified HLE handler intentionally overrides the guest export target.
    // Without an explicit registration, keep the resolved guest address.
    const auto token=hle?hle->find_function_token(b.library_nid,b.library_name,b.library_version,b.symbol_nid):std::nullopt;
    if(token)funcs.push_back({b.importing_entry_address,b.symbol_nid,0,*token});
    else funcs.push_back({b.importing_entry_address,b.symbol_nid,b.target_address,0});
   }else {if(!b.target_address)return fail(ImportPatchError::InvalidVariableAddress,"Variable export address is zero");
    relocation_count+=b.variable_relocations.size();vars.push_back({b.target_address,b.variable_relocations});}
  }
  for(const auto& u:plan.unresolved){
   if(u.kind==ImportedSymbolKind::Function){
    auto token=hle?hle->find_function_token(u.library_nid,u.library_name,u.library_version,u.symbol_nid):std::nullopt;
    if(token)funcs.push_back({u.importing_entry_address,u.symbol_nid,0,*token});
    else if(u.weak)++result.skipped_weak_functions;
    else return fail(ImportPatchError::UnresolvedStrongImport,"Strong function import has no provider or registered HLE implementation");
   }else{
    auto address=hle?hle->find_variable_address(u.library_nid,u.library_name,u.library_version,u.symbol_nid):std::nullopt;
    if(!address)return fail(ImportPatchError::UnresolvedVariableImport,"Variable import has no provider or registered HLE variable");
    relocation_count+=u.variable_relocations.size();vars.push_back({*address,u.variable_relocations});
   }
  }
  if(funcs.size()>config.maximum_function_patches||relocation_count>config.maximum_variable_relocations)
   return fail(ImportPatchError::TooManyPatches,"Import plan exceeds configured limits");

  std::vector<PreparedWrite> writes;writes.reserve(funcs.size()+relocation_count);
  std::map<std::uint32_t,MappingProtection> maps;
  auto remember=[&](const AddressTranslation& tr){
   auto w=tr.permissions;w.write=true;
   auto [it,inserted]=maps.emplace(tr.virtual_mapping_base,MappingProtection{tr.virtual_mapping_base,tr.mapping_size,tr.permissions,w});
   if(!inserted&&(it->second.size!=tr.mapping_size||it->second.original.read!=tr.permissions.read||
      it->second.original.write!=tr.permissions.write||it->second.original.execute!=tr.permissions.execute||
      it->second.original.user_accessible!=tr.permissions.user_accessible))
    throw std::runtime_error("Inconsistent VM mapping protection metadata");
  };
  auto snapshot=[&](std::uint32_t address,std::size_t n,MemoryAccess access){
   PreparedWrite w;w.address=address;w.before.reserve(n);w.after.reserve(n);
   for(std::size_t i=0;i<n;++i){
    const std::uint64_t a64=static_cast<std::uint64_t>(address)+i;
    if(a64>std::numeric_limits<std::uint32_t>::max())throw std::out_of_range("Patch span wraps guest address space");
    const auto a=static_cast<std::uint32_t>(a64);
    remember(memory.translate(a,access,MemoryPrivilege::User));
    w.before.push_back(memory.read8(a,MemoryPrivilege::Kernel));
   }
   return w;
  };
  for(const auto& b:funcs){
   if((b.site&3U)||b.site>std::numeric_limits<std::uint32_t>::max()-11U)
    return fail(ImportPatchError::InvalidStubAddress,"Function stub is unaligned or wraps guest address space");
   PreparedWrite w;
   try{w=snapshot(b.site,12U,MemoryAccess::Execute);}
   catch(const std::exception& e){return fail(ImportPatchError::MemoryAccessFailure,std::string("Function stub is not user-executable or readable: ")+e.what());}
   if(b.token){
    if(b.token>0x00FFFFFFU)return fail(ImportPatchError::InvalidPlan,"HLE token does not fit ARM SVC immediate");
    append32(w.after,0xEF000000U|b.token);append32(w.after,0xE1A0F00EU);append32(w.after,b.nid);
    ++result.patched_hle_functions;
   }else{
    if(!b.target)return fail(ImportPatchError::InvalidTargetAddress,"Function target is zero");
    const bool thumb=(b.target&1U)!=0U;const auto target=b.target&~1U;
    if((!thumb&&(target&3U))||(thumb&&(target&1U)))return fail(ImportPatchError::InvalidTargetAddress,"Function target alignment is invalid");
    const std::size_t insn_size=thumb?2U:4U;
    try{
     for(std::size_t i=0;i<insn_size;++i){
      const std::uint64_t a64=static_cast<std::uint64_t>(target)+i;
      if(a64>std::numeric_limits<std::uint32_t>::max())return fail(ImportPatchError::InvalidTargetAddress,"Target instruction wraps guest address space");
      (void)memory.translate(static_cast<std::uint32_t>(a64),MemoryAccess::Execute,MemoryPrivilege::User);
     }
    }catch(const std::exception& e){
     return fail(ImportPatchError::InvalidTargetAddress,std::string("Target code is not user executable: ")+e.what());
    }
    append32(w.after,movw(static_cast<std::uint16_t>(b.target)));
    append32(w.after,movt(static_cast<std::uint16_t>(b.target>>16U)));
    append32(w.after,0xE12FFF1CU);
    ++result.patched_functions;
   }
   writes.push_back(std::move(w));
  }
  for(const auto& b:vars){
   if(!b.target)return fail(ImportPatchError::InvalidVariableAddress,"Variable target is zero");
   (void)memory.translate(b.target,MemoryAccess::Read,MemoryPrivilege::User);
   for(const auto& ref:b.refs){
    const auto n=width(ref.code);if(n==0xFFU)return fail(ImportPatchError::UnsupportedVariableRelocation,"Unsupported variable relocation code");
    if(n==0U)continue;
    if((n==4U&&(ref.patch_address&3U))||ref.patch_address>std::numeric_limits<std::uint32_t>::max()-(n-1U))
     return fail(ImportPatchError::InvalidVariableAddress,"Variable relocation target unaligned or overflow");
    PreparedWrite w;
    try{w=snapshot(ref.patch_address,n,MemoryAccess::Read);}
    catch(const std::exception& e){return fail(ImportPatchError::InvalidVariableAddress,std::string("Variable relocation site is not user-readable: ")+e.what());}
    std::uint32_t value=b.target+ref.addend;
    if(ref.code==3U||ref.code==41U)value-=ref.patch_address;
    else if(ref.code==42U){const auto old=read32(w.before);value=(old&0x80000000U)|((value-ref.patch_address)&0x7FFFFFFFU);}
    if(n==1U)w.after.push_back(static_cast<std::uint8_t>(value));else append32(w.after,value);
    writes.push_back(std::move(w));++result.patched_variables;
   }
  }
  std::sort(writes.begin(),writes.end(),[](const auto& a,const auto& b){return a.address<b.address;});
  std::uint64_t previous=0;bool has_previous=false;
  for(const auto& w:writes){const std::uint64_t end=static_cast<std::uint64_t>(w.address)+w.after.size();
   if(has_previous&&w.address<previous)return fail(ImportPatchError::OverlappingPatches,"Import write ranges overlap");
   previous=end;has_previous=true;
  }
  for(const auto& [key,m]:maps){(void)key;try{memory.protect(m.base,m.size,m.writable);}
   catch(const std::exception& e){bool ok=true;for(auto it=maps.rbegin();it!=maps.rend();++it)try{memory.protect(it->second.base,it->second.size,it->second.original);}catch(...){ok=false;}
    if(!ok)return fail(ImportPatchError::RollbackFailed,"Failed to restore permissions after write-enable failure");
    return fail(ImportPatchError::TemporaryWriteEnableFailed,e.what());}}
  auto rollback=[&]() noexcept {
   bool ok=true;for(const auto& [key,m]:maps){(void)key;try{memory.protect(m.base,m.size,m.writable);}catch(...){ok=false;}}
   for(auto it=writes.rbegin();it!=writes.rend();++it)for(std::size_t i=it->before.size();i>0;--i)try{memory.write8(it->address+static_cast<std::uint32_t>(i-1),it->before[i-1],MemoryPrivilege::Kernel);}catch(...){ok=false;}
   for(auto it=maps.rbegin();it!=maps.rend();++it)try{memory.protect(it->second.base,it->second.size,it->second.original);}catch(...){ok=false;}
   return ok;
  };
  try{for(const auto& w:writes)for(std::size_t i=0;i<w.after.size();++i)memory.write8(w.address+static_cast<std::uint32_t>(i),w.after[i],MemoryPrivilege::Kernel);}
  catch(const std::exception& e){if(!rollback())return fail(ImportPatchError::RollbackFailed,"Write failed and rollback was incomplete");return fail(ImportPatchError::MemoryAccessFailure,e.what());}
  try{for(auto it=maps.rbegin();it!=maps.rend();++it)memory.protect(it->second.base,it->second.size,it->second.original);}
  catch(const std::exception& e){if(!rollback())return fail(ImportPatchError::RollbackFailed,"Permission restore failed and rollback incomplete");return fail(ImportPatchError::PermissionRestoreFailed,e.what());}
  return result;
 }catch(const std::bad_alloc&){return fail(ImportPatchError::OutOfMemory,"Host allocation failed in import patch transaction");}
 catch(const std::exception& e){return fail(ImportPatchError::InvalidPlan,e.what());}
 catch(...){return fail(ImportPatchError::InvalidPlan,"Unknown host failure in import patcher");}
}
} // namespace vitabru::armv7
