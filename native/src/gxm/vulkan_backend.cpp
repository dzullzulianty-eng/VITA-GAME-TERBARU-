#include "vitabru/gxm/vulkan_backend.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <set>
#include <sstream>
#include <utility>

namespace vitabru::gxm {
namespace {

constexpr VkFormat kColorFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr std::uint32_t kPrimitiveTriangles = 0x00000000U;
constexpr std::uint32_t kPrimitiveLines = 0x04000000U;
constexpr std::uint32_t kPrimitivePoints = 0x08000000U;
constexpr std::uint32_t kPrimitiveTriangleStrip = 0x0C000000U;
constexpr std::uint32_t kPrimitiveTriangleFan = 0x10000000U;
constexpr std::uint32_t kPrimitiveTriangleEdges = 0x14000000U;
constexpr std::uint64_t kGuestAddressEnd = std::uint64_t{1} << 32U;

[[nodiscard]] bool valid_guest_range(
    armv7::VirtualMemory& memory, std::uint32_t address, std::uint64_t size,
    armv7::MemoryAccess access) noexcept {
    if (size == 0U) return true;
    if (address == 0U) return false;
    const std::uint64_t end = static_cast<std::uint64_t>(address) + size;
    if (end > kGuestAddressEnd) return false;

    std::uint64_t cursor = address;
    try {
        while (cursor < end) {
            const auto translation = memory.translate(
                static_cast<std::uint32_t>(cursor), access, armv7::MemoryPrivilege::User);
            const std::uint64_t mapping_end =
                static_cast<std::uint64_t>(translation.virtual_mapping_base) +
                translation.mapping_size;
            if (mapping_end <= cursor || mapping_end > kGuestAddressEnd) return false;
            cursor = std::min(end, mapping_end);
        }
    } catch (...) {
        return false;
    }
    return true;
}

[[nodiscard]] std::uint32_t scalar_size(VulkanVertexScalarType type) noexcept {
    switch (type) {
    case VulkanVertexScalarType::Float32: return 4U;
    case VulkanVertexScalarType::Float16:
    case VulkanVertexScalarType::Int16:
    case VulkanVertexScalarType::UInt16: return 2U;
    case VulkanVertexScalarType::Int8:
    case VulkanVertexScalarType::UInt8: return 1U;
    }
    return 0U;
}

[[nodiscard]] VkFormat vertex_format(
    VulkanVertexScalarType type, std::uint8_t components, bool normalized) noexcept {
    if (components < 1U || components > 4U) return VK_FORMAT_UNDEFINED;
    switch (type) {
    case VulkanVertexScalarType::Float32: {
        constexpr VkFormat formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
            VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT
        };
        return formats[components];
    }
    case VulkanVertexScalarType::Float16: {
        constexpr VkFormat formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R16_SFLOAT, VK_FORMAT_R16G16_SFLOAT,
            VK_FORMAT_R16G16B16_SFLOAT, VK_FORMAT_R16G16B16A16_SFLOAT
        };
        return formats[components];
    }
    case VulkanVertexScalarType::Int8: {
        constexpr VkFormat signed_formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R8_SINT, VK_FORMAT_R8G8_SINT,
            VK_FORMAT_R8G8B8_SINT, VK_FORMAT_R8G8B8A8_SINT
        };
        constexpr VkFormat normalized_formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R8_SNORM, VK_FORMAT_R8G8_SNORM,
            VK_FORMAT_R8G8B8_SNORM, VK_FORMAT_R8G8B8A8_SNORM
        };
        return normalized ? normalized_formats[components] : signed_formats[components];
    }
    case VulkanVertexScalarType::UInt8: {
        constexpr VkFormat integer_formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R8_UINT, VK_FORMAT_R8G8_UINT,
            VK_FORMAT_R8G8B8_UINT, VK_FORMAT_R8G8B8A8_UINT
        };
        constexpr VkFormat normalized_formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R8_UNORM, VK_FORMAT_R8G8_UNORM,
            VK_FORMAT_R8G8B8_UNORM, VK_FORMAT_R8G8B8A8_UNORM
        };
        return normalized ? normalized_formats[components] : integer_formats[components];
    }
    case VulkanVertexScalarType::Int16: {
        constexpr VkFormat integer_formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R16_SINT, VK_FORMAT_R16G16_SINT,
            VK_FORMAT_R16G16B16_SINT, VK_FORMAT_R16G16B16A16_SINT
        };
        constexpr VkFormat normalized_formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R16_SNORM, VK_FORMAT_R16G16_SNORM,
            VK_FORMAT_R16G16B16_SNORM, VK_FORMAT_R16G16B16A16_SNORM
        };
        return normalized ? normalized_formats[components] : integer_formats[components];
    }
    case VulkanVertexScalarType::UInt16: {
        constexpr VkFormat integer_formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R16_UINT, VK_FORMAT_R16G16_UINT,
            VK_FORMAT_R16G16B16_UINT, VK_FORMAT_R16G16B16A16_UINT
        };
        constexpr VkFormat normalized_formats[] = {
            VK_FORMAT_UNDEFINED, VK_FORMAT_R16_UNORM, VK_FORMAT_R16G16_UNORM,
            VK_FORMAT_R16G16B16_UNORM, VK_FORMAT_R16G16B16A16_UNORM
        };
        return normalized ? normalized_formats[components] : integer_formats[components];
    }
    }
    return VK_FORMAT_UNDEFINED;
}

[[nodiscard]] VkCompareOp depth_compare(VulkanDepthFunction function) noexcept {
    switch (function) {
    case VulkanDepthFunction::Never: return VK_COMPARE_OP_NEVER;
    case VulkanDepthFunction::Less: return VK_COMPARE_OP_LESS;
    case VulkanDepthFunction::Equal: return VK_COMPARE_OP_EQUAL;
    case VulkanDepthFunction::LessEqual: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case VulkanDepthFunction::Greater: return VK_COMPARE_OP_GREATER;
    case VulkanDepthFunction::NotEqual: return VK_COMPARE_OP_NOT_EQUAL;
    case VulkanDepthFunction::GreaterEqual: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case VulkanDepthFunction::Always: return VK_COMPARE_OP_ALWAYS;
    }
    return VK_COMPARE_OP_LESS_OR_EQUAL;
}

[[nodiscard]] VkBlendFactor blend_factor(VulkanBlendFactor factor) noexcept {
    switch (factor) {
    case VulkanBlendFactor::Zero: return VK_BLEND_FACTOR_ZERO;
    case VulkanBlendFactor::One: return VK_BLEND_FACTOR_ONE;
    case VulkanBlendFactor::SourceAlpha: return VK_BLEND_FACTOR_SRC_ALPHA;
    case VulkanBlendFactor::OneMinusSourceAlpha: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case VulkanBlendFactor::DestinationAlpha: return VK_BLEND_FACTOR_DST_ALPHA;
    case VulkanBlendFactor::OneMinusDestinationAlpha: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    }
    return VK_BLEND_FACTOR_ONE;
}

