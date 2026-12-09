#pragma once

#include "vitabru/gxm/runtime.hpp"

#include <vulkan/vulkan.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vitabru::gxm {

enum class VulkanVertexScalarType : std::uint8_t {
    Float32, Float16, Int8, UInt8, Int16, UInt16
};

struct VulkanVertexAttributeLayout {
    std::uint8_t location{};
    std::uint8_t stream_index{};
    std::uint8_t component_count{};
    VulkanVertexScalarType scalar_type{VulkanVertexScalarType::Float32};
    bool normalized{false};
    std::uint16_t stride{};
    std::uint32_t offset{};
};

enum class VulkanDepthFunction : std::uint8_t {
    Never, Less, Equal, LessEqual, Greater, NotEqual, GreaterEqual, Always
};
enum class VulkanBlendFactor : std::uint8_t {
    Zero, One, SourceAlpha, OneMinusSourceAlpha,
    DestinationAlpha, OneMinusDestinationAlpha
};
enum class VulkanCullMode : std::uint8_t { None, Front, Back, FrontAndBack };

struct VulkanPipelineState {
    bool depth_test{true};
    bool depth_write{true};
    VulkanDepthFunction depth_function{VulkanDepthFunction::LessEqual};
    bool blend{false};
    VulkanBlendFactor source_blend{VulkanBlendFactor::One};
    VulkanBlendFactor destination_blend{VulkanBlendFactor::Zero};
    VulkanCullMode cull_mode{VulkanCullMode::None};
    bool clockwise_front_face{false};
};

struct VulkanTranslatedProgram {
    std::uint32_t guest_vertex_program{};
    std::uint32_t guest_fragment_program{};
    // These are validated SPIR-V modules produced by a future Vita GXP/USSE translator.
    // Raw Vita program binaries are never passed directly to VkShaderModule.
    std::vector<std::uint32_t> vertex_spirv{};
    std::vector<std::uint32_t> fragment_spirv{};
    std::vector<VulkanVertexAttributeLayout> attributes{};
    VulkanPipelineState state{};
};

// Handles are borrowed. The Android application owns instance/device/surface/swapchain,
// graphics queue and command pool. The queue and command pool must use the same family.
struct VulkanDeviceContext {
    VkPhysicalDevice physical_device{VK_NULL_HANDLE};
    VkDevice device{VK_NULL_HANDLE};
    VkQueue graphics_queue{VK_NULL_HANDLE};
    std::uint32_t graphics_queue_family{};
    VkCommandPool command_pool{VK_NULL_HANDLE};
};

struct VulkanBackendConfig {
    float render_scale{0.75F};
    std::uint64_t maximum_internal_pixels{1024ULL * 1024ULL};
    std::uint64_t maximum_vertex_upload_bytes_per_draw{8ULL * 1024ULL * 1024ULL};
    std::uint32_t maximum_render_targets{64U};
};

struct VulkanScaledResolution {
    std::uint32_t width{};
    std::uint32_t height{};
    float effective_scale{};
};

struct VulkanBackendStats {
    std::uint64_t submitted_scenes{};
    std::uint64_t submitted_draws{};
    std::uint64_t uploaded_vertex_bytes{};
    std::uint64_t uploaded_index_bytes{};
    std::uint64_t internal_pixels_allocated{};
    std::uint64_t presented_blits_recorded{};
    std::uint32_t maximum_image_dimension_2d{};
};

[[nodiscard]] VulkanScaledResolution calculate_vulkan_scaled_resolution(
    std::uint32_t width, std::uint32_t height, float scale,
    std::uint32_t maximum_dimension, std::uint64_t maximum_pixels) noexcept;

class VulkanBackend final : public Backend {
public:
    explicit VulkanBackend(VulkanDeviceContext context, VulkanBackendConfig config = {}) noexcept;
    ~VulkanBackend() override;

    VulkanBackend(const VulkanBackend&) = delete;
    VulkanBackend& operator=(const VulkanBackend&) = delete;

    [[nodiscard]] Error initialize(const InitializeInfo& info) noexcept override;
    [[nodiscard]] Error terminate() noexcept override;
    [[nodiscard]] Error create_context(std::uint32_t handle, const ContextInfo& info) noexcept override;
    [[nodiscard]] Error destroy_context(std::uint32_t handle) noexcept override;
    [[nodiscard]] Error create_render_target(std::uint32_t handle, const RenderTargetInfo& info) noexcept override;
    [[nodiscard]] Error destroy_render_target(std::uint32_t handle) noexcept override;
    [[nodiscard]] Error submit_scene(const ScenePacket& scene,
                                     armv7::VirtualMemory& guest_memory) noexcept override;

