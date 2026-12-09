#include "vitabru/armv7/game_boot.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <zlib.h>
using namespace vitabru::armv7;
namespace {
struct Failure:std::runtime_error{using std::runtime_error::runtime_error;};
#define CHECK(x) do{if(!(x))throw Failure(std::string("failed: ")+#x+" line "+std::to_string(__LINE__));}while(false)
void put16(std::vector<std::uint8_t>&b,std::size_t p,std::uint16_t x){b[p]=static_cast<std::uint8_t>(x);b[p+1U]=static_cast<std::uint8_t>(x>>8U);}
void put32(std::vector<std::uint8_t>&b,std::size_t p,std::uint32_t x){for(unsigned i=0;i<4U;++i)b[p+i]=static_cast<std::uint8_t>(x>>(i*8U));}
struct SfoEntry{std::string key,value;};
std::vector<std::uint8_t> make_sfo(){
 const std::vector<SfoEntry> entries{{"TITLE","Vita Boot Test"},{"TITLE_ID","VBRU00042"},{"CATEGORY","gd"}};
 constexpr std::size_t header=20U,index=16U;const std::size_t keyoff=header+entries.size()*index;
 std::vector<std::uint8_t>keys,data;std::vector<std::uint16_t>ki;std::vector<std::uint32_t>di;
 for(const auto&e:entries){ki.push_back(static_cast<std::uint16_t>(keys.size()));keys.insert(keys.end(),e.key.begin(),e.key.end());keys.push_back(0U);di.push_back(static_cast<std::uint32_t>(data.size()));data.insert(data.end(),e.value.begin(),e.value.end());data.push_back(0U);while(data.size()%4U)data.push_back(0U);}
 const std::size_t dataoff=keyoff+keys.size();std::vector<std::uint8_t>b(dataoff+data.size(),0U);
 b[0]=0;b[1]='P';b[2]='S';b[3]='F';put32(b,4,0x101U);put32(b,8,static_cast<std::uint32_t>(keyoff));put32(b,12,static_cast<std::uint32_t>(dataoff));put32(b,16,static_cast<std::uint32_t>(entries.size()));
 for(std::size_t i=0;i<entries.size();++i){const auto p=header+i*index;put16(b,p,ki[i]);put16(b,p+2,0x204U);put32(b,p+4,static_cast<std::uint32_t>(entries[i].value.size()+1U));put32(b,p+8,static_cast<std::uint32_t>(entries[i].value.size()+1U));put32(b,p+12,di[i]);}
 std::copy(keys.begin(),keys.end(),b.begin()+static_cast<std::ptrdiff_t>(keyoff));std::copy(data.begin(),data.end(),b.begin()+static_cast<std::ptrdiff_t>(dataoff));return b;
}
void elf_header(std::vector<std::uint8_t>&b,std::uint32_t entry,std::uint16_t phnum){
 b[0]=0x7F;b[1]='E';b[2]='L';b[3]='F';b[4]=1;b[5]=1;b[6]=1;
 put16(b,0x10,2);put16(b,0x12,40);put32(b,0x14,1);put32(b,0x18,entry);put32(b,0x1C,52);
 put32(b,0x24,0x05000000U);put16(b,0x28,52);put16(b,0x2A,32);put16(b,0x2C,phnum);
}
std::vector<std::uint8_t> make_guest_elf(std::uint32_t svc_token,bool exception=false){
 std::vector<std::uint8_t>b(0x1020U,0U);constexpr std::uint32_t entry=0x81000000U;
 elf_header(b,entry,1U);
 put32(b,52,1U);put32(b,56,0x1000U);put32(b,60,entry);put32(b,64,entry);
 put32(b,68,0x20U);put32(b,72,0x60U);put32(b,76,5U);put32(b,80,0x1000U);
 if(exception){put32(b,0x1000U,0xE7F000F0U);return b;}
 put32(b,0x1000U,0xE1A0400EU);      // MOV R4,LR: preserve process return sentinel
 put32(b,0x1004U,0xEB000003U);      // BL entry+0x18: guest HLE-call subroutine
 put32(b,0x1008U,0xE1A01000U);      // MOV R1,R0: preserve HLE return value
 put32(b,0x100CU,0xE3A0002AU);      // MOV R0,#42: process exit code
 put32(b,0x1010U,0xE1A0E004U);      // MOV LR,R4: restore original return sentinel
 put32(b,0x1014U,0xE12FFF1EU);      // BX LR: return to the boot trampoline
 put32(b,0x1018U,0xEF000000U|svc_token); // ARM SVC handled by the registered test HLE
 put32(b,0x101CU,0xE1A0F00EU);      // MOV PC,LR: return from the guest subroutine
 return b;
}
void write_file(const std::filesystem::path&p,const std::vector<std::uint8_t>&bytes){
 std::filesystem::create_directories(p.parent_path());std::ofstream f(p,std::ios::binary);
 f.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));if(!f)throw Failure("fixture write failed");
}
struct ArchiveFile { std::string name; std::vector<std::uint8_t> bytes; };
void append16(std::vector<std::uint8_t>&b,std::uint16_t v){const auto p=b.size();b.resize(p+2U);put16(b,p,v);}
void append32(std::vector<std::uint8_t>&b,std::uint32_t v){const auto p=b.size();b.resize(p+4U);put32(b,p,v);}
std::vector<std::uint8_t> make_stored_zip(const std::vector<ArchiveFile>&files){
 struct Record{ArchiveFile file;std::uint32_t crc{},offset{};};
 std::vector<Record> records;std::vector<std::uint8_t> out;
 for(const auto& file:files){
  Record r;r.file=file;r.offset=static_cast<std::uint32_t>(out.size());
  r.crc=static_cast<std::uint32_t>(::crc32(0L,file.bytes.data(),static_cast<uInt>(file.bytes.size())));
  append32(out,0x04034B50U);append16(out,20U);append16(out,0x0800U);append16(out,0U);
  append16(out,0U);append16(out,0U);append32(out,r.crc);
  append32(out,static_cast<std::uint32_t>(file.bytes.size()));
  append32(out,static_cast<std::uint32_t>(file.bytes.size()));
  append16(out,static_cast<std::uint16_t>(file.name.size()));append16(out,0U);
  out.insert(out.end(),file.name.begin(),file.name.end());
  out.insert(out.end(),file.bytes.begin(),file.bytes.end());records.push_back(std::move(r));
 }
 const std::uint32_t central_offset=static_cast<std::uint32_t>(out.size());
 for(const auto&r:records){
  append32(out,0x02014B50U);append16(out,static_cast<std::uint16_t>((3U<<8U)|20U));
  append16(out,20U);append16(out,0x0800U);append16(out,0U);
  append16(out,0U);append16(out,0U);append32(out,r.crc);
  append32(out,static_cast<std::uint32_t>(r.file.bytes.size()));
  append32(out,static_cast<std::uint32_t>(r.file.bytes.size()));
  append16(out,static_cast<std::uint16_t>(r.file.name.size()));
  append16(out,0U);append16(out,0U);append16(out,0U);append16(out,0U);
  append32(out,static_cast<std::uint32_t>(0100644U<<16U));append32(out,r.offset);
  out.insert(out.end(),r.file.name.begin(),r.file.name.end());
 }
 const std::uint32_t central_size=static_cast<std::uint32_t>(out.size())-central_offset;
 append32(out,0x06054B50U);append16(out,0U);append16(out,0U);
 append16(out,static_cast<std::uint16_t>(records.size()));
 append16(out,static_cast<std::uint16_t>(records.size()));
 append32(out,central_size);append32(out,central_offset);append16(out,0U);
 return out;
}
struct AppFixture{
 std::filesystem::path root;
 explicit AppFixture(const std::vector<std::uint8_t>&elf){
  const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();
  root=std::filesystem::temp_directory_path()/("vitabru-boot-"+std::to_string(stamp));
  std::filesystem::create_directories(root/"sce_sys");write_file(root/"sce_sys"/"param.sfo",make_sfo());write_file(root/"eboot.bin",elf);
 }
 ~AppFixture(){std::error_code ec;std::filesystem::remove_all(root,ec);}
};
GameBootConfig config(bool collide_stack=false){
 GameBootConfig c;c.loader.physical_pool_base=0x50000000U;c.loader.physical_pool_size=0x10000U;
 c.stack_physical_base=collide_stack?0x50000000U:0x60000000U;c.stack_physical_size=0x10000U;
 c.stack_virtual_base=0x83000000U;c.stack_virtual_size=0x10000U;
 c.main_stack_size=0x4000U;c.guest_instruction_budget=200U;return c;
}
void test_homebrew_elf_boot_runs_guest_hle_and_exit(){
 PhysicalMemory physical;VirtualMemory vm(physical);SceHleRegistry hle;
 std::uint32_t observed_tid=0,observed_pid=0;
 const auto reg=hle.register_context_function(0x1111U,"VitaBruBootTest",1U,0x2222U,
  [&](HleCallContext&ctx){observed_tid=ctx.thread_id;observed_pid=ctx.process_id;return 77;});
 CHECK(reg);
 AppFixture app(make_guest_elf(reg.dispatch_token));
 GameBootPipeline boot(physical,vm,hle);
 const auto result=boot.boot(app.root,config());
 CHECK(result);CHECK(result.stage==BootStage::Exited);CHECK(result.exit_code==42U);
 CHECK(result.process_id!=0U);CHECK(result.main_thread_id!=0U);CHECK(result.guest_instructions>=5U);
 CHECK(observed_tid==result.main_thread_id);CHECK(observed_pid==result.process_id);
 const auto process=boot.process_info(result.process_id);CHECK(process);
 CHECK(process->state==KernelProcessState::Exited);CHECK(process->exit_code==42);
 const auto& diagnostics=boot.diagnostics();
 CHECK(std::any_of(diagnostics.begin(),diagnostics.end(),[](const BootDiagnostic& item){
  return item.message.find("PT_LOAD guest=")!=std::string::npos&&item.guest_address==0x81000000U;
 }));
 CHECK(std::any_of(diagnostics.begin(),diagnostics.end(),[](const BootDiagnostic& item){
  return item.message.find("Created main thread id=")!=std::string::npos&&item.guest_address==0x83000000U;
 }));
 CHECK(std::any_of(diagnostics.begin(),diagnostics.end(),[](const BootDiagnostic& item){
  return item.message.find("Verified firmware HLE catalogue 3.60")!=std::string::npos;
 }));
 CHECK(process->title_id=="VBRU00042");CHECK(!process->address_space_isolated);
 CHECK(physical.region_count()==0U);CHECK(vm.mapping_count()==0U);
}
void test_stack_conflict_rolls_back_and_pipeline_can_retry(){
 PhysicalMemory physical;VirtualMemory vm(physical);SceHleRegistry hle;
 const auto reg=hle.register_function(0x1111U,"Fixture",1U,0x2222U,
  [](const std::array<std::uint32_t,4U>&,VirtualMemory&){return 77;});
 CHECK(reg);
 AppFixture app(make_guest_elf(reg.dispatch_token));
 GameBootPipeline boot(physical,vm,hle);
 const auto failed=boot.boot(app.root,config(true));
 CHECK(!failed);CHECK(failed.stage==BootStage::Faulted);CHECK(failed.rollback_complete);
 CHECK(physical.region_count()==0U);CHECK(vm.mapping_count()==0U);
 CHECK(boot.reset());
 const auto succeeded=boot.boot(app.root,config(false));
 CHECK(succeeded);CHECK(succeeded.exit_code==42U);
 CHECK(physical.region_count()==0U);CHECK(vm.mapping_count()==0U);
}
void test_guest_exception_faults_and_rolls_back(){
 PhysicalMemory physical;VirtualMemory vm(physical);SceHleRegistry hle;
 AppFixture app(make_guest_elf(0U,true));
 GameBootPipeline boot(physical,vm,hle);
 const auto result=boot.boot(app.root,config());
 CHECK(!result);CHECK(result.error==BootError::GuestExecutionFailure);
 CHECK(result.stage==BootStage::Faulted);CHECK(result.rollback_complete);
 CHECK(physical.region_count()==0U);CHECK(vm.mapping_count()==0U);
}