[[nodiscard]] VkCullModeFlags cull_mode(VulkanCullMode mode) noexcept {
    switch (mode) {
    case VulkanCullMode::None: return VK_CULL_MODE_NONE;
    case VulkanCullMode::Front: return VK_CULL_MODE_FRONT_BIT;
    case VulkanCullMode::Back: return VK_CULL_MODE_BACK_BIT;
    case VulkanCullMode::FrontAndBack: return VK_CULL_MODE_FRONT_AND_BACK;
    }
    return VK_CULL_MODE_NONE;
}

[[nodiscard]] bool topology_for_primitive(
    std::uint32_t primitive, VkPrimitiveTopology& topology, bool& expand_edges) noexcept {
    expand_edges = false;
    switch (primitive) {
    case kPrimitiveTriangles: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; return true;
    case kPrimitiveLines: topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; return true;
    case kPrimitivePoints: topology = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; return true;
    case kPrimitiveTriangleStrip: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; return true;
    case kPrimitiveTriangleFan: topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN; return true;
    case kPrimitiveTriangleEdges:
        topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
        expand_edges = true;
        return true;
    default: return false;
    }
}

[[nodiscard]] std::uint32_t max_index(const std::vector<std::uint32_t>& indices) noexcept {
    return indices.empty() ? 0U : *std::max_element(indices.begin(), indices.end());
}

[[nodiscard]] VkPipelineStageFlags destination_stage_for_layout(VkImageLayout layout) noexcept {
    switch (layout) {
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR: return VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: return VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return VK_PIPELINE_STAGE_TRANSFER_BIT;
    default: return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }
}

[[nodiscard]] VkAccessFlags destination_access_for_layout(VkImageLayout layout) noexcept {
    switch (layout) {
    case VK_IMAGE_LAYOUT_PRESENT_SRC_KHR: return 0U;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: return VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return VK_ACCESS_SHADER_READ_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return VK_ACCESS_TRANSFER_READ_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return VK_ACCESS_TRANSFER_WRITE_BIT;
    default: return VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    }
}

} // namespace

VulkanScaledResolution calculate_vulkan_scaled_resolution(
    std::uint32_t width, std::uint32_t height, float scale,
    std::uint32_t maximum_dimension, std::uint64_t maximum_pixels) noexcept {
    VulkanScaledResolution output{};
    if (width == 0U || height == 0U || maximum_dimension == 0U ||
        maximum_pixels == 0U || !std::isfinite(scale) || scale <= 0.0F) {
        return output;
    }

    const double dimension_scale = std::min(
        static_cast<double>(maximum_dimension) / width,
        static_cast<double>(maximum_dimension) / height);
    const long double original_pixels =
        static_cast<long double>(width) * static_cast<long double>(height);
    const double pixel_scale = std::sqrt(
        static_cast<double>(static_cast<long double>(maximum_pixels) / original_pixels));
    const double effective = std::min({
        static_cast<double>(scale), dimension_scale, pixel_scale
    });
    if (!std::isfinite(effective) || effective <= 0.0) return output;

    // Floor each axis so rounding can never push an otherwise valid target over the pixel budget.
    std::uint32_t scaled_width = static_cast<std::uint32_t>(
        std::max(1.0, std::floor(static_cast<double>(width) * effective)));
    std::uint32_t scaled_height = static_cast<std::uint32_t>(
        std::max(1.0, std::floor(static_cast<double>(height) * effective)));
    if (scaled_width > maximum_dimension || scaled_height > maximum_dimension)
        return output;
    while (static_cast<std::uint64_t>(scaled_width) * scaled_height > maximum_pixels) {
        if (scaled_width >= scaled_height && scaled_width > 1U) --scaled_width;
        else if (scaled_height > 1U) --scaled_height;
        else return output;
    }
    output.width = scaled_width;
    output.height = scaled_height;
    output.effective_scale = std::min(
        static_cast<float>(effective),
        std::min(static_cast<float>(scaled_width) / static_cast<float>(width),
                 static_cast<float>(scaled_height) / static_cast<float>(height)));
    return output;
}

VulkanBackend::VulkanBackend(VulkanDeviceContext context, VulkanBackendConfig config) noexcept
    : context_(context), config_(config) {}

VulkanBackend::~VulkanBackend() {
    std::lock_guard lock(mutex_);
    if (initialized_ && on_owner_thread()) {
        (void)vkDeviceWaitIdle(context_.device);
        destroy_resources();
        initialized_ = false;
    }
}

bool VulkanBackend::on_owner_thread() const noexcept {
    return initialized_ && owner_thread_ == std::this_thread::get_id();
}

Error VulkanBackend::fail(Error error, const char* message) noexcept {
    try { last_error_ = message == nullptr ? "Vulkan backend error" : message; }
    catch (...) {}
    return error;
}

