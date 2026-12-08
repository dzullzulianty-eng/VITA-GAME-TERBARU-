#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace vitabru::gxm::abi {

// Vita is an ARMv7 32-bit guest. Never use host pointers in these structures.
struct InitializeParams32 {
    std::uint32_t flags;
    std::uint32_t display_queue_max_pending_count;
    std::uint32_t display_queue_callback;
    std::uint32_t display_queue_callback_data_size;
    std::uint32_t parameter_buffer_size;
};

struct ContextParams32 {
    std::uint32_t host_mem;
    std::uint32_t host_mem_size;
    std::uint32_t vdm_ring_buffer_mem;
    std::uint32_t vdm_ring_buffer_mem_size;
    std::uint32_t vertex_ring_buffer_mem;
    std::uint32_t vertex_ring_buffer_mem_size;
    std::uint32_t fragment_ring_buffer_mem;
    std::uint32_t fragment_ring_buffer_mem_size;
    std::uint32_t fragment_usse_ring_buffer_mem;
    std::uint32_t fragment_usse_ring_buffer_mem_size;
    std::uint32_t fragment_usse_ring_buffer_offset;
};

struct RenderTargetParams32 {
    std::uint32_t flags;
    std::uint16_t width;
    std::uint16_t height;
    std::uint16_t scenes_per_frame;
    std::uint16_t multisample_mode;
    std::uint32_t multisample_locations;
    std::uint32_t driver_mem_block;
};

struct ValidRegion32 {
    std::uint32_t x_max;
    std::uint32_t y_max;
};

struct Notification32 {
    std::uint32_t address;
    std::uint32_t value;
};

struct DepthStencilSurface32 {
    std::uint32_t zls_control;
    std::uint32_t depth_data;
    std::uint32_t stencil_data;
    std::uint32_t background_depth_bits;
    std::uint32_t background_control;
};

// The GXM color-surface ABI embeds a 16-byte SceGxmTexture after eight words.
using ColorSurfaceWords = std::array<std::uint32_t, 12>;

inline constexpr std::size_t kInitializeParamsSize = 0x14U;
inline constexpr std::size_t kContextParamsSize = 0x2CU;
inline constexpr std::size_t kRenderTargetParamsSize = 0x14U;
inline constexpr std::size_t kValidRegionSize = 0x08U;
inline constexpr std::size_t kNotificationSize = 0x08U;
inline constexpr std::size_t kColorSurfaceSize = 0x30U;
inline constexpr std::size_t kDepthStencilSurfaceSize = 0x14U;

static_assert(sizeof(InitializeParams32) == kInitializeParamsSize);
static_assert(sizeof(ContextParams32) == kContextParamsSize);
static_assert(sizeof(RenderTargetParams32) == kRenderTargetParamsSize);
static_assert(sizeof(ValidRegion32) == kValidRegionSize);
static_assert(sizeof(Notification32) == kNotificationSize);
static_assert(sizeof(ColorSurfaceWords) == kColorSurfaceSize);
static_assert(sizeof(DepthStencilSurface32) == kDepthStencilSurfaceSize);

} // namespace vitabru::gxm::abi