void test_guest_module_entry_trampoline_runs_cpu_instructions(){
 PhysicalMemory physical;VirtualMemory vm(physical);SceHleRegistry hle;
 physical.add_region(0x30000000U,0x3000U,PhysicalMemoryKind::MainRam,
                     PhysicalMemory::ReadWriteExecute,"module entry fixture");
 vm.map(0x81000000U,0x30000000U,0x3000U,PagePermissions{true,true,true,true});
 vm.write32(0x81000100U,0xE3A00000U,MemoryPrivilege::Kernel); // MOV R0,#0
 vm.write32(0x81000104U,0xE12FFF1EU,MemoryPrivilege::Kernel); // BX LR
 KernelThreadManager threads(vm,hle);
 const auto thread=threads.create(7U,"module-init-caller",0x81000100U,0x81002000U,0x1000U);
 CHECK(thread);
 const auto invoked=threads.invoke_guest_entry(thread.thread_id,0x81000100U,false,0U,0U,8U);
 CHECK(invoked);CHECK(invoked.returned);CHECK(invoked.return_value==0U);
 CHECK(invoked.instructions_executed==2U);
 CHECK(threads.find(thread.thread_id)->state==KernelThreadState::Ready);
}

void test_zip_archive_import_hands_off_to_existing_boot_pipeline(){
 PhysicalMemory physical;VirtualMemory vm(physical);SceHleRegistry hle;
 const auto reg=hle.register_context_function(0x1111U,"ArchiveBootTest",1U,0x2222U,
  [](HleCallContext&){return 77;});
 CHECK(reg);
 const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();
 const auto root=std::filesystem::temp_directory_path()/("vitabru-archive-boot-"+std::to_string(stamp));
 std::filesystem::create_directories(root);
 const auto archive=root/"owned-homebrew.zip";
 write_file(archive,make_stored_zip({
  {"Bundle/sce_sys/param.sfo",make_sfo()},
  {"Bundle/eboot.bin",make_guest_elf(reg.dispatch_token)}
 }));
 GameBootPipeline pipeline(physical,vm,hle);
 const auto result=pipeline.boot_archive(archive,root/"installed",config());
 CHECK(result);
 CHECK(result.installation.application.title_id=="VBRU00042");
 CHECK(result.boot.stage==BootStage::Exited);
 CHECK(result.boot.exit_code==42U);
 CHECK(std::filesystem::is_regular_file(result.installation.application.executable_path));
 CHECK(physical.region_count()==0U);CHECK(vm.mapping_count()==0U);
 std::error_code ignored;std::filesystem::remove_all(root,ignored);
}

