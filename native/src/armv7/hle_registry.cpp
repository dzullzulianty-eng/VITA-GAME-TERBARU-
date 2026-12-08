#include "vitabru/armv7/hle_registry.hpp"
#include <new>
#include <utility>
namespace vitabru::armv7 {
namespace {
HleRegistrationResult reg_fail(HleRegistryError e,std::string m){HleRegistrationResult r;r.error=e;r.message=std::move(m);return r;}
HleDispatchResult disp_fail(HleDispatchError e,std::string m){HleDispatchResult r;r.error=e;r.message=std::move(m);return r;}
}
const char* hle_registry_error_name(HleRegistryError e) noexcept {
 switch(e){case HleRegistryError::None:return "none";case HleRegistryError::InvalidInput:return "invalid-input";case HleRegistryError::DuplicateFunction:return "duplicate-function";case HleRegistryError::DuplicateVariable:return "duplicate-variable";case HleRegistryError::DispatchTokenExhausted:return "dispatch-token-exhausted";case HleRegistryError::OutOfMemory:return "out-of-memory";} return "unknown";
}
const char* hle_dispatch_error_name(HleDispatchError e) noexcept {
 switch(e){case HleDispatchError::None:return "none";case HleDispatchError::NotSupervisorCall:return "not-supervisor-call";case HleDispatchError::InvalidTrapInstruction:return "invalid-trap-instruction";case HleDispatchError::UnknownDispatchToken:return "unknown-dispatch-token";case HleDispatchError::HandlerFailure:return "handler-failure";case HleDispatchError::ExceptionReturnFailed:return "exception-return-failed";} return "unknown";
}
HleRegistrationResult SceHleRegistry::register_function(std::uint32_t lib,std::string name,std::uint16_t version,std::uint32_t nid,FunctionHandler handler){
 if(!lib||name.empty()||!version||!nid||!handler)return reg_fail(HleRegistryError::InvalidInput,"HLE function requires library identity, version, NID and handler");
 try{
  Key key{lib,std::move(name),version,nid};if(function_tokens_.contains(key))return reg_fail(HleRegistryError::DuplicateFunction,"HLE function already registered");
  if(!next_dispatch_token_||next_dispatch_token_>0x00FFFFFFU)return reg_fail(HleRegistryError::DispatchTokenExhausted,"SVC token space exhausted");
  const auto token=next_dispatch_token_++;
  const auto [it,inserted]=function_tokens_.emplace(key,token);if(!inserted)return reg_fail(HleRegistryError::DuplicateFunction,"Duplicate HLE function");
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
 std::optional<std::uint32_t> best;std::uint16_t vbest=0;for(const auto& [key,tok]:function_tokens_){const auto& [l,n,v,s]=key;if(l!=lib||n!=name||s!=nid||v<minv)continue;if(!best||v>vbest){best=tok;vbest=v;}else if(v==vbest)return std::nullopt;}return best;
}
std::optional<std::uint32_t> SceHleRegistry::find_variable_address(std::uint32_t lib,const std::string& name,std::uint16_t minv,std::uint32_t nid)const noexcept{
 std::optional<std::uint32_t> best;std::uint16_t vbest=0;for(const auto& [key,addr]:variables_){const auto& [l,n,v,s]=key;if(l!=lib||n!=name||s!=nid||v<minv)continue;if(!best||v>vbest){best=addr;vbest=v;}else if(v==vbest)return std::nullopt;}return best;
}
HleDispatchResult SceHleRegistry::dispatch(Armv7Cpu& cpu,VirtualMemory& memory,const StepResult& step) const{
 if(step.status!=StepStatus::ExceptionTaken||step.exception!=CpuException::SupervisorCall)return disp_fail(HleDispatchError::NotSupervisorCall,"Expected SupervisorCall StepResult");
 if(step.instruction_size!=4U||(step.opcode&0xFF000000U)!=0xEF000000U||cpu.mode()!=CpuMode::Supervisor)return disp_fail(HleDispatchError::InvalidTrapInstruction,"Trap must be ARM SVC in Supervisor mode");
 const auto token=step.opcode&0x00FFFFFFU;const auto it=functions_by_token_.find(token);if(!token||it==functions_by_token_.end())return disp_fail(HleDispatchError::UnknownDispatchToken,"SVC token is not registered");
 const std::array<std::uint32_t,4U> args{cpu.register_value(0),cpu.register_value(1),cpu.register_value(2),cpu.register_value(3)};
 HleDispatchResult out;out.dispatch_token=token;
 try{
  out.return_value=it->second.handler(args,memory);
 }catch(const std::exception& e){
  return disp_fail(HleDispatchError::HandlerFailure,std::string("HLE callback failed: ")+e.what());
 }catch(...){
  return disp_fail(HleDispatchError::HandlerFailure,"HLE callback threw an unknown exception");
 }
 cpu.set_register(0,static_cast<std::uint32_t>(out.return_value));
 if(!cpu.exception_return())
  return disp_fail(HleDispatchError::ExceptionReturnFailed,"CPU failed to restore CPSR/LR");
 out.handled=true;
 return out;
}
} // namespace vitabru::armv7
