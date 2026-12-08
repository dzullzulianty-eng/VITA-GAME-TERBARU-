#include "vitabru/armv7/application.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
using namespace vitabru::armv7;
namespace {
struct Failure:std::runtime_error{using std::runtime_error::runtime_error;};
#define CHECK(x) do{if(!(x))throw Failure(std::string("failed: ")+#x+" line "+std::to_string(__LINE__));}while(false)
void put16(std::vector<std::uint8_t>&b,std::size_t p,std::uint16_t x){b[p]=static_cast<std::uint8_t>(x);b[p+1U]=static_cast<std::uint8_t>(x>>8U);}
void put32(std::vector<std::uint8_t>&b,std::size_t p,std::uint32_t x){for(unsigned i=0;i<4U;++i)b[p+i]=static_cast<std::uint8_t>(x>>(i*8U));}
struct Entry{std::string key,value;};
std::vector<std::uint8_t> sfo(const std::vector<Entry>&entries){
 constexpr std::size_t h=20U,r=16U;const std::size_t ko=h+entries.size()*r;
 std::vector<std::uint8_t>keys,data;std::vector<std::uint16_t>ki;std::vector<std::uint32_t>di;
 for(const auto&e:entries){ki.push_back(static_cast<std::uint16_t>(keys.size()));keys.insert(keys.end(),e.key.begin(),e.key.end());keys.push_back(0U);
  di.push_back(static_cast<std::uint32_t>(data.size()));data.insert(data.end(),e.value.begin(),e.value.end());data.push_back(0U);while(data.size()%4U)data.push_back(0U);}
 const auto d=ko+keys.size();std::vector<std::uint8_t>b(d+data.size(),0U);
 b[0]=0;b[1]='P';b[2]='S';b[3]='F';put32(b,4,0x101U);put32(b,8,static_cast<std::uint32_t>(ko));put32(b,12,static_cast<std::uint32_t>(d));put32(b,16,static_cast<std::uint32_t>(entries.size()));
 for(std::size_t i=0;i<entries.size();++i){const auto p=h+i*r;put16(b,p,ki[i]);put16(b,p+2,0x204U);
  put32(b,p+4,static_cast<std::uint32_t>(entries[i].value.size()+1U));put32(b,p+8,static_cast<std::uint32_t>(entries[i].value.size()+1U));put32(b,p+12,di[i]);}
 std::copy(keys.begin(),keys.end(),b.begin()+static_cast<std::ptrdiff_t>(ko));std::copy(data.begin(),data.end(),b.begin()+static_cast<std::ptrdiff_t>(d));return b;
}
std::vector<Entry> base(){return {{"TITLE","Vita Homebrew Fixture"},{"TITLE_ID","VBRU00001"},{"CATEGORY","gd"},{"APP_VER","01.00"}};}
void write_file(const std::filesystem::path&p,const std::vector<std::uint8_t>&b){std::filesystem::create_directories(p.parent_path());std::ofstream f(p,std::ios::binary);f.write(reinterpret_cast<const char*>(b.data()),static_cast<std::streamsize>(b.size()));if(!f)throw Failure("fixture write failed");}
void valid_metadata(){auto r=VitaApplicationDiscovery::parse_param_sfo(sfo(base()));CHECK(r);CHECK(r.application.title=="Vita Homebrew Fixture");CHECK(r.application.title_id=="VBRU00001");CHECK(r.application.category=="gd");CHECK(r.application.app_version=="01.00");CHECK(r.application.boot_file=="eboot.bin");CHECK(!r.application.boot_file_was_declared);}
void declared_boot_and_bad_title(){auto e=base();e.push_back({"BOOT_FILE","bin/test.elf"});auto r=VitaApplicationDiscovery::parse_param_sfo(sfo(e));CHECK(r);CHECK(r.application.boot_file=="bin/test.elf");CHECK(r.application.boot_file_was_declared);e[1].value="../BAD00001";r=VitaApplicationDiscovery::parse_param_sfo(sfo(e));CHECK(r.error==ApplicationError::InvalidTitleId);}
void truncated_header_and_table(){const std::array<std::uint8_t,5U>b{0U,'P','S','F',1U};CHECK(VitaApplicationDiscovery::parse_param_sfo(b).error==ApplicationError::InvalidPsfHeader);auto x=sfo(base());put32(x,16U,0xFFFFFFFFU);CHECK(VitaApplicationDiscovery::parse_param_sfo(x).error==ApplicationError::InvalidPsfTable);}
void duplicate_and_traversal(){auto e=base();e.push_back({"TITLE","other"});CHECK(VitaApplicationDiscovery::parse_param_sfo(sfo(e)).error==ApplicationError::InvalidPsfEntry);e=base();e.push_back({"BOOT_FILE","../escape.elf"});CHECK(VitaApplicationDiscovery::parse_param_sfo(sfo(e)).error==ApplicationError::InvalidBootPath);}
void discover_directory(){const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();const auto root=std::filesystem::temp_directory_path()/("vitabru-app-"+std::to_string(stamp));std::filesystem::create_directories(root/"sce_sys");write_file(root/"sce_sys"/"param.sfo",sfo(base()));write_file(root/"eboot.bin",{0x7F,'E','L','F'});auto r=VitaApplicationDiscovery::discover(root);CHECK(r);CHECK(r.application.title_id=="VBRU00001");CHECK(r.application.executable_path.filename()=="eboot.bin");CHECK(r.application.executable_size==4U);std::filesystem::remove_all(root);}
void reject_escape_before_filesystem_probe(){const auto stamp=std::chrono::steady_clock::now().time_since_epoch().count();const auto root=std::filesystem::temp_directory_path()/("vitabru-app-bad-"+std::to_string(stamp));std::filesystem::create_directories(root/"sce_sys");auto e=base();e.push_back({"BOOT_FILE","../outside.elf"});write_file(root/"sce_sys"/"param.sfo",sfo(e));CHECK(VitaApplicationDiscovery::discover(root).error==ApplicationError::InvalidBootPath);std::filesystem::remove_all(root);}
}
int main(){
 const std::vector<std::pair<const char*,void(*)()>> tests{
  {"valid PARAM.SFO",valid_metadata},
  {"BOOT_FILE and TITLE_ID",declared_boot_and_bad_title},
  {"truncated PSF",truncated_header_and_table},
  {"duplicate key/path traversal",duplicate_and_traversal},
  {"extracted application discovery",discover_directory},
  {"filesystem escape rejected",reject_escape_before_filesystem_probe}
 };
 unsigned passed=0;
 for(const auto& [name,test]:tests){
  try{
   test();++passed;std::cout<<"[PASS] "<<name<<'\n';
  }catch(const std::exception& error){
   std::cerr<<"[FAIL] "<<name<<": "<<error.what()<<'\n';
   return 1;
  }
 }
 std::cout<<passed<<"/"<<tests.size()<<" tests passed\n";
 return 0;
}
