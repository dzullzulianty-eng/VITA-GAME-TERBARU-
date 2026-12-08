#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
namespace vitabru::armv7 {
enum class ApplicationError : std::uint8_t {
 None, InvalidRoot, MissingMetadata, MetadataFileTooLarge, MetadataReadFailure,
 InvalidPsfHeader, UnsupportedPsfVersion, InvalidPsfTable, InvalidPsfEntry,
 UnsupportedPsfValue, MissingTitle, InvalidTitleId, MissingCategory,
 InvalidBootPath, MissingExecutable, ExecutableTooLarge, ExecutableNotRegular,
 PathEscapesApplicationRoot, IoFailure
};
struct ApplicationDiscoveryConfig {
 std::size_t maximum_metadata_bytes{1024U*1024U};
 std::uint64_t maximum_executable_bytes{256ULL*1024ULL*1024ULL};
 std::size_t maximum_entries{1024U};
 std::size_t maximum_key_bytes{256U};
 std::size_t maximum_string_bytes{4096U};
};
struct VitaApplicationMetadata {
 std::string title{},title_id{},category{},app_version{},boot_file{"eboot.bin"};
 std::filesystem::path application_root{},metadata_path{},executable_path{};
 std::uint64_t executable_size{};
 bool boot_file_was_declared{false};
};
struct ApplicationDiscoveryResult {
 ApplicationError error{ApplicationError::None};
 std::string message{};
 VitaApplicationMetadata application{};
 [[nodiscard]] explicit operator bool()const noexcept{return error==ApplicationError::None;}
};
class VitaApplicationDiscovery final {
public:
 [[nodiscard]] static ApplicationDiscoveryResult parse_param_sfo(
  std::span<const std::uint8_t>,ApplicationDiscoveryConfig={});
 [[nodiscard]] static ApplicationDiscoveryResult discover(
  const std::filesystem::path&,ApplicationDiscoveryConfig={});
};
[[nodiscard]] const char* application_error_name(ApplicationError)noexcept;
} // namespace vitabru::armv7
