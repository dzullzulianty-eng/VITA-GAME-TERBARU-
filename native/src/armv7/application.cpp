#include "vitabru/armv7/application.hpp"
#include <algorithm>
#include <fstream>
#include <limits>
#include <map>
#include <system_error>
#include <utility>
#include <vector>
namespace vitabru::armv7 {
namespace {
constexpr std::size_t kHeader=20U,kIndex=16U;
constexpr std::uint32_t kVersion=0x00000101U;
constexpr std::uint16_t kUtf8=0x0204U;
struct Failure{ApplicationError error;std::string message;};
struct Value{std::uint16_t format{};std::vector<std::uint8_t> bytes{};};
std::uint16_t u16(std::span<const std::uint8_t>b,std::size_t p){
 return static_cast<std::uint16_t>(b[p])|
  static_cast<std::uint16_t>(static_cast<std::uint16_t>(b[p+1U])<<8U);
}
std::uint32_t u32(std::span<const std::uint8_t>b,std::size_t p){
 return static_cast<std::uint32_t>(b[p])|(static_cast<std::uint32_t>(b[p+1U])<<8U)|
  (static_cast<std::uint32_t>(b[p+2U])<<16U)|(static_cast<std::uint32_t>(b[p+3U])<<24U);
}
bool range(std::uint64_t p,std::uint64_t n,std::size_t total)noexcept{
 return p<=total&&n<=static_cast<std::uint64_t>(total)-p;
}
bool utf8(std::span<const std::uint8_t>b)noexcept{
 std::size_t i=0;
 while(i<b.size()){
  const auto c=b[i];if(c<=0x7FU){++i;continue;}
  std::size_t n=0;std::uint32_t cp=0;
  if(c>=0xC2U&&c<=0xDFU){n=2;cp=c&0x1FU;}
  else if(c>=0xE0U&&c<=0xEFU){n=3;cp=c&0x0FU;}
  else if(c>=0xF0U&&c<=0xF4U){n=4;cp=c&7U;}
  else return false;
  if(n>b.size()-i)return false;
  for(std::size_t j=1;j<n;++j){const auto x=b[i+j];if((x&0xC0U)!=0x80U)return false;cp=(cp<<6U)|(x&0x3FU);}
  if((n==2&&cp<0x80U)||(n==3&&cp<0x800U)||(n==4&&cp<0x10000U)||
     cp>0x10FFFFU||(cp>=0xD800U&&cp<=0xDFFFU))return false;
  i+=n;
 }
 return true;
}
bool valid_title_id(const std::string&s)noexcept{
 if(s.size()!=9U)return false;
 for(std::size_t i=0;i<4U;++i){const unsigned char c=s[i];if(!((c>='A'&&c<='Z')||(c>='0'&&c<='9')))return false;}
 for(std::size_t i=4;i<9U;++i){const unsigned char c=s[i];if(c<'0'||c>'9')return false;}
 return true;
}
bool safe_boot_path(const std::string&s){
 if(s.empty()||s.size()>1024U||s.front()=='/'||s.front()=='\\'||s.find(':')!=s.npos||s.find('\\')!=s.npos)return false;
 const std::filesystem::path p(s);if(p.is_absolute()||p.has_root_name()||p.has_root_directory())return false;
 for(const auto& part:p)if(part==".."||part=="."||part.empty())return false;
 return true;
}
bool within(const std::filesystem::path&r,const std::filesystem::path&p){
 auto a=r.begin(),b=p.begin();for(;a!=r.end();++a,++b)if(b==p.end()||*a!=*b)return false;return true;
}
ApplicationDiscoveryResult fail(ApplicationError e,std::string m){
 ApplicationDiscoveryResult r;r.error=e;r.message=std::move(m);return r;
}
std::string read_string(const Value&v,const ApplicationDiscoveryConfig&c,const char*key){
 if(v.format!=kUtf8)throw Failure{ApplicationError::UnsupportedPsfValue,std::string("PARAM.SFO key ")+key+" is not UTF-8"};
 if(v.bytes.empty()||v.bytes.size()>c.maximum_string_bytes)
  throw Failure{ApplicationError::InvalidPsfEntry,std::string("Invalid string length for ")+key};
 const auto z=std::find(v.bytes.begin(),v.bytes.end(),0U);
 if(!std::all_of(z,v.bytes.end(),[](std::uint8_t x){return x==0U;}))
  throw Failure{ApplicationError::InvalidPsfEntry,std::string("Data after string terminator for ")+key};
 const std::span<const std::uint8_t> text(v.bytes.data(),static_cast<std::size_t>(z-v.bytes.begin()));
 if(text.empty()||!utf8(text))throw Failure{ApplicationError::InvalidPsfEntry,std::string("Empty or invalid UTF-8 value for ")+key};
 return {reinterpret_cast<const char*>(text.data()),text.size()};
}
} // namespace
const char* application_error_name(ApplicationError e)noexcept{
 switch(e){
 case ApplicationError::None:return "none";
 case ApplicationError::InvalidRoot:return "invalid-application-root";
 case ApplicationError::MissingMetadata:return "missing-param-sfo";
 case ApplicationError::MetadataFileTooLarge:return "param-sfo-too-large";
 case ApplicationError::MetadataReadFailure:return "param-sfo-read-failure";
 case ApplicationError::InvalidPsfHeader:return "invalid-psf-header";
 case ApplicationError::UnsupportedPsfVersion:return "unsupported-psf-version";
 case ApplicationError::InvalidPsfTable:return "invalid-psf-table";
 case ApplicationError::InvalidPsfEntry:return "invalid-psf-entry";
 case ApplicationError::UnsupportedPsfValue:return "unsupported-psf-value";
 case ApplicationError::MissingTitle:return "missing-title";
 case ApplicationError::InvalidTitleId:return "invalid-title-id";
 case ApplicationError::MissingCategory:return "missing-category";
 case ApplicationError::InvalidBootPath:return "invalid-boot-file-path";
 case ApplicationError::MissingExecutable:return "missing-executable";
 case ApplicationError::ExecutableTooLarge:return "executable-too-large";
 case ApplicationError::ExecutableNotRegular:return "executable-not-regular";
 case ApplicationError::PathEscapesApplicationRoot:return "path-escapes-application-root";
 case ApplicationError::IoFailure:return "application-io-failure";
 }return "unknown";
}
ApplicationDiscoveryResult VitaApplicationDiscovery::parse_param_sfo(
 std::span<const std::uint8_t>b,ApplicationDiscoveryConfig c){
 if(c.maximum_metadata_bytes<kHeader||!c.maximum_entries||!c.maximum_key_bytes||!c.maximum_string_bytes)
  return fail(ApplicationError::InvalidPsfTable,"PARAM.SFO parser limits are invalid");
 if(b.size()<kHeader||b[0]!=0U||b[1]!='P'||b[2]!='S'||b[3]!='F')
  return fail(ApplicationError::InvalidPsfHeader,"Missing PSF magic or truncated PARAM.SFO header");
 if(b.size()>c.maximum_metadata_bytes)return fail(ApplicationError::MetadataFileTooLarge,"PARAM.SFO exceeds its size limit");
 try{
  const auto version=u32(b,4U),keyoff=u32(b,8U),dataoff=u32(b,12U),count=u32(b,16U);
  if(version!=kVersion)return fail(ApplicationError::UnsupportedPsfVersion,"Only PSF version 0x00000101 is supported");
  if(!count||count>c.maximum_entries)return fail(ApplicationError::InvalidPsfTable,"PARAM.SFO entry count is invalid");
  const std::uint64_t index_bytes=static_cast<std::uint64_t>(count)*kIndex;
  const std::uint64_t index_end=kHeader+index_bytes;
  if(!range(kHeader,index_bytes,b.size())||keyoff<index_end||keyoff>=dataoff||dataoff>b.size())
   return fail(ApplicationError::InvalidPsfTable,"PARAM.SFO index/key/data table offsets are invalid");
  std::map<std::string,Value> values;
  for(std::uint32_t i=0;i<count;++i){
   const std::size_t rec=kHeader+static_cast<std::size_t>(i)*kIndex;
   const auto keyrel=u16(b,rec),format=u16(b,rec+2U);
   const auto length=u32(b,rec+4U),maximum=u32(b,rec+8U),datarel=u32(b,rec+12U);
   if(length>maximum||!range(static_cast<std::uint64_t>(dataoff)+datarel,length,b.size()))
    return fail(ApplicationError::InvalidPsfEntry,"PARAM.SFO data length or data offset is invalid");
   const std::uint64_t keypos=static_cast<std::uint64_t>(keyoff)+keyrel;
   if(keypos>=dataoff)return fail(ApplicationError::InvalidPsfEntry,"PARAM.SFO key offset is outside the key table");
   const std::size_t start=static_cast<std::size_t>(keypos);
   const std::size_t scan=std::min(static_cast<std::size_t>(dataoff)-start,c.maximum_key_bytes+1U);
   const auto first=b.begin()+static_cast<std::ptrdiff_t>(start);
   const auto last=first+static_cast<std::ptrdiff_t>(scan);
   const auto zero=std::find(first,last,0U);
   if(zero==last||zero==first)return fail(ApplicationError::InvalidPsfEntry,"PARAM.SFO key is empty, unterminated or too long");
   const std::string key(reinterpret_cast<const char*>(&*first),static_cast<std::size_t>(zero-first));
   if(!std::all_of(key.begin(),key.end(),[](unsigned char x){return x>=0x21U&&x<=0x7EU;}))
    return fail(ApplicationError::InvalidPsfEntry,"PARAM.SFO key contains non-printable/non-ASCII data");
   const std::size_t value_start=static_cast<std::size_t>(dataoff)+datarel;
   Value value;value.format=format;
   value.bytes.assign(b.begin()+static_cast<std::ptrdiff_t>(value_start),
                      b.begin()+static_cast<std::ptrdiff_t>(value_start+length));
   if(!values.emplace(key,std::move(value)).second)
    return fail(ApplicationError::InvalidPsfEntry,"Duplicate PARAM.SFO key: "+key);
  }
  VitaApplicationMetadata app;
  const auto field=[&](const char*key,std::string&out,bool required,ApplicationError missing){
   const auto it=values.find(key);if(it==values.end()){if(required)throw Failure{missing,std::string("Missing PARAM.SFO key ")+key};return;}
   out=read_string(it->second,c,key);
  };
  field("TITLE",app.title,true,ApplicationError::MissingTitle);
  field("TITLE_ID",app.title_id,true,ApplicationError::InvalidTitleId);
  field("CATEGORY",app.category,true,ApplicationError::MissingCategory);
  field("APP_VER",app.app_version,false,ApplicationError::MissingCategory);
  const auto boot=values.find("BOOT_FILE");
  if(boot!=values.end()){app.boot_file=read_string(boot->second,c,"BOOT_FILE");app.boot_file_was_declared=true;}
  if(!valid_title_id(app.title_id))return fail(ApplicationError::InvalidTitleId,"TITLE_ID must be four ASCII alphanumeric characters followed by five digits");
  if(app.category.empty()||app.category.size()>16U)return fail(ApplicationError::MissingCategory,"CATEGORY is empty or too long");
  if(!safe_boot_path(app.boot_file))return fail(ApplicationError::InvalidBootPath,"BOOT_FILE is not a safe relative application path");
  ApplicationDiscoveryResult out;out.application=std::move(app);return out;
 }catch(const Failure&e){return fail(e.error,e.message);}
 catch(const std::bad_alloc&){return fail(ApplicationError::MetadataFileTooLarge,"Host allocation failed parsing bounded PARAM.SFO");}
}
ApplicationDiscoveryResult VitaApplicationDiscovery::discover(
 const std::filesystem::path& directory,ApplicationDiscoveryConfig c){
 try{
  std::error_code ec;
  const auto root=std::filesystem::canonical(directory,ec);
  if(ec||!std::filesystem::is_directory(root,ec)||ec)return fail(ApplicationError::InvalidRoot,"Application root is not a directory");
  const auto meta=std::filesystem::canonical(root/"sce_sys"/"param.sfo",ec);
  if(ec)return fail(ApplicationError::MissingMetadata,"sce_sys/param.sfo was not found");
  if(!within(root,meta))return fail(ApplicationError::PathEscapesApplicationRoot,"PARAM.SFO resolves outside application root");
  if(!std::filesystem::is_regular_file(meta,ec)||ec)return fail(ApplicationError::MissingMetadata,"PARAM.SFO is not a regular file");
  const auto meta_size=std::filesystem::file_size(meta,ec);
  if(ec||meta_size>c.maximum_metadata_bytes||meta_size>std::numeric_limits<std::size_t>::max())
   return fail(ApplicationError::MetadataFileTooLarge,"PARAM.SFO is unreadable or exceeds its configured limit");
  std::vector<std::uint8_t> bytes(static_cast<std::size_t>(meta_size));
  std::ifstream input(meta,std::ios::binary);
  if(!input||(!bytes.empty()&&!input.read(reinterpret_cast<char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()))))
   return fail(ApplicationError::MetadataReadFailure,"Could not read complete PARAM.SFO");
  auto out=parse_param_sfo(bytes,c);if(!out)return out;
  out.application.application_root=root;out.application.metadata_path=meta;
  const auto executable=std::filesystem::canonical(root/std::filesystem::path(out.application.boot_file),ec);
  if(ec)return fail(ApplicationError::MissingExecutable,"Declared/default boot executable was not found");
  if(!within(root,executable))return fail(ApplicationError::PathEscapesApplicationRoot,"Executable resolves outside application root");
  if(!std::filesystem::is_regular_file(executable,ec)||ec)return fail(ApplicationError::ExecutableNotRegular,"Boot executable is not a regular file");
  const auto size=std::filesystem::file_size(executable,ec);
  if(ec||size==0U)return fail(ApplicationError::MissingExecutable,"Boot executable is empty or its size is unreadable");
  if(size>c.maximum_executable_bytes||size>std::numeric_limits<std::size_t>::max())
   return fail(ApplicationError::ExecutableTooLarge,"Boot executable exceeds configured size limit");
  out.application.executable_path=executable;out.application.executable_size=static_cast<std::uint64_t>(size);return out;
 }catch(const std::filesystem::filesystem_error&e){return fail(ApplicationError::IoFailure,e.what());}
 catch(const std::bad_alloc&){return fail(ApplicationError::MetadataFileTooLarge,"Allocation failed during application discovery");}
}
} // namespace vitabru::armv7