void test_illegal_new_boot_without_reset_is_rejected(){
 PhysicalMemory physical;VirtualMemory vm(physical);SceHleRegistry hle;
 GameBootPipeline boot(physical,vm,hle);
 AppFixture app(make_guest_elf(0U,true));
 const auto failed=boot.boot(app.root,config());
 CHECK(!failed);CHECK(boot.stage()==BootStage::Faulted);
 const auto second=boot.boot(app.root,config());
 CHECK(second.error==BootError::InvalidState);
}
}
int main(){
 const std::vector<std::pair<const char*,void(*)()>> tests{
  {"homebrew ELF guest boot/HLE/exit",test_homebrew_elf_boot_runs_guest_hle_and_exit},
  {"boot rollback and retry",test_stack_conflict_rolls_back_and_pipeline_can_retry},
  {"guest exception rollback",test_guest_exception_faults_and_rolls_back},
  {"ZIP archive import and boot pipeline handoff",test_zip_archive_import_hands_off_to_existing_boot_pipeline},
  {"illegal repeated boot transition",test_illegal_new_boot_without_reset_is_rejected},
  {"guest module entry trampoline",test_guest_module_entry_trampoline_runs_cpu_instructions}
 };
 unsigned passed=0;
 for(const auto&[name,test]:tests){try{test();++passed;std::cout<<"[PASS] "<<name<<'\n';}
 catch(const std::exception&e){std::cerr<<"[FAIL] "<<name<<": "<<e.what()<<'\n';return 1;}}
 std::cout<<passed<<"/"<<tests.size()<<" tests passed\n";return 0;
}