Error VulkanBackend::fail_vk(VkResult result, const char* operation) noexcept {
    if (result == VK_SUCCESS) return Error::None;
    Error error = Error::BackendFailure;
    if (result == VK_ERROR_OUT_OF_HOST_MEMORY || result == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        error = Error::OutOfMemory;
    else if (result == VK_ERROR_FEATURE_NOT_PRESENT || result == VK_ERROR_FORMAT_NOT_SUPPORTED ||
             result == VK_ERROR_EXTENSION_NOT_PRESENT)
        error = Error::Unsupported;
    try {
        std::ostringstream message;
        message << (operation == nullptr ? "Vulkan operation" : operation)
                << " failed with VkResult " << static_cast<int>(result);
        last_error_ = message.str();
    } catch (...) {}
    return error;
}

std::uint32_t VulkanBackend::find_memory_type(
    std::uint32_t type_bits, VkMemoryPropertyFlags required,
    VkMemoryPropertyFlags preferred) const noexcept {
    std::uint32_t fallback = std::numeric_limits<std::uint32_t>::max();
    for (std::uint32_t i = 0U; i < memory_properties_.memoryTypeCount; ++i) {
        if ((type_bits & (1U << i)) == 0U) continue;
        const VkMemoryPropertyFlags flags = memory_properties_.memoryTypes[i].propertyFlags;
        if ((flags & required) != required) continue;
        if ((flags & preferred) == preferred) return i;
        if (fallback == std::numeric_limits<std::uint32_t>::max()) fallback = i;
    }
    return fallback;
}

Error VulkanBackend::create_image(
    std::uint32_t width, std::uint32_t height, VkFormat format,
    VkImageUsageFlags usage, VkImageAspectFlags aspect, ImageResource& output) noexcept {
    output = {};
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = format;
    image_info.extent = {width, height, 1U};
    image_info.mipLevels = 1U;
    image_info.arrayLayers = 1U;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = usage;
    image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    VkResult result = vkCreateImage(context_.device, &image_info, nullptr, &output.image);
    if (result != VK_SUCCESS) return fail_vk(result, "vkCreateImage");

    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(context_.device, output.image, &requirements);
    const std::uint32_t memory_type = find_memory_type(
        requirements.memoryTypeBits, 0U, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memory_type == std::numeric_limits<std::uint32_t>::max()) {
        destroy_image(output);
        return fail(Error::Unsupported, "No compatible Vulkan memory type exists for render-target image");
    }

    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = memory_type;
    result = vkAllocateMemory(context_.device, &allocation, nullptr, &output.memory);
    if (result != VK_SUCCESS) {
        destroy_image(output);
        return fail_vk(result, "vkAllocateMemory(image)");
    }
    result = vkBindImageMemory(context_.device, output.image, output.memory, 0U);
    if (result != VK_SUCCESS) {
        destroy_image(output);
        return fail_vk(result, "vkBindImageMemory");
    }

    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = output.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format;
    view.components = {
        VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
        VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY
    };
    view.subresourceRange.aspectMask = aspect;
    view.subresourceRange.baseMipLevel = 0U;
    view.subresourceRange.levelCount = 1U;
    view.subresourceRange.baseArrayLayer = 0U;
    view.subresourceRange.layerCount = 1U;
    result = vkCreateImageView(context_.device, &view, nullptr, &output.view);
    if (result != VK_SUCCESS) {
        destroy_image(output);
        return fail_vk(result, "vkCreateImageView");
    }
    return Error::None;
}

Error VulkanBackend::create_buffer(
    const void* bytes, VkDeviceSize size, VkBufferUsageFlags usage,
    BufferResource& output) noexcept {
    output = {};
    if (size == 0U || bytes == nullptr) return fail(Error::InvalidValue, "Vulkan upload buffer is empty");
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = size;
    buffer_info.usage = usage;
    buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    VkResult result = vkCreateBuffer(context_.device, &buffer_info, nullptr, &output.buffer);
    if (result != VK_SUCCESS) return fail_vk(result, "vkCreateBuffer");
    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(context_.device, output.buffer, &requirements);

    const std::uint32_t memory_type = find_memory_type(
        requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (memory_type == std::numeric_limits<std::uint32_t>::max()) {
        destroy_buffer(output);
        return fail(Error::Unsupported, "No host-visible Vulkan memory type is available for guest uploads");
    }
    const VkMemoryPropertyFlags memory_flags = memory_properties_.memoryTypes[memory_type].propertyFlags;
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = requirements.size;
    allocation.memoryTypeIndex = memory_type;
    result = vkAllocateMemory(context_.device, &allocation, nullptr, &output.memory);
    if (result != VK_SUCCESS) {
        destroy_buffer(output);
        return fail_vk(result, "vkAllocateMemory(buffer)");
    }
    result = vkBindBufferMemory(context_.device, output.buffer, output.memory, 0U);
    if (result != VK_SUCCESS) {
        destroy_buffer(output);
        return fail_vk(result, "vkBindBufferMemory");
    }

    void* mapped = nullptr;
    result = vkMapMemory(context_.device, output.memory, 0U, requirements.size, 0U, &mapped);
    if (result != VK_SUCCESS) {
        destroy_buffer(output);
        return fail_vk(result, "vkMapMemory");
    }
    std::memcpy(mapped, bytes, static_cast<std::size_t>(size));
    if ((memory_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) == 0U) {
        VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
        range.memory = output.memory;
        range.offset = 0U;
        range.size = VK_WHOLE_SIZE;
        result = vkFlushMappedMemoryRanges(context_.device, 1U, &range);
    }
    vkUnmapMemory(context_.device, output.memory);
    if (result != VK_SUCCESS) {
        destroy_buffer(output);
        return fail_vk(result, "vkFlushMappedMemoryRanges");
    }
    return Error::None;
}

void VulkanBackend::destroy_image(ImageResource& image) noexcept {
    if (image.view != VK_NULL_HANDLE) vkDestroyImageView(context_.device, image.view, nullptr);
    if (image.image != VK_NULL_HANDLE) vkDestroyImage(context_.device, image.image, nullptr);
    if (image.memory != VK_NULL_HANDLE) vkFreeMemory(context_.device, image.memory, nullptr);
    image = {};
}

void VulkanBackend::destroy_buffer(BufferResource& buffer) noexcept {
    if (buffer.buffer != VK_NULL_HANDLE) vkDestroyBuffer(context_.device, buffer.buffer, nullptr);
    if (buffer.memory != VK_NULL_HANDLE) vkFreeMemory(context_.device, buffer.memory, nullptr);
    buffer = {};
}

void VulkanBackend::destroy_target(TargetState& target) noexcept {
    if (target.framebuffer != VK_NULL_HANDLE)
        vkDestroyFramebuffer(context_.device, target.framebuffer, nullptr);
    destroy_image(target.depth);
    destroy_image(target.color);
    if (target.pixel_count <= internal_pixels_allocated_)
        internal_pixels_allocated_ -= target.pixel_count;
    else
        internal_pixels_allocated_ = 0U;
    target = {};
}

void VulkanBackend::destroy_program(ProgramState& program) noexcept {
    for (const auto& [topology, pipeline] : program.pipelines) {
        (void)topology;
        if (pipeline != VK_NULL_HANDLE) vkDestroyPipeline(context_.device, pipeline, nullptr);
    }
    if (program.layout != VK_NULL_HANDLE)
        vkDestroyPipelineLayout(context_.device, program.layout, nullptr);
    if (program.vertex_shader != VK_NULL_HANDLE)
        vkDestroyShaderModule(context_.device, program.vertex_shader, nullptr);
    if (program.fragment_shader != VK_NULL_HANDLE)
        vkDestroyShaderModule(context_.device, program.fragment_shader, nullptr);
    program = {};
}

void VulkanBackend::destroy_resources() noexcept {
    for (auto& [handle, target] : targets_) {
        (void)handle;
        destroy_target(target);
    }
    targets_.clear();
    for (auto& [key, program] : programs_) {
        (void)key;
        destroy_program(program);
    }
    programs_.clear();
    contexts_.clear();
    if (render_pass_ != VK_NULL_HANDLE) {
        vkDestroyRenderPass(context_.device, render_pass_, nullptr);
        render_pass_ = VK_NULL_HANDLE;
    }
    internal_pixels_allocated_ = 0U;
}

Error VulkanBackend::create_render_pass() noexcept {
    std::array<VkFormat, 3U> depth_formats{{
        VK_FORMAT_D24_UNORM_S8_UINT,
        VK_FORMAT_D32_SFLOAT_S8_UINT,
        VK_FORMAT_D32_SFLOAT
    }};
    depth_format_ = VK_FORMAT_UNDEFINED;
    depth_aspect_ = VK_IMAGE_ASPECT_DEPTH_BIT;
    for (const VkFormat candidate : depth_formats) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(context_.physical_device, candidate, &properties);
        if ((properties.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) == 0U)
            continue;
        depth_format_ = candidate;
        if (candidate == VK_FORMAT_D24_UNORM_S8_UINT ||
            candidate == VK_FORMAT_D32_SFLOAT_S8_UINT)
            depth_aspect_ |= VK_IMAGE_ASPECT_STENCIL_BIT;
        break;
    }
    if (depth_format_ == VK_FORMAT_UNDEFINED)
        return fail(Error::Unsupported, "Physical device exposes no supported depth attachment format");

    std::array<VkAttachmentDescription, 2U> attachments{};
    attachments[0].format = kColorFormat;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    attachments[1].format = depth_format_;
    attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference color_reference{0U, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depth_reference{1U, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1U;
    subpass.pColorAttachments = &color_reference;
    subpass.pDepthStencilAttachment = &depth_reference;

    std::array<VkSubpassDependency, 2U> dependencies{};
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0U;
    dependencies[0].srcStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependencies[0].dstStageMask = dependencies[0].srcStageMask;
    dependencies[0].srcAccessMask = 0U;
    dependencies[0].dstAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
    dependencies[1].srcSubpass = 0U;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
    dependencies[1].srcAccessMask =
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    dependencies[1].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = static_cast<std::uint32_t>(attachments.size());
    info.pAttachments = attachments.data();
    info.subpassCount = 1U;
    info.pSubpasses = &subpass;
    info.dependencyCount = static_cast<std::uint32_t>(dependencies.size());
    info.pDependencies = dependencies.data();
    return fail_vk(vkCreateRenderPass(context_.device, &info, nullptr, &render_pass_),
                   "vkCreateRenderPass");
}

Error VulkanBackend::initialize(const InitializeInfo& info) noexcept {
    std::lock_guard lock(mutex_);
    if (initialized_) return fail(Error::AlreadyInitialized, "Vulkan GXM backend is already initialized");
    if (context_.physical_device == VK_NULL_HANDLE || context_.device == VK_NULL_HANDLE ||
        context_.graphics_queue == VK_NULL_HANDLE || context_.command_pool == VK_NULL_HANDLE)
        return fail(Error::InvalidValue, "Vulkan physical device, device, graphics queue and command pool are required");
    if (!std::isfinite(config_.render_scale) || config_.render_scale <= 0.0F ||
        config_.render_scale > 1.0F || config_.maximum_internal_pixels == 0U ||
        config_.maximum_guest_upload_bytes_per_scene == 0U ||
        config_.maximum_render_targets == 0U)
        return fail(Error::InvalidValue, "Vulkan render scale or resource budgets are invalid");
    if (info.flags != 0U)
        return fail(Error::Unsupported, "Only default GXM initialization flags are supported by Vulkan backend");

    owner_thread_ = std::this_thread::get_id();
    vkGetPhysicalDeviceProperties(context_.physical_device, &physical_properties_);
    vkGetPhysicalDeviceMemoryProperties(context_.physical_device, &memory_properties_);
    stats_ = {};
    stats_.maximum_image_dimension_2d = physical_properties_.limits.maxImageDimension2D;
    const Error render_pass_status = create_render_pass();
    if (render_pass_status != Error::None) {
        if (render_pass_ != VK_NULL_HANDLE) {
            vkDestroyRenderPass(context_.device, render_pass_, nullptr);
            render_pass_ = VK_NULL_HANDLE;
        }
        return render_pass_status;
    }
    initialized_ = true;
    last_error_.clear();
    return Error::None;
}

Error VulkanBackend::terminate() noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "Vulkan GXM backend is not initialized");
    if (!on_owner_thread()) return fail(Error::ResourceBusy, "Vulkan backend operations must stay on the device owner thread");
    const VkResult idle = vkDeviceWaitIdle(context_.device);
    if (idle != VK_SUCCESS) return fail_vk(idle, "vkDeviceWaitIdle");
    destroy_resources();
    initialized_ = false;
    owner_thread_ = {};
    last_error_.clear();
    return Error::None;
}

Error VulkanBackend::create_context(std::uint32_t handle, const ContextInfo& info) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "Vulkan GXM backend is not initialized");
    if (!on_owner_thread()) return fail(Error::ResourceBusy, "Vulkan backend called from a non-owner thread");
    if (handle == 0U) return fail(Error::InvalidHandle, "GXM context handle zero is reserved");
    try {
        if (!contexts_.emplace(handle, info).second)
            return fail(Error::InvalidHandle, "GXM context handle already exists");
    } catch (const std::bad_alloc&) {
        return fail(Error::OutOfMemory, "Host allocation failed creating Vulkan context record");
    }
    return Error::None;
}

