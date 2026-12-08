#pragma once

#include "vitabru/armv7/virtual_memory.hpp"
#include "vitabru/gxm/abi.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace vitabru::gxm {

inline constexpr std::size_t kMaximumVertexStreams = 16U;
inline constexpr std::uint32_t kMaximumIndicesPerDraw = 1U << 20U;
inline constexpr std::uint64_t kMaximumIndicesPerScene = 1U << 22U;
inline constexpr std::size_t kMaximumDrawsPerScene = 4096U;
inline constexpr std::size_t kMaximumRenderTargets = 64U;

enum class Error : std::uint8_t {
    None,
    NotInitialized,
    AlreadyInitialized,
    InvalidPointer,
    InvalidValue,
    InvalidAlignment,
    NotWithinScene,
    WithinScene,
    NullProgram,
    Unsupported,
    InvalidIndexCount,
    InvalidHandle,
    GuestMemoryFault,
    BackendFailure,
    ResourceBusy,
    OutOfMemory,
    OutOfRenderTargets
};

struct Result {
    Error error{Error::None};
    std::string message{};
    std::uint32_t handle{};

    [[nodiscard]] explicit operator bool() const noexcept { return error == Error::None; }
};

[[nodiscard]] std::uint32_t sce_error_code(Error error) noexcept;
[[nodiscard]] const char* error_name(Error error) noexcept;

struct InitializeInfo {
    std::uint32_t flags{};
    std::uint32_t display_queue_max_pending_count{};
    std::uint32_t display_queue_callback_data_size{};
    std::uint32_t parameter_buffer_size{};
};

struct ContextInfo {
    std::uint32_t host_mem{};
    std::uint32_t host_mem_size{};
    std::uint32_t vdm_ring_buffer_mem{};
    std::uint32_t vdm_ring_buffer_mem_size{};
    std::uint32_t vertex_ring_buffer_mem{};
    std::uint32_t vertex_ring_buffer_mem_size{};
    std::uint32_t fragment_ring_buffer_mem{};
    std::uint32_t fragment_ring_buffer_mem_size{};
    std::uint32_t fragment_usse_ring_buffer_mem{};
    std::uint32_t fragment_usse_ring_buffer_mem_size{};
    std::uint32_t fragment_usse_ring_buffer_offset{};
};

struct RenderTargetInfo {
    std::uint32_t flags{};
    std::uint16_t width{};
    std::uint16_t height{};
    std::uint16_t scenes_per_frame{};
    std::uint16_t multisample_mode{};
    std::uint32_t multisample_locations{};
    std::uint32_t driver_mem_block{};
};

struct DrawCommand {
    std::uint32_t primitive_type{};
    std::uint32_t index_format{};
    std::uint32_t vertex_program{};
    std::uint32_t fragment_program{};
    std::array<std::uint32_t, kMaximumVertexStreams> vertex_streams{};
    std::vector<std::uint32_t> indices{};
};

struct ScenePacket {
    std::uint32_t context_handle{};
    std::uint32_t render_target_handle{};
    std::uint32_t flags{};
    bool has_valid_region{false};
    abi::ValidRegion32 valid_region{};
    std::uint32_t vertex_sync_object{};
    std::uint32_t fragment_sync_object{};
    std::uint32_t color_surface{};
    std::uint32_t depth_stencil_surface{};
    std::vector<DrawCommand> draws{};
};

// Backend implementations must treat every address in ScenePacket as a 32-bit guest
// virtual address and access it through the supplied VirtualMemory with User privilege.
// The runtime owns validation and index snapshots; the backend owns GXP/USSE decoding,
// texture interpretation, rasterization, synchronization and presentation.
// Backend methods must be non-throwing: catch platform exceptions internally and
// translate them to Error. submit_scene is synchronous in this stage and must not
// return success until the scene's guest notifications are safe to signal.
class Backend {
public:
    virtual ~Backend() = default;

