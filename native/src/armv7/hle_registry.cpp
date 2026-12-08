#include "vitabru/armv7/hle_registry.hpp"
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>
namespace vitabru::armv7 {
namespace {
HleRegistrationResult reg_fail(HleRegistryError e,std::string m){HleRegistrationResult r;r.error=e;r.message=std::move(m);return r;}
HleDispatchResult disp_fail(HleDispatchError e,std::string m){HleDispatchResult r;r.error=e;r.message=std::move(m);return r;}
}
std::optional<std::uint32_t> HleCallContext::argument_word(std::size_t index) const noexcept {
 try {
  if(index<4U)return cpu.register_value(static_cast<unsigned>(index));
  const std::uint64_t word_index=static_cast<std::uint64_t>(index-4U);
  if(word_index>std::numeric_limits<std::uint64_t>::max()/4U)return std::nullopt;
  const std::uint64_t sp=cpu.user_register_value(13U);
  if((sp&3U)!=0U)return std::nullopt;
  const std::uint64_t address=sp+word_index*4U;
  if(address+4U>(std::uint64_t{1}<<32U))return std::nullopt;
  return memory.read32(static_cast<std::uint32_t>(address),MemoryPrivilege::User);
 }catch(...){return std::nullopt;}
}
void HleCallContext::set_return_i32(std::int32_t v) noexcept {
 return_low=static_cast<std::uint32_t>(v);return_high=0U;return_value_is_64bit=false;return_value_explicit=true;
}
void HleCallContext::set_return_u64(std::uint64_t v) noexcept {
 return_low=static_cast<std::uint32_t>(v);return_high=static_cast<std::uint32_t>(v>>32U);return_value_is_64bit=true;return_value_explicit=true;
}
const char* hle_registry_error_name(HleRegistryError e) noexcept {
 switch(e){case HleRegistryError::None:return "none";case HleRegistryError::InvalidInput:return "invalid-input";
 case HleRegistryError::DuplicateFunction:return "duplicate-function";case HleRegistryError::DuplicateVariable:return "duplicate-variable";
 case HleRegistryError::DispatchTokenExhausted:return "dispatch-token-exhausted";case HleRegistryError::OutOfMemory:return "out-of-memory";}
 return "unknown";
}
const char* hle_dispatch_error_name(HleDispatchError e) noexcept {
 switch(e){case HleDispatchError::None:return "none";case HleDispatchError::NotSupervisorCall:return "not-supervisor-call";
 case HleDispatchError::InvalidTrapInstruction:return "invalid-trap-instruction";case HleDispatchError::UnknownDispatchToken:return "unknown-dispatch-token";
 case HleDispatchError::HandlerFailure:return "handler-failure";case HleDispatchError::ExceptionReturnFailed:return "exception-return-failed";}
 return "unknown";
}
HleRegistrationResult SceHleRegistry::register_function(std::uint32_t lib,std::string name,std::uint16_t version,std::uint32_t nid,FunctionHandler handler){
 if(!handler)return reg_fail(HleRegistryError::InvalidInput,"HLE function handler is empty");
 return register_context_function(lib,std::move(name),version,nid,[handler=std::move(handler)](HleCallContext& c){
  return handler({c.cpu.register_value(0U),c.cpu.register_value(1U),c.cpu.register_value(2U),c.cpu.register_value(3U)},c.memory);
 });
}
HleRegistrationResult SceHleRegistry::register_context_function(std::uint32_t lib,std::string name,std::uint16_t version,std::uint32_t nid,ContextFunctionHandler handler){
 if(!lib||name.empty()||!version||!nid||!handler)return reg_fail(HleRegistryError::InvalidInput,"HLE function requires library identity, version, NID and handler");
 try{
  Key key{lib,std::move(name),version,nid};if(function_tokens_.contains(key))return reg_fail(HleRegistryError::DuplicateFunction,"HLE function already registered");
  if(!next_dispatch_token_||next_dispatch_token_>0x00FFFFFFU)return reg_fail(HleRegistryError::DispatchTokenExhausted,"SVC token space exhausted");
  const auto token=next_dispatch_token_++;const auto [it,inserted]=function_tokens_.emplace(key,token);
  if(!inserted)return reg_fail(HleRegistryError::DuplicateFunction,"Duplicate HLE function");
  try{functions_by_token_.emplace(token,FunctionEntry{std::move(key),std::move(handler)});}catch(...){function_tokens_.erase(it);throw;}
  HleRegistrationResult out;out.dispatch_token=token;return out;
 }catch(const std::bad_alloc&){return reg_fail(HleRegistryError::OutOfMemory,"Host allocation failed registering HLE function");}
 catch(const std::exception& e){return reg_fail(HleRegistryError::InvalidInput,e.what());}
}
HleRegistrationResult SceHleRegistry::register_variable(std::uint32_t lib,std::string name,std::uint16_t version,std::uint32_t nid,std::uint32_t address){
 if(!lib||name.empty()||!version||!nid||!address)return reg_fail(HleRegistryError::InvalidInput,"HLE variable requires identity, version, NID and guest address");
 try{Key key{lib,std::move(name),version,nid};if(variables_.contains(key))return reg_fail(HleRegistryError::DuplicateVariable,"HLE variable already registered");variables_.emplace(std::move(key),address);return {};}
 catch(const std::bad_alloc&){return reg_fail(HleRegistryError::OutOfMemory,"Host allocation failed registering HLE variable");}
 catch(const std::exception& e){return reg_fail(HleRegistryError::InvalidInput,e.what());}
}
std::optional<std::uint32_t> SceHleRegistry::find_function_token(std::uint32_t lib,const std::string& name,std::uint16_t minv,std::uint32_t nid)const noexcept{
 std::optional<std::uint32_t> best;std::uint16_t vbest=0;
 for(const auto& [key,tok]:function_tokens_){const auto& [l,n,v,s]=key;if(l!=lib||n!=name||s!=nid||v<minv)continue;
  if(!best||v>vbest){best=tok;vbest=v;}else if(v==vbest)return std::nullopt;}
 return best;
}
std::optional<std::uint32_t> SceHleRegistry::find_variable_address(std::uint32_t lib,const std::string& name,std::uint16_t minv,std::uint32_t nid)const noexcept{
 std::optional<std::uint32_t> best;std::uint16_t vbest=0;
 for(const auto& [key,addr]:variables_){const auto& [l,n,v,s]=key;if(l!=lib||n!=name||s!=nid||v<minv)continue;
  if(!best||v>vbest){best=addr;vbest=v;}else if(v==vbest)return std::nullopt;}
 return best;
}
HleDispatchResult SceHleRegistry::dispatch(Armv7Cpu& cpu,VirtualMemory& memory,const StepResult& step,std::uint32_t tid,std::uint32_t pid)const{
 if(step.status!=StepStatus::ExceptionTaken||step.exception!=CpuException::SupervisorCall)return disp_fail(HleDispatchError::NotSupervisorCall,"Expected SupervisorCall StepResult");
 if(step.instruction_size!=4U||(step.opcode&0xFF000000U)!=0xEF000000U||cpu.mode()!=CpuMode::Supervisor)
  return disp_fail(HleDispatchError::InvalidTrapInstruction,"Trap must be ARM SVC in Supervisor mode");
 const auto token=step.opcode&0x00FFFFFFU;const auto it=functions_by_token_.find(token);
 if(!token||it==functions_by_token_.end())return disp_fail(HleDispatchError::UnknownDispatchToken,"SVC token is not registered");
 HleCallContext context{cpu,memory,tid,pid};HleDispatchResult out;out.dispatch_token=token;std::int32_t fallback=0;
 try{fallback=it->second.handler(context);}
 catch(const std::exception& e){return disp_fail(HleDispatchError::HandlerFailure,std::string("HLE callback failed: ")+e.what());}
 catch(...){return disp_fail(HleDispatchError::HandlerFailure,"HLE callback threw an unknown exception");}
 const auto low=context.return_value_explicit?context.return_low:static_cast<std::uint32_t>(fallback);
 cpu.set_register(0U,low);if(context.return_value_explicit&&context.return_value_is_64bit)cpu.set_register(1U,context.return_high);
 out.return_value=static_cast<std::int32_t>(low);
 if(!cpu.exception_return())return disp_fail(HleDispatchError::ExceptionReturnFailed,"CPU failed to restore CPSR/LR");
 out.handled=true;return out;
}
} // namespace vitabru::armv7