Error VulkanBackend::destroy_context(std::uint32_t handle) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "Vulkan GXM backend is not initialized");
    if (!on_owner_thread()) return fail(Error::ResourceBusy, "Vulkan backend called from a non-owner thread");
    if (contexts_.erase(handle) == 0U) return fail(Error::InvalidHandle, "Unknown Vulkan GXM context");
    return Error::None;
}

Error VulkanBackend::create_render_target(std::uint32_t handle, const RenderTargetInfo& info) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "Vulkan GXM backend is not initialized");
    if (!on_owner_thread()) return fail(Error::ResourceBusy, "Vulkan backend called from a non-owner thread");
    if (handle == 0U) return fail(Error::InvalidHandle, "GXM render-target handle zero is reserved");
    if (targets_.contains(handle)) return fail(Error::InvalidHandle, "Vulkan render-target handle already exists");
    if (targets_.size() >= config_.maximum_render_targets) return fail(Error::OutOfRenderTargets, "Vulkan render-target limit reached");
    if (info.width == 0U || info.height == 0U) return fail(Error::InvalidValue, "GXM render target has zero dimensions");
    if (info.flags != 0U || info.multisample_mode != 0U || info.multisample_locations != 0U)
        return fail(Error::Unsupported, "Vulkan backend stage does not support custom render-target flags or MSAA");

    TargetState target;
    target.info = info;
    target.resolution = calculate_vulkan_scaled_resolution(
        info.width, info.height, config_.render_scale,
        physical_properties_.limits.maxImageDimension2D, config_.maximum_internal_pixels);
    if (target.resolution.width == 0U || target.resolution.height == 0U)
        return fail(Error::OutOfMemory, "Scaled Vulkan render target exceeds device or pixel budget");
    target.pixel_count =
        static_cast<std::uint64_t>(target.resolution.width) * target.resolution.height;
    if (target.pixel_count > config_.maximum_internal_pixels -
            std::min(config_.maximum_internal_pixels, internal_pixels_allocated_))
        return fail(Error::OutOfMemory, "Aggregate Vulkan render-target pixel budget exceeded");

    Error status = create_image(target.resolution.width, target.resolution.height,
        kColorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT, target.color);
    if (status != Error::None) return status;
    status = create_image(target.resolution.width, target.resolution.height,
        depth_format_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        depth_aspect_, target.depth);
    if (status != Error::None) {
        destroy_image(target.color);
        return status;
    }

    const std::array<VkImageView, 2U> views{{target.color.view, target.depth.view}};
    VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    framebuffer.renderPass = render_pass_;
    framebuffer.attachmentCount = static_cast<std::uint32_t>(views.size());
    framebuffer.pAttachments = views.data();
    framebuffer.width = target.resolution.width;
    framebuffer.height = target.resolution.height;
    framebuffer.layers = 1U;
    const VkResult result = vkCreateFramebuffer(context_.device, &framebuffer, nullptr, &target.framebuffer);
    if (result != VK_SUCCESS) {
        destroy_image(target.depth);
        destroy_image(target.color);
        return fail_vk(result, "vkCreateFramebuffer");
    }

    try {
        targets_.emplace(handle, std::move(target));
        internal_pixels_allocated_ += targets_.at(handle).pixel_count;
        stats_.internal_pixels_allocated = internal_pixels_allocated_;
    } catch (const std::bad_alloc&) {
        destroy_target(target);
        return fail(Error::OutOfMemory, "Host allocation failed recording Vulkan render target");
    }
    return Error::None;
}