    [[nodiscard]] virtual Error initialize(const InitializeInfo& info) noexcept = 0;
    [[nodiscard]] virtual Error terminate() noexcept = 0;
    [[nodiscard]] virtual Error create_context(std::uint32_t handle, const ContextInfo& info) noexcept = 0;
    [[nodiscard]] virtual Error destroy_context(std::uint32_t handle) noexcept = 0;
    [[nodiscard]] virtual Error create_render_target(std::uint32_t handle, const RenderTargetInfo& info) noexcept = 0;
    [[nodiscard]] virtual Error destroy_render_target(std::uint32_t handle) noexcept = 0;
    [[nodiscard]] virtual Error submit_scene(const ScenePacket& scene,
                                             armv7::VirtualMemory& guest_memory) noexcept = 0;
};

class Runtime final {
public:
    Runtime(armv7::VirtualMemory& guest_memory, Backend& backend) noexcept;

    [[nodiscard]] Result initialize(std::uint32_t guest_params_address);
    [[nodiscard]] Result terminate();

    [[nodiscard]] Result create_context(std::uint32_t guest_params_address);
    [[nodiscard]] Result destroy_context(std::uint32_t context_handle);
    [[nodiscard]] Result create_render_target(std::uint32_t guest_params_address);
    [[nodiscard]] Result destroy_render_target(std::uint32_t render_target_handle);

    [[nodiscard]] Result begin_scene(std::uint32_t context_handle,
                                     std::uint32_t render_target_handle,
                                     std::uint32_t flags,
                                     std::uint32_t valid_region_address,
                                     std::uint32_t vertex_sync_object_address,
                                     std::uint32_t fragment_sync_object_address,
                                     std::uint32_t color_surface_address,
                                     std::uint32_t depth_stencil_surface_address);
    [[nodiscard]] Result set_vertex_program(std::uint32_t context_handle,
                                            std::uint32_t guest_program_address);
    [[nodiscard]] Result set_fragment_program(std::uint32_t context_handle,
                                              std::uint32_t guest_program_address);
    [[nodiscard]] Result set_vertex_stream(std::uint32_t context_handle,
                                           std::uint32_t stream_index,
                                           std::uint32_t guest_stream_address);
    [[nodiscard]] Result draw(std::uint32_t context_handle, std::uint32_t primitive_type,
                              std::uint32_t index_format, std::uint32_t guest_index_address,
                              std::uint32_t index_count);
    [[nodiscard]] Result end_scene(std::uint32_t context_handle,
                                   std::uint32_t vertex_notification_address,
                                   std::uint32_t fragment_notification_address);

    [[nodiscard]] bool initialized() const;
    [[nodiscard]] std::size_t context_count() const;
    [[nodiscard]] std::size_t render_target_count() const;

private:
    struct ContextState {
        ContextInfo info{};
        bool in_scene{false};
        std::uint32_t render_target_handle{};
        std::uint32_t vertex_program{};
        std::uint32_t fragment_program{};
        std::array<std::uint32_t, kMaximumVertexStreams> vertex_streams{};
        ScenePacket scene{};
        std::uint64_t scene_index_count{};
    };

    [[nodiscard]] bool validate_guest_range(std::uint32_t address, std::uint64_t size,
                                            armv7::MemoryAccess access) const noexcept;
    [[nodiscard]] bool validate_guest_buffer_pair(std::uint32_t address, std::uint32_t size) const noexcept;
    [[nodiscard]] std::uint16_t read_u16(std::uint32_t address) const;
    [[nodiscard]] std::uint32_t read_u32(std::uint32_t address) const;
    [[nodiscard]] Result failure(Error error, const char* message) const;
    [[nodiscard]] Result backend_failure(Error error, const char* operation) const;
    [[nodiscard]] bool read_notification(std::uint32_t guest_address,
                                         abi::Notification32& notification) const noexcept;

    armv7::VirtualMemory& guest_memory_;
    Backend& backend_;
    mutable std::mutex mutex_{};
    bool initialized_{false};
    InitializeInfo initialize_info_{};
    std::uint32_t next_context_handle_{1U};
    std::uint32_t next_render_target_handle_{1U};
    std::map<std::uint32_t, ContextState> contexts_{};
    std::map<std::uint32_t, RenderTargetInfo> render_targets_{};
};

} // namespace vitabru::gxm