    [[nodiscard]] Error register_translated_program(const VulkanTranslatedProgram& program) noexcept;
    [[nodiscard]] Error unregister_translated_program(std::uint32_t vertex_program,
                                                       std::uint32_t fragment_program) noexcept;

    // Records a linear, aspect-preserving blit into an image owned by the caller.
    // The caller records this in a live command buffer, submits it with correct acquire
    // synchronization, and presents it. destination_old_layout/final_layout are caller-owned.
    // The destination image must support VK_IMAGE_USAGE_TRANSFER_DST_BIT and compatible blit.
    [[nodiscard]] Error record_present_blit(
        std::uint32_t render_target_handle, VkCommandBuffer command_buffer,
        VkImage destination_image, VkImageLayout destination_old_layout,
        VkImageLayout destination_final_layout, std::uint32_t output_width,
        std::uint32_t output_height) noexcept;

    [[nodiscard]] VulkanScaledResolution target_resolution(std::uint32_t handle) const noexcept;
    [[nodiscard]] VulkanBackendStats stats() const noexcept;
    [[nodiscard]] std::string last_error() const;

private:
    struct ImageResource {
        VkImage image{VK_NULL_HANDLE};
        VkDeviceMemory memory{VK_NULL_HANDLE};
        VkImageView view{VK_NULL_HANDLE};
    };
    struct TargetState {
        RenderTargetInfo info{};
        VulkanScaledResolution resolution{};
        ImageResource color{};
        ImageResource depth{};
        VkFramebuffer framebuffer{VK_NULL_HANDLE};
        std::uint64_t pixel_count{};
    };
    struct ProgramState {
        VkShaderModule vertex_shader{VK_NULL_HANDLE};
        VkShaderModule fragment_shader{VK_NULL_HANDLE};
        VkPipelineLayout layout{VK_NULL_HANDLE};
        std::vector<VulkanVertexAttributeLayout> attributes{};
        VulkanPipelineState state{};
        std::map<VkPrimitiveTopology, VkPipeline> pipelines{};
    };
    struct BufferResource {
        VkBuffer buffer{VK_NULL_HANDLE};
        VkDeviceMemory memory{VK_NULL_HANDLE};
    };

    [[nodiscard]] bool on_owner_thread() const noexcept;
    [[nodiscard]] Error fail(Error error, const char* message) noexcept;
    [[nodiscard]] Error fail_vk(VkResult result, const char* operation) noexcept;
    [[nodiscard]] std::uint32_t find_memory_type(std::uint32_t type_bits,
                                                  VkMemoryPropertyFlags required,
                                                  VkMemoryPropertyFlags preferred) const noexcept;
    [[nodiscard]] Error create_image(std::uint32_t width, std::uint32_t height,
                                     VkFormat format, VkImageUsageFlags usage,
                                     VkImageAspectFlags aspect, ImageResource& output) noexcept;
    [[nodiscard]] Error create_buffer(const void* bytes, VkDeviceSize size,
                                      VkBufferUsageFlags usage, BufferResource& output) noexcept;
    void destroy_image(ImageResource& image) noexcept;
    void destroy_buffer(BufferResource& buffer) noexcept;
    void destroy_target(TargetState& target) noexcept;
    void destroy_program(ProgramState& program) noexcept;
    void destroy_resources() noexcept;
    [[nodiscard]] Error create_render_pass() noexcept;
    [[nodiscard]] Error create_pipeline(ProgramState& program, VkPrimitiveTopology topology,
                                        VkPipeline& pipeline) noexcept;
    [[nodiscard]] static std::uint64_t program_key(std::uint32_t vertex,
                                                    std::uint32_t fragment) noexcept;

    mutable std::mutex mutex_{};
    VulkanDeviceContext context_{};
    VulkanBackendConfig config_{};
    std::thread::id owner_thread_{};
    bool initialized_{false};
    VkPhysicalDeviceProperties physical_properties_{};
    VkPhysicalDeviceMemoryProperties memory_properties_{};
    VkFormat depth_format_{VK_FORMAT_UNDEFINED};
    VkImageAspectFlags depth_aspect_{VK_IMAGE_ASPECT_DEPTH_BIT};
    VkRenderPass render_pass_{VK_NULL_HANDLE};
    std::uint64_t internal_pixels_allocated_{};
    std::map<std::uint32_t, ContextInfo> contexts_{};
    std::map<std::uint32_t, TargetState> targets_{};
    std::map<std::uint64_t, ProgramState> programs_{};
    VulkanBackendStats stats_{};
    std::string last_error_{};
};

} // namespace vitabru::gxm