Error VulkanBackend::destroy_render_target(std::uint32_t handle) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "Vulkan GXM backend is not initialized");
    if (!on_owner_thread()) return fail(Error::ResourceBusy, "Vulkan backend called from a non-owner thread");
    const auto target = targets_.find(handle);
    if (target == targets_.end()) return fail(Error::InvalidHandle, "Unknown Vulkan render target");
    const VkResult idle = vkQueueWaitIdle(context_.graphics_queue);
    if (idle != VK_SUCCESS) return fail_vk(idle, "vkQueueWaitIdle(render-target release)");
    destroy_target(target->second);
    targets_.erase(target);
    stats_.internal_pixels_allocated = internal_pixels_allocated_;
    return Error::None;
}

std::uint64_t VulkanBackend::program_key(std::uint32_t vertex, std::uint32_t fragment) noexcept {
    return (static_cast<std::uint64_t>(vertex) << 32U) | fragment;
}

Error VulkanBackend::register_translated_program(const VulkanTranslatedProgram& program) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "Vulkan GXM backend is not initialized");
    if (!on_owner_thread()) return fail(Error::ResourceBusy, "Vulkan backend called from a non-owner thread");
    if (program.guest_vertex_program == 0U || program.guest_fragment_program == 0U)
        return fail(Error::InvalidValue, "Guest vertex/fragment program addresses must be non-zero");
    const auto valid_spirv = [](const std::vector<std::uint32_t>& words) {
        return words.size() >= 5U && words.front() == 0x07230203U;
    };
    if (!valid_spirv(program.vertex_spirv) || !valid_spirv(program.fragment_spirv))
        return fail(Error::InvalidValue, "Translated shader input is not a valid SPIR-V module header");
    const std::uint64_t key = program_key(program.guest_vertex_program, program.guest_fragment_program);
    if (programs_.contains(key)) return fail(Error::InvalidValue, "Translated Vulkan program pair is already registered");

    std::set<std::uint32_t> locations;
    std::array<std::uint16_t, kMaximumVertexStreams> stream_strides{};
    for (const auto& attribute : program.attributes) {
        if (attribute.stream_index >= kMaximumVertexStreams || attribute.location >= physical_properties_.limits.maxVertexInputAttributes ||
            attribute.component_count == 0U || attribute.component_count > 4U ||
            attribute.stride == 0U ||
            attribute.stride > physical_properties_.limits.maxVertexInputBindingStride ||
            attribute.offset > physical_properties_.limits.maxVertexInputAttributeOffset ||
            scalar_size(attribute.scalar_type) == 0U ||
            !locations.insert(attribute.location).second)
            return fail(Error::InvalidValue, "Vulkan vertex attribute layout is invalid or duplicated");
        if (stream_strides[attribute.stream_index] != 0U &&
            stream_strides[attribute.stream_index] != attribute.stride)
            return fail(Error::InvalidValue, "Attributes in one guest vertex stream disagree on stride");
        stream_strides[attribute.stream_index] = attribute.stride;
        const std::uint64_t attribute_end =
            static_cast<std::uint64_t>(attribute.offset) +
            static_cast<std::uint64_t>(scalar_size(attribute.scalar_type)) * attribute.component_count;
        if (attribute_end > attribute.stride)
            return fail(Error::InvalidValue, "Vulkan vertex attribute extends past its guest stream stride");
        if (vertex_format(attribute.scalar_type, attribute.component_count, attribute.normalized) == VK_FORMAT_UNDEFINED)
            return fail(Error::Unsupported, "Vulkan vertex scalar type is not supported");
    }

    ProgramState state;
    state.attributes = program.attributes;
    state.state = program.state;
    VkShaderModuleCreateInfo shader_info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    shader_info.codeSize = program.vertex_spirv.size() * sizeof(std::uint32_t);
    shader_info.pCode = program.vertex_spirv.data();
    VkResult result = vkCreateShaderModule(context_.device, &shader_info, nullptr, &state.vertex_shader);
    if (result != VK_SUCCESS) return fail_vk(result, "vkCreateShaderModule(vertex)");
    shader_info.codeSize = program.fragment_spirv.size() * sizeof(std::uint32_t);
    shader_info.pCode = program.fragment_spirv.data();
    result = vkCreateShaderModule(context_.device, &shader_info, nullptr, &state.fragment_shader);
    if (result != VK_SUCCESS) {
        destroy_program(state);
        return fail_vk(result, "vkCreateShaderModule(fragment)");
    }
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    result = vkCreatePipelineLayout(context_.device, &layout, nullptr, &state.layout);
    if (result != VK_SUCCESS) {
        destroy_program(state);
        return fail_vk(result, "vkCreatePipelineLayout");
    }
    try {
        programs_.emplace(key, std::move(state));
    } catch (const std::bad_alloc&) {
        destroy_program(state);
        return fail(Error::OutOfMemory, "Host allocation failed registering Vulkan translated program");
    }
    return Error::None;
}

Error VulkanBackend::unregister_translated_program(
    std::uint32_t vertex_program, std::uint32_t fragment_program) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "Vulkan GXM backend is not initialized");
    if (!on_owner_thread()) return fail(Error::ResourceBusy, "Vulkan backend called from a non-owner thread");
    const auto program = programs_.find(program_key(vertex_program, fragment_program));
    if (program == programs_.end()) return fail(Error::InvalidHandle, "Unknown translated Vulkan program pair");
    const VkResult idle = vkQueueWaitIdle(context_.graphics_queue);
    if (idle != VK_SUCCESS) return fail_vk(idle, "vkQueueWaitIdle(program release)");
    destroy_program(program->second);
    programs_.erase(program);
    return Error::None;
}

Error VulkanBackend::create_pipeline(
    ProgramState& program, VkPrimitiveTopology topology, VkPipeline& pipeline) noexcept {
    pipeline = VK_NULL_HANDLE;
    try {
        std::array<VkVertexInputBindingDescription, kMaximumVertexStreams> binding_storage{};
        std::array<bool, kMaximumVertexStreams> binding_used{};
        std::vector<VkVertexInputAttributeDescription> attributes;
        attributes.reserve(program.attributes.size());
        for (const auto& attribute : program.attributes) {
            auto& binding = binding_storage[attribute.stream_index];
            if (!binding_used[attribute.stream_index]) {
                binding.binding = attribute.stream_index;
                binding.stride = attribute.stride;
                binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
                binding_used[attribute.stream_index] = true;
            } else if (binding.stride != attribute.stride) {
                return fail(Error::InvalidValue, "Inconsistent Vulkan vertex stream stride");
            }
            VkVertexInputAttributeDescription description{};
            description.location = attribute.location;
            description.binding = attribute.stream_index;
            description.format = vertex_format(
                attribute.scalar_type, attribute.component_count, attribute.normalized);
            description.offset = attribute.offset;
            attributes.push_back(description);
        }
        std::vector<VkVertexInputBindingDescription> bindings;
        bindings.reserve(kMaximumVertexStreams);
        for (std::size_t i = 0U; i < binding_used.size(); ++i)
            if (binding_used[i]) bindings.push_back(binding_storage[i]);

        const VkPipelineShaderStageCreateInfo stages[2] = {
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0U,
             VK_SHADER_STAGE_VERTEX_BIT, program.vertex_shader, "main", nullptr},
            {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0U,
             VK_SHADER_STAGE_FRAGMENT_BIT, program.fragment_shader, "main", nullptr}
        };
        VkPipelineVertexInputStateCreateInfo vertex_input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        vertex_input.vertexBindingDescriptionCount = static_cast<std::uint32_t>(bindings.size());
        vertex_input.pVertexBindingDescriptions = bindings.data();
        vertex_input.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(attributes.size());
        vertex_input.pVertexAttributeDescriptions = attributes.data();

        VkPipelineInputAssemblyStateCreateInfo input_assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        input_assembly.topology = topology;
        input_assembly.primitiveRestartEnable = VK_FALSE;

        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1U;
        viewport.scissorCount = 1U;

        VkPipelineRasterizationStateCreateInfo rasterization{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rasterization.depthClampEnable = VK_FALSE;
        rasterization.rasterizerDiscardEnable = VK_FALSE;
        rasterization.polygonMode = VK_POLYGON_MODE_FILL;
        rasterization.cullMode = cull_mode(program.state.cull_mode);
        rasterization.frontFace = program.state.clockwise_front_face
            ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterization.depthBiasEnable = VK_FALSE;
        rasterization.lineWidth = 1.0F;

        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        depth.depthTestEnable = program.state.depth_test ? VK_TRUE : VK_FALSE;
        depth.depthWriteEnable = program.state.depth_write ? VK_TRUE : VK_FALSE;
        depth.depthCompareOp = depth_compare(program.state.depth_function);
        depth.depthBoundsTestEnable = VK_FALSE;
        depth.stencilTestEnable = VK_FALSE;

        VkPipelineColorBlendAttachmentState blend{};
        blend.blendEnable = program.state.blend ? VK_TRUE : VK_FALSE;
        blend.srcColorBlendFactor = blend_factor(program.state.source_blend);
        blend.dstColorBlendFactor = blend_factor(program.state.destination_blend);
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = blend.srcColorBlendFactor;
        blend.dstAlphaBlendFactor = blend.dstColorBlendFactor;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
        blend.colorWriteMask =
            VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
            VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo color_blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        color_blend.attachmentCount = 1U;
        color_blend.pAttachments = &blend;

        const VkDynamicState dynamic_values[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2U;
        dynamic.pDynamicStates = dynamic_values;

        VkGraphicsPipelineCreateInfo create{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        create.stageCount = 2U;
        create.pStages = stages;
        create.pVertexInputState = &vertex_input;
        create.pInputAssemblyState = &input_assembly;
        create.pViewportState = &viewport;
        create.pRasterizationState = &rasterization;
        create.pMultisampleState = &multisample;
        create.pDepthStencilState = &depth;
        create.pColorBlendState = &color_blend;
        create.pDynamicState = &dynamic;
        create.layout = program.layout;
        create.renderPass = render_pass_;
        create.subpass = 0U;
        return fail_vk(vkCreateGraphicsPipelines(
            context_.device, VK_NULL_HANDLE, 1U, &create, nullptr, &pipeline),
            "vkCreateGraphicsPipelines");
    } catch (const std::bad_alloc&) {
        return fail(Error::OutOfMemory, "Host allocation failed while describing Vulkan graphics pipeline");
    } catch (...) {
        return fail(Error::BackendFailure, "Unexpected host exception while creating Vulkan graphics pipeline");
    }
}

Error VulkanBackend::submit_scene(
    const ScenePacket& scene, armv7::VirtualMemory& guest_memory) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "Vulkan GXM backend is not initialized");
    if (!on_owner_thread()) return fail(Error::ResourceBusy, "Vulkan backend called from a non-owner thread");
    const auto context = contexts_.find(scene.context_handle);
    const auto target_it = targets_.find(scene.render_target_handle);
    if (context == contexts_.end()) return fail(Error::InvalidHandle, "Scene references an unknown Vulkan GXM context");
    if (target_it == targets_.end()) return fail(Error::InvalidHandle, "Scene references an unknown Vulkan render target");
    if (scene.flags != 0U)
        return fail(Error::Unsupported, "Vulkan backend stage does not implement non-zero GXM scene flags");
    if (scene.vertex_sync_object != 0U || scene.fragment_sync_object != 0U ||
        scene.color_surface != 0U || scene.depth_stencil_surface != 0U)
        return fail(Error::Unsupported, "Vita sync objects and PBE/ZLS surface decoding are not implemented in this Vulkan stage");
    if (scene.draws.size() > kMaximumDrawsPerScene)
        return fail(Error::InvalidValue, "Vulkan scene exceeds the configured draw-count bound");

    TargetState& target = target_it->second;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool render_pass_started = false;
    std::vector<BufferResource> transient_buffers;
    const auto cleanup = [&]() noexcept {
        if (render_pass_started && command_buffer != VK_NULL_HANDLE) {
            vkCmdEndRenderPass(command_buffer);
            render_pass_started = false;
        }
        if (fence != VK_NULL_HANDLE) vkDestroyFence(context_.device, fence, nullptr);
        for (auto& buffer : transient_buffers) destroy_buffer(buffer);
        if (command_buffer != VK_NULL_HANDLE)
            vkFreeCommandBuffers(context_.device, context_.command_pool, 1U, &command_buffer);
    };

    try {
        VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocation.commandPool = context_.command_pool;
        allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocation.commandBufferCount = 1U;
        VkResult result = vkAllocateCommandBuffers(context_.device, &allocation, &command_buffer);
        if (result != VK_SUCCESS) return fail_vk(result, "vkAllocateCommandBuffers(scene)");

        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        result = vkBeginCommandBuffer(command_buffer, &begin);
        if (result != VK_SUCCESS) {
            cleanup();
            return fail_vk(result, "vkBeginCommandBuffer(scene)");
        }

        std::array<VkClearValue, 2U> clear_values{};
        clear_values[0].color = {{0.0F, 0.0F, 0.0F, 1.0F}};
        clear_values[1].depthStencil = {1.0F, 0U};
        VkRenderPassBeginInfo render_begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        render_begin.renderPass = render_pass_;
        render_begin.framebuffer = target.framebuffer;
        render_begin.renderArea.offset = {0, 0};
        render_begin.renderArea.extent = {target.resolution.width, target.resolution.height};
        render_begin.clearValueCount = static_cast<std::uint32_t>(clear_values.size());
        render_begin.pClearValues = clear_values.data();
        vkCmdBeginRenderPass(command_buffer, &render_begin, VK_SUBPASS_CONTENTS_INLINE);
        render_pass_started = true;

        const VkViewport viewport{
            0.0F, 0.0F,
            static_cast<float>(target.resolution.width),
            static_cast<float>(target.resolution.height),
            0.0F, 1.0F
        };
        vkCmdSetViewport(command_buffer, 0U, 1U, &viewport);
        VkRect2D scissor{{0, 0}, {target.resolution.width, target.resolution.height}};
        if (scene.has_valid_region) {
            scissor.extent.width = std::max(1U, std::min(
                scene.valid_region.x_max, target.resolution.width));
            scissor.extent.height = std::max(1U, std::min(
                scene.valid_region.y_max, target.resolution.height));
            vkCmdSetScissor(command_buffer, 0U, 1U, &scissor);
        } else {
            vkCmdSetScissor(command_buffer, 0U, 1U, &scissor);
        }

        std::uint64_t scene_vertex_bytes = 0U;
        std::uint64_t scene_index_bytes = 0U;
        std::uint64_t draws_submitted = 0U;

        for (const DrawCommand& draw : scene.draws) {
            if (draw.indices.empty()) continue;
            if (draw.indices.size() > kMaximumIndicesPerDraw)
                throw std::runtime_error("Vulkan draw index count exceeds the GXM limit");

            const auto program_it = programs_.find(program_key(
                draw.vertex_program, draw.fragment_program));
            if (program_it == programs_.end())
                throw std::runtime_error("Guest shader pair has no registered translated SPIR-V program");
            ProgramState& program = program_it->second;

            VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            bool expand_edges = false;
            if (!topology_for_primitive(draw.primitive_type, topology, expand_edges))
                throw std::runtime_error("Vulkan backend does not support the requested GXM primitive type");
            if (expand_edges && draw.indices.size() % 3U != 0U)
                throw std::runtime_error("Triangle-edge draw index count is not divisible by three");

            std::vector<std::uint32_t> indices;
            const std::vector<std::uint32_t>* index_data = &draw.indices;
            if (expand_edges) {
                indices.reserve(draw.indices.size() * 2U);
                for (std::size_t i = 0U; i < draw.indices.size(); i += 3U) {
                    const std::uint32_t a = draw.indices[i];
                    const std::uint32_t b = draw.indices[i + 1U];
                    const std::uint32_t c = draw.indices[i + 2U];
                    indices.insert(indices.end(), {a, b, b, c, c, a});
                }
                index_data = &indices;
            }

            VkPipeline pipeline = VK_NULL_HANDLE;
            const auto existing_pipeline = program.pipelines.find(topology);
            if (existing_pipeline != program.pipelines.end()) {
                pipeline = existing_pipeline->second;
            } else {
                const Error pipeline_status = create_pipeline(program, topology, pipeline);
                if (pipeline_status != Error::None) {
                    cleanup();
                    return pipeline_status;
                }
                try {
                    program.pipelines.emplace(topology, pipeline);
                } catch (const std::bad_alloc&) {
                    vkDestroyPipeline(context_.device, pipeline, nullptr);
                    cleanup();
                    return fail(Error::OutOfMemory, "Host allocation failed caching Vulkan graphics pipeline");
                }
            }

            const std::uint32_t largest_index = max_index(draw.indices);
            std::array<std::uint64_t, kMaximumVertexStreams> stream_sizes{};
            for (const auto& attribute : program.attributes) {
                if (attribute.stream_index >= kMaximumVertexStreams ||
                    draw.vertex_streams[attribute.stream_index] == 0U)
                    throw std::runtime_error("Vulkan draw omits a required guest vertex stream");
                const std::uint64_t element_size =
                    static_cast<std::uint64_t>(scalar_size(attribute.scalar_type)) *
                    attribute.component_count;
                const std::uint64_t required =
                    static_cast<std::uint64_t>(attribute.offset) +
                    static_cast<std::uint64_t>(largest_index) * attribute.stride + element_size;
                if (required > std::numeric_limits<std::uint32_t>::max())
                    throw std::runtime_error("Required guest vertex stream range overflows 32-bit guest memory");
                stream_sizes[attribute.stream_index] =
                    std::max(stream_sizes[attribute.stream_index], required);
            }

            std::array<VkBuffer, kMaximumVertexStreams> stream_buffers{};
            std::array<VkDeviceSize, kMaximumVertexStreams> stream_offsets{};
            std::vector<std::uint32_t> used_streams;
            for (std::uint32_t stream = 0U; stream < kMaximumVertexStreams; ++stream) {
                if (stream_sizes[stream] == 0U) continue;
                if (stream_sizes[stream] > config_.maximum_guest_upload_bytes_per_scene -
                        std::min<std::uint64_t>(config_.maximum_guest_upload_bytes_per_scene, scene_vertex_bytes))
                    throw std::runtime_error("Vulkan guest vertex upload exceeds the configured per-scene budget");
                const std::uint32_t address = draw.vertex_streams[stream];
                if (!valid_guest_range(guest_memory, address, stream_sizes[stream],
                                       armv7::MemoryAccess::Read))
                    throw std::runtime_error("Guest vertex stream is not fully User-readable");
                std::vector<std::uint8_t> snapshot(static_cast<std::size_t>(stream_sizes[stream]));
                for (std::size_t byte = 0U; byte < snapshot.size(); ++byte) {
                    const std::uint64_t current = static_cast<std::uint64_t>(address) + byte;
                    if (current > std::numeric_limits<std::uint32_t>::max())
                        throw std::runtime_error("Guest vertex stream address wraps");
                    snapshot[byte] = guest_memory.read8(
                        static_cast<std::uint32_t>(current), armv7::MemoryPrivilege::User);
                }
                BufferResource buffer;
                const Error buffer_status = create_buffer(
                    snapshot.data(), snapshot.size(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, buffer);
                if (buffer_status != Error::None) {
                    cleanup();
                    return buffer_status;
                }
                try { transient_buffers.push_back(buffer); }
                catch (...) { destroy_buffer(buffer); throw; }
                stream_buffers[stream] = buffer.buffer;
                used_streams.push_back(stream);
                scene_vertex_bytes += stream_sizes[stream];
            }

            const std::uint64_t index_bytes =
                static_cast<std::uint64_t>(index_data->size()) * sizeof(std::uint32_t);
            if (index_bytes > config_.maximum_guest_upload_bytes_per_scene -
                    std::min<std::uint64_t>(config_.maximum_guest_upload_bytes_per_scene, scene_index_bytes) ||
                scene_vertex_bytes + scene_index_bytes + index_bytes >
                    config_.maximum_guest_upload_bytes_per_scene)
                throw std::runtime_error("Vulkan guest index/vertex upload exceeds the configured scene budget");
            BufferResource index_buffer;
            const Error index_status = create_buffer(
                index_data->data(), index_bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, index_buffer);
            if (index_status != Error::None) {
                cleanup();
                return index_status;
            }
            try { transient_buffers.push_back(index_buffer); }
            catch (...) { destroy_buffer(index_buffer); throw; }
            scene_index_bytes += index_bytes;

            vkCmdBindPipeline(command_buffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            for (const std::uint32_t stream : used_streams) {
                const VkBuffer buffer = stream_buffers[stream];
                vkCmdBindVertexBuffers(command_buffer, stream, 1U, &buffer, &stream_offsets[stream]);
            }
            vkCmdBindIndexBuffer(command_buffer, index_buffer.buffer, 0U, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(command_buffer, static_cast<std::uint32_t>(index_data->size()), 1U, 0U, 0, 0U);
            ++draws_submitted;
        }

        vkCmdEndRenderPass(command_buffer);
        render_pass_started = false;
        result = vkEndCommandBuffer(command_buffer);
        if (result != VK_SUCCESS) {
            cleanup();
            return fail_vk(result, "vkEndCommandBuffer(scene)");
        }

        VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        result = vkCreateFence(context_.device, &fence_info, nullptr, &fence);
        if (result != VK_SUCCESS) {
            cleanup();
            return fail_vk(result, "vkCreateFence(scene)");
        }
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1U;
        submit.pCommandBuffers = &command_buffer;
        result = vkQueueSubmit(context_.graphics_queue, 1U, &submit, fence);
        if (result != VK_SUCCESS) {
            cleanup();
            return fail_vk(result, "vkQueueSubmit(scene)");
        }
        result = vkWaitForFences(context_.device, 1U, &fence, VK_TRUE, std::numeric_limits<std::uint64_t>::max());
        if (result != VK_SUCCESS) {
            // The submission may still reference transient buffers; drain the queue before freeing them.
            (void)vkQueueWaitIdle(context_.graphics_queue);
            cleanup();
            return fail_vk(result, "vkWaitForFences(scene)");
        }
        cleanup();
        ++stats_.submitted_scenes;
        stats_.submitted_draws += draws_submitted;
        stats_.uploaded_vertex_bytes += scene_vertex_bytes;
        stats_.uploaded_index_bytes += scene_index_bytes;
        last_error_.clear();
        return Error::None;
    } catch (const armv7::MemoryFault& error) {
        cleanup();
        return fail(Error::GuestMemoryFault, error.what());
    } catch (const std::bad_alloc&) {
        cleanup();
        return fail(Error::OutOfMemory, "Host allocation failed while preparing Vulkan guest scene");
    } catch (const std::exception& error) {
        cleanup();
        return fail(Error::Unsupported, error.what());
    } catch (...) {
        cleanup();
        return fail(Error::BackendFailure, "Unknown exception while submitting Vulkan guest scene");
    }
}

Error VulkanBackend::record_present_blit(
    std::uint32_t render_target_handle, VkCommandBuffer command_buffer,
    VkImage destination_image, VkImageLayout destination_old_layout,
    VkImageLayout destination_final_layout, std::uint32_t output_width,
    std::uint32_t output_height) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "Vulkan GXM backend is not initialized");
    if (!on_owner_thread()) return fail(Error::ResourceBusy, "Vulkan backend called from a non-owner thread");
    if (command_buffer == VK_NULL_HANDLE || destination_image == VK_NULL_HANDLE ||
        output_width == 0U || output_height == 0U ||
        output_width > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()) ||
        output_height > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max()))
        return fail(Error::InvalidValue, "Vulkan presentation command buffer, image and dimensions are required");
    const auto target_it = targets_.find(render_target_handle);
    if (target_it == targets_.end()) return fail(Error::InvalidHandle, "Unknown Vulkan render target");

    TargetState& target = target_it->second;
    VkImageMemoryBarrier source_to_transfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    source_to_transfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    source_to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    source_to_transfer.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    source_to_transfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    source_to_transfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    source_to_transfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    source_to_transfer.image = target.color.image;
    source_to_transfer.subresourceRange = {
        VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U
    };

    VkImageMemoryBarrier destination_to_transfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    destination_to_transfer.srcAccessMask = destination_access_for_layout(destination_old_layout);
    destination_to_transfer.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    destination_to_transfer.oldLayout = destination_old_layout;
    destination_to_transfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    destination_to_transfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    destination_to_transfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    destination_to_transfer.image = destination_image;
    destination_to_transfer.subresourceRange = {
        VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U
    };

    vkCmdPipelineBarrier(command_buffer,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0U, 0U, nullptr, 0U, nullptr,
        1U, &source_to_transfer);
    vkCmdPipelineBarrier(command_buffer,
        destination_stage_for_layout(destination_old_layout),
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0U, 0U, nullptr, 0U, nullptr,
        1U, &destination_to_transfer);

    const VkClearColorValue black{{0.0F, 0.0F, 0.0F, 1.0F}};
    const VkImageSubresourceRange color_range{VK_IMAGE_ASPECT_COLOR_BIT, 0U, 1U, 0U, 1U};
    vkCmdClearColorImage(command_buffer, destination_image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1U, &color_range);

    const double scale = std::min(
        static_cast<double>(output_width) / target.resolution.width,
        static_cast<double>(output_height) / target.resolution.height);
    const std::uint32_t fitted_width = std::max(1U, static_cast<std::uint32_t>(
        std::floor(target.resolution.width * scale)));
    const std::uint32_t fitted_height = std::max(1U, static_cast<std::uint32_t>(
        std::floor(target.resolution.height * scale)));
    const std::int32_t x = static_cast<std::int32_t>((output_width - fitted_width) / 2U);
    const std::int32_t y = static_cast<std::int32_t>((output_height - fitted_height) / 2U);

    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U};
    blit.srcOffsets[0] = {0, 0, 0};
    blit.srcOffsets[1] = {
        static_cast<std::int32_t>(target.resolution.width),
        static_cast<std::int32_t>(target.resolution.height), 1
    };
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0U, 0U, 1U};
    blit.dstOffsets[0] = {x, y, 0};
    blit.dstOffsets[1] = {
        x + static_cast<std::int32_t>(fitted_width),
        y + static_cast<std::int32_t>(fitted_height), 1
    };
    vkCmdBlitImage(command_buffer, target.color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        destination_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1U, &blit, VK_FILTER_LINEAR);

    VkImageMemoryBarrier destination_from_transfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    destination_from_transfer.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    destination_from_transfer.dstAccessMask = destination_access_for_layout(destination_final_layout);
    destination_from_transfer.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    destination_from_transfer.newLayout = destination_final_layout;
    destination_from_transfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    destination_from_transfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    destination_from_transfer.image = destination_image;
    destination_from_transfer.subresourceRange = color_range;
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
        destination_stage_for_layout(destination_final_layout), 0U,
        0U, nullptr, 0U, nullptr, 1U, &destination_from_transfer);

    VkImageMemoryBarrier source_from_transfer{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    source_from_transfer.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    source_from_transfer.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    source_from_transfer.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    source_from_transfer.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    source_from_transfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    source_from_transfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    source_from_transfer.image = target.color.image;
    source_from_transfer.subresourceRange = color_range;
    vkCmdPipelineBarrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0U,
        0U, nullptr, 0U, nullptr, 1U, &source_from_transfer);

    ++stats_.presented_blits_recorded;
    last_error_.clear();
    return Error::None;
}

VulkanScaledResolution VulkanBackend::target_resolution(std::uint32_t handle) const noexcept {
    std::lock_guard lock(mutex_);
    const auto target = targets_.find(handle);
    return target == targets_.end() ? VulkanScaledResolution{} : target->second.resolution;
}

VulkanBackendStats VulkanBackend::stats() const noexcept {
    std::lock_guard lock(mutex_);
    return stats_;
}

std::string VulkanBackend::last_error() const {
    std::lock_guard lock(mutex_);
    return last_error_;
}

} // namespace vitabru::gxm
