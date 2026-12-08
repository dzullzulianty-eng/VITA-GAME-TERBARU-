#include "vitabru/gxm/runtime.hpp"

#include <algorithm>
#include <exception>
#include <limits>
#include <new>
#include <utility>

namespace vitabru::gxm {
namespace {

using armv7::MemoryAccess;
using armv7::MemoryPrivilege;

constexpr std::uint32_t kSceGxmErrorBase = 0x805B0000U;
constexpr std::uint32_t kInitializeParameterBufferMinimum = 0x00040000U;
constexpr std::uint32_t kInitializeParameterBufferAlignmentMask = 0x0003FFFFU;
constexpr std::uint32_t kMinimumContextHostMemory = 0x00000800U;
constexpr std::uint32_t kRenderTargetCustomMultisampleLocations = 0x00000001U;
constexpr std::uint32_t kPrimitiveTriangles = 0x00000000U;
constexpr std::uint32_t kPrimitiveLines = 0x04000000U;
constexpr std::uint32_t kPrimitivePoints = 0x08000000U;
constexpr std::uint32_t kPrimitiveTriangleStrip = 0x0C000000U;
constexpr std::uint32_t kPrimitiveTriangleFan = 0x10000000U;
constexpr std::uint32_t kPrimitiveTriangleEdges = 0x14000000U;
constexpr std::uint32_t kIndexFormatU16 = 0x00000000U;
constexpr std::uint32_t kIndexFormatU32 = 0x01000000U;
constexpr std::uint32_t kAllowedBeginSceneFlags = 0x0000000FU;

[[nodiscard]] bool is_supported_primitive(std::uint32_t primitive) noexcept {
    switch (primitive) {
    case kPrimitiveTriangles:
    case kPrimitiveLines:
    case kPrimitivePoints:
    case kPrimitiveTriangleStrip:
    case kPrimitiveTriangleFan:
    case kPrimitiveTriangleEdges:
        return true;
    default:
        return false;
    }
}

[[nodiscard]] Result make_result(Error error, std::string message, std::uint32_t handle = 0U) {
    return {error, std::move(message), handle};
}

} // namespace

std::uint32_t sce_error_code(Error error) noexcept {
    switch (error) {
    case Error::None: return 0U;
    case Error::NotInitialized: return kSceGxmErrorBase + 0x00U;
    case Error::AlreadyInitialized: return kSceGxmErrorBase + 0x01U;
    case Error::OutOfMemory: return kSceGxmErrorBase + 0x02U;
    case Error::InvalidValue: return kSceGxmErrorBase + 0x03U;
    case Error::InvalidPointer:
    case Error::InvalidHandle:
    case Error::GuestMemoryFault: return kSceGxmErrorBase + 0x04U;
    case Error::InvalidAlignment: return kSceGxmErrorBase + 0x05U;
    case Error::NotWithinScene: return kSceGxmErrorBase + 0x06U;
    case Error::WithinScene:
    case Error::ResourceBusy: return kSceGxmErrorBase + 0x07U;
    case Error::NullProgram: return kSceGxmErrorBase + 0x08U;
    case Error::Unsupported: return kSceGxmErrorBase + 0x09U;
    case Error::InvalidIndexCount: return kSceGxmErrorBase + 0x0DU;
    case Error::BackendFailure: return kSceGxmErrorBase + 0x17U;
    case Error::OutOfRenderTargets: return kSceGxmErrorBase + 0x27U;
    }
    return kSceGxmErrorBase + 0x03U;
}

const char* error_name(Error error) noexcept {
    switch (error) {
    case Error::None: return "none";
    case Error::NotInitialized: return "not-initialized";
    case Error::AlreadyInitialized: return "already-initialized";
    case Error::InvalidPointer: return "invalid-pointer";
    case Error::InvalidValue: return "invalid-value";
    case Error::InvalidAlignment: return "invalid-alignment";
    case Error::NotWithinScene: return "not-within-scene";
    case Error::WithinScene: return "within-scene";
    case Error::NullProgram: return "null-program";
    case Error::Unsupported: return "unsupported";
    case Error::InvalidIndexCount: return "invalid-index-count";
    case Error::InvalidHandle: return "invalid-handle";
    case Error::GuestMemoryFault: return "guest-memory-fault";
    case Error::BackendFailure: return "backend-failure";
    case Error::ResourceBusy: return "resource-busy";
    case Error::OutOfMemory: return "out-of-memory";
    case Error::OutOfRenderTargets: return "out-of-render-targets";
    }
    return "unknown";
}

Runtime::Runtime(armv7::VirtualMemory& guest_memory, Backend& backend) noexcept
    : guest_memory_(guest_memory), backend_(backend) {}

bool Runtime::validate_guest_range(std::uint32_t address, std::uint64_t size,
                                   MemoryAccess access) const noexcept {
    constexpr std::uint64_t address_space_end = std::uint64_t{1} << 32U;
    if (address == 0U || size == 0U) return false;
    const std::uint64_t end = static_cast<std::uint64_t>(address) + size;
    if (end > address_space_end) return false;

    std::uint64_t cursor = address;
    try {
        while (cursor < end) {
            const auto translation = guest_memory_.translate(
                static_cast<std::uint32_t>(cursor), access, MemoryPrivilege::User);
            const std::uint64_t mapping_end =
                static_cast<std::uint64_t>(translation.virtual_mapping_base) + translation.mapping_size;
            if (mapping_end <= cursor) return false;
            cursor = std::min(end, mapping_end);
        }
    } catch (...) {
        return false;
    }
    return true;
}

bool Runtime::validate_guest_buffer_pair(std::uint32_t address, std::uint32_t size) const noexcept {
    if (address == 0U || size == 0U) return address == 0U && size == 0U;
    return validate_guest_range(address, size, MemoryAccess::Read) &&
           validate_guest_range(address, size, MemoryAccess::Write);
}

std::uint16_t Runtime::read_u16(std::uint32_t address) const {
    return guest_memory_.read16(address, MemoryPrivilege::User);
}

std::uint32_t Runtime::read_u32(std::uint32_t address) const {
    return guest_memory_.read32(address, MemoryPrivilege::User);
}

Result Runtime::failure(Error error, const char* message) const {
    return make_result(error, message);
}

Result Runtime::backend_failure(Error error, const char* operation) const {
    if (error == Error::None) return {};
    return make_result(error, std::string(operation) + ": backend rejected operation (" + error_name(error) + ")");
}

Result Runtime::initialize(std::uint32_t guest_params_address) {
    std::lock_guard lock(mutex_);
    if (initialized_) return failure(Error::AlreadyInitialized, "GXM is already initialized");
    if ((guest_params_address & 3U) != 0U)
        return failure(Error::InvalidAlignment, "SceGxmInitializeParams is not 4-byte aligned");
    if (!validate_guest_range(guest_params_address, abi::kInitializeParamsSize, MemoryAccess::Read))
        return failure(Error::InvalidPointer, "SceGxmInitializeParams is not readable by guest user mode");

    try {
        const abi::InitializeParams32 params{
            read_u32(guest_params_address + 0U),
            read_u32(guest_params_address + 4U),
            read_u32(guest_params_address + 8U),
            read_u32(guest_params_address + 12U),
            read_u32(guest_params_address + 16U)
        };

        // The standard sceGxmInitialize entry point documents DEFAULT flags only.
        if (params.flags != 0U)
            return failure(Error::Unsupported, "Only SCE_GXM_INITIALIZE_FLAG_DEFAULT is implemented");
        if (params.parameter_buffer_size < kInitializeParameterBufferMinimum ||
            (params.parameter_buffer_size & kInitializeParameterBufferAlignmentMask) != 0U)
            return failure(Error::InvalidValue, "GXM parameter buffer size is below 0x40000 or not 0x40000-aligned");
        if (params.display_queue_callback != 0U)
            return failure(Error::Unsupported, "Guest display-queue callbacks are not implemented in this stage");
        if (params.display_queue_callback_data_size != 0U &&
            params.display_queue_max_pending_count >
                0x200U / params.display_queue_callback_data_size)
            return failure(Error::InvalidValue, "Display queue callback payload exceeds the documented fixed limit");

        InitializeInfo info;
        info.flags = params.flags;
        info.display_queue_max_pending_count = params.display_queue_max_pending_count;
        info.display_queue_callback_data_size = params.display_queue_callback_data_size;
        info.parameter_buffer_size = params.parameter_buffer_size;
        const Error backend_status = backend_.initialize(info);
        if (backend_status != Error::None) return backend_failure(backend_status, "GXM initialize");

        initialize_info_ = info;
        initialized_ = true;
        return {};
    } catch (const std::bad_alloc&) {
        return failure(Error::OutOfMemory, "Host allocation failed while initializing GXM");
    } catch (const std::exception& error) {
        return make_result(Error::GuestMemoryFault, std::string("Unable to read GXM initialize parameters: ") + error.what());
    }
}

Result Runtime::terminate() {
    std::lock_guard lock(mutex_);
    if (!initialized_) return failure(Error::NotInitialized, "GXM is not initialized");
    if (!contexts_.empty() || !render_targets_.empty())
        return failure(Error::ResourceBusy, "Destroy GXM contexts and render targets before terminate");
    const Error backend_status = backend_.terminate();
    if (backend_status != Error::None) return backend_failure(backend_status, "GXM terminate");
    initialized_ = false;
    initialize_info_ = {};
    return {};
}

Result Runtime::create_context(std::uint32_t guest_params_address) {
    std::lock_guard lock(mutex_);
    if (!initialized_) return failure(Error::NotInitialized, "GXM is not initialized");
    if ((guest_params_address & 3U) != 0U)
        return failure(Error::InvalidAlignment, "SceGxmContextParams is not 4-byte aligned");
    if (!validate_guest_range(guest_params_address, abi::kContextParamsSize, MemoryAccess::Read))
        return failure(Error::InvalidPointer, "SceGxmContextParams is not readable by guest user mode");
    if (next_context_handle_ == 0U)
        return failure(Error::OutOfMemory, "GXM context handle space is exhausted");

    const std::uint32_t handle = next_context_handle_;
    bool backend_created = false;
    try {
        const abi::ContextParams32 p{
            read_u32(guest_params_address + 0U),  read_u32(guest_params_address + 4U),
            read_u32(guest_params_address + 8U),  read_u32(guest_params_address + 12U),
            read_u32(guest_params_address + 16U), read_u32(guest_params_address + 20U),
            read_u32(guest_params_address + 24U), read_u32(guest_params_address + 28U),
            read_u32(guest_params_address + 32U), read_u32(guest_params_address + 36U),
            read_u32(guest_params_address + 40U)
        };
        if (p.host_mem == 0U || p.host_mem_size < kMinimumContextHostMemory)
            return failure(Error::InvalidValue, "GXM context host memory must be at least 2 KiB");
        if (!validate_guest_buffer_pair(p.host_mem, p.host_mem_size) ||
            !validate_guest_buffer_pair(p.vdm_ring_buffer_mem, p.vdm_ring_buffer_mem_size) ||
            !validate_guest_buffer_pair(p.vertex_ring_buffer_mem, p.vertex_ring_buffer_mem_size) ||
            !validate_guest_buffer_pair(p.fragment_ring_buffer_mem, p.fragment_ring_buffer_mem_size) ||
            !validate_guest_buffer_pair(p.fragment_usse_ring_buffer_mem, p.fragment_usse_ring_buffer_mem_size))
            return failure(Error::InvalidPointer, "A GXM context buffer pair is inconsistent or not user-readable/writable");

        ContextInfo info;
        info.host_mem = p.host_mem;
        info.host_mem_size = p.host_mem_size;
        info.vdm_ring_buffer_mem = p.vdm_ring_buffer_mem;
        info.vdm_ring_buffer_mem_size = p.vdm_ring_buffer_mem_size;
        info.vertex_ring_buffer_mem = p.vertex_ring_buffer_mem;
        info.vertex_ring_buffer_mem_size = p.vertex_ring_buffer_mem_size;
        info.fragment_ring_buffer_mem = p.fragment_ring_buffer_mem;
        info.fragment_ring_buffer_mem_size = p.fragment_ring_buffer_mem_size;
        info.fragment_usse_ring_buffer_mem = p.fragment_usse_ring_buffer_mem;
        info.fragment_usse_ring_buffer_mem_size = p.fragment_usse_ring_buffer_mem_size;
        info.fragment_usse_ring_buffer_offset = p.fragment_usse_ring_buffer_offset;

        const Error backend_status = backend_.create_context(handle, info);
        if (backend_status != Error::None) return backend_failure(backend_status, "GXM create context");
        backend_created = true;

        ContextState state;
        state.info = info;
        contexts_.emplace(handle, std::move(state));
        ++next_context_handle_;
        return make_result(Error::None, {}, handle);
    } catch (const std::bad_alloc&) {
        if (backend_created) (void)backend_.destroy_context(handle);
        return failure(Error::OutOfMemory, "Host allocation failed while creating GXM context");
    } catch (const std::exception& error) {
        if (backend_created) {
            (void)backend_.destroy_context(handle);
            return make_result(Error::BackendFailure, std::string("GXM backend create-context exception: ") + error.what());
        }
        return make_result(Error::GuestMemoryFault, std::string("Unable to read GXM context parameters: ") + error.what());
    }
}

Result Runtime::destroy_context(std::uint32_t context_handle) {
    std::lock_guard lock(mutex_);
    const auto it = contexts_.find(context_handle);
    if (it == contexts_.end()) return failure(Error::InvalidHandle, "Unknown GXM context handle");
    if (it->second.in_scene) return failure(Error::WithinScene, "Cannot destroy a GXM context during a scene");
    const Error backend_status = backend_.destroy_context(context_handle);
    if (backend_status != Error::None) return backend_failure(backend_status, "GXM destroy context");
    contexts_.erase(it);
    return {};
}

Result Runtime::create_render_target(std::uint32_t guest_params_address) {
    std::lock_guard lock(mutex_);
    if (!initialized_) return failure(Error::NotInitialized, "GXM is not initialized");
    if (render_targets_.size() >= kMaximumRenderTargets)
        return failure(Error::OutOfRenderTargets, "GXM render-target limit reached");
    if ((guest_params_address & 3U) != 0U)
        return failure(Error::InvalidAlignment, "SceGxmRenderTargetParams is not 4-byte aligned");
    if (!validate_guest_range(guest_params_address, abi::kRenderTargetParamsSize, MemoryAccess::Read))
        return failure(Error::InvalidPointer, "SceGxmRenderTargetParams is not readable by guest user mode");
    if (next_render_target_handle_ == 0U)
        return failure(Error::OutOfRenderTargets, "GXM render-target handle space is exhausted");

    const std::uint32_t handle = next_render_target_handle_;
    bool backend_created = false;
    try {
        const std::uint32_t flags = read_u32(guest_params_address);
        const std::uint16_t width = read_u16(guest_params_address + 4U);
        const std::uint16_t height = read_u16(guest_params_address + 6U);
        const std::uint16_t scenes_per_frame = read_u16(guest_params_address + 8U);
        const std::uint16_t multisample_mode = read_u16(guest_params_address + 10U);
        const std::uint32_t multisample_locations = read_u32(guest_params_address + 12U);
        const std::uint32_t driver_mem_block = read_u32(guest_params_address + 16U);

        if ((flags & ~kRenderTargetCustomMultisampleLocations) != 0U ||
            width == 0U || height == 0U || scenes_per_frame == 0U || multisample_mode > 2U)
            return failure(Error::InvalidValue, "Render-target dimensions, flags, scenes-per-frame or multisample mode are invalid");

        RenderTargetInfo info;
        info.flags = flags;
        info.width = width;
        info.height = height;
        info.scenes_per_frame = scenes_per_frame;
        info.multisample_mode = multisample_mode;
        info.multisample_locations = multisample_locations;
        info.driver_mem_block = driver_mem_block;

        const Error backend_status = backend_.create_render_target(handle, info);
        if (backend_status != Error::None) return backend_failure(backend_status, "GXM create render target");
        backend_created = true;

        render_targets_.emplace(handle, info);
        ++next_render_target_handle_;
        return make_result(Error::None, {}, handle);
    } catch (const std::bad_alloc&) {
        if (backend_created) (void)backend_.destroy_render_target(handle);
        return failure(Error::OutOfMemory, "Host allocation failed while creating GXM render target");
    } catch (const std::exception& error) {
        if (backend_created) {
            (void)backend_.destroy_render_target(handle);
            return make_result(Error::BackendFailure, std::string("GXM backend create-render-target exception: ") + error.what());
        }
        return make_result(Error::GuestMemoryFault, std::string("Unable to read GXM render-target parameters: ") + error.what());
    }
}

Result Runtime::destroy_render_target(std::uint32_t render_target_handle) {
    std::lock_guard lock(mutex_);
    const auto it = render_targets_.find(render_target_handle);
    if (it == render_targets_.end()) return failure(Error::InvalidHandle, "Unknown GXM render-target handle");
    for (const auto& [handle, context] : contexts_) {
        (void)handle;
        if (context.in_scene && context.render_target_handle == render_target_handle)
            return failure(Error::ResourceBusy, "A GXM scene is still using this render target");
    }
    const Error backend_status = backend_.destroy_render_target(render_target_handle);
    if (backend_status != Error::None) return backend_failure(backend_status, "GXM destroy render target");
    render_targets_.erase(it);
    return {};
}

Result Runtime::begin_scene(std::uint32_t context_handle, std::uint32_t render_target_handle,
                            std::uint32_t flags, std::uint32_t valid_region_address,
                            std::uint32_t vertex_sync_object_address,
                            std::uint32_t fragment_sync_object_address,
                            std::uint32_t color_surface_address,
                            std::uint32_t depth_stencil_surface_address) {
    std::lock_guard lock(mutex_);
    if (!initialized_) return failure(Error::NotInitialized, "GXM is not initialized");
    auto context = contexts_.find(context_handle);
    if (context == contexts_.end()) return failure(Error::InvalidHandle, "Unknown GXM context handle");
    const auto target = render_targets_.find(render_target_handle);
    if (target == render_targets_.end()) return failure(Error::InvalidHandle, "Unknown GXM render-target handle");
    if ((flags & ~kAllowedBeginSceneFlags) != 0U)
        return failure(Error::InvalidValue, "sceGxmBeginScene flags contain unsupported bits");
    if (context->second.in_scene)
        return failure(Error::WithinScene, "GXM context is already within a scene");

    try {
        const ContextInfo& context_info = context->second.info;
        if (!validate_guest_buffer_pair(context_info.host_mem, context_info.host_mem_size) ||
            !validate_guest_buffer_pair(context_info.vdm_ring_buffer_mem, context_info.vdm_ring_buffer_mem_size) ||
            !validate_guest_buffer_pair(context_info.vertex_ring_buffer_mem, context_info.vertex_ring_buffer_mem_size) ||
            !validate_guest_buffer_pair(context_info.fragment_ring_buffer_mem, context_info.fragment_ring_buffer_mem_size) ||
            !validate_guest_buffer_pair(context_info.fragment_usse_ring_buffer_mem, context_info.fragment_usse_ring_buffer_mem_size))
            return failure(Error::InvalidPointer, "A GXM context buffer became inaccessible after context creation");

        ScenePacket scene;
        scene.context_handle = context_handle;
        scene.render_target_handle = render_target_handle;
        scene.flags = flags;
        scene.vertex_sync_object = vertex_sync_object_address;
        scene.fragment_sync_object = fragment_sync_object_address;
        scene.color_surface = color_surface_address;
        scene.depth_stencil_surface = depth_stencil_surface_address;

        if (valid_region_address != 0U) {
            if ((valid_region_address & 3U) != 0U)
                return failure(Error::InvalidAlignment, "SceGxmValidRegion is not 4-byte aligned");
            if (!validate_guest_range(valid_region_address, abi::kValidRegionSize, MemoryAccess::Read))
                return failure(Error::InvalidPointer, "SceGxmValidRegion is not readable");
            scene.has_valid_region = true;
            scene.valid_region = {read_u32(valid_region_address), read_u32(valid_region_address + 4U)};
            if (scene.valid_region.x_max >= target->second.width ||
                scene.valid_region.y_max >= target->second.height)
                return failure(Error::InvalidValue, "Valid region maximum is outside the render target");
        }

        if (vertex_sync_object_address != 0U &&
            !validate_guest_range(vertex_sync_object_address, sizeof(std::uint32_t), MemoryAccess::Read))
            return failure(Error::InvalidPointer, "Vertex sync-object address is not readable");
        if (fragment_sync_object_address != 0U &&
            !validate_guest_range(fragment_sync_object_address, sizeof(std::uint32_t), MemoryAccess::Read))
            return failure(Error::InvalidPointer, "Fragment sync-object address is not readable");
        if (color_surface_address != 0U &&
            !validate_guest_range(color_surface_address, abi::kColorSurfaceSize, MemoryAccess::Read))
            return failure(Error::InvalidPointer, "SceGxmColorSurface is not fully readable");
        if (depth_stencil_surface_address != 0U &&
            !validate_guest_range(depth_stencil_surface_address, abi::kDepthStencilSurfaceSize, MemoryAccess::Read))
            return failure(Error::InvalidPointer, "SceGxmDepthStencilSurface is not fully readable");

        context->second.scene = std::move(scene);
        context->second.scene_index_count = 0U;
        context->second.render_target_handle = render_target_handle;
        context->second.in_scene = true;
        return {};
    } catch (const std::bad_alloc&) {
        return failure(Error::OutOfMemory, "Host allocation failed while beginning GXM scene");
    } catch (const std::exception& error) {
        return make_result(Error::GuestMemoryFault, std::string("Unable to read GXM scene arguments: ") + error.what());
    }
}

Result Runtime::set_vertex_program(std::uint32_t context_handle, std::uint32_t guest_program_address) {
    std::lock_guard lock(mutex_);
    auto context = contexts_.find(context_handle);
    if (context == contexts_.end()) return failure(Error::InvalidHandle, "Unknown GXM context handle");
    if ((guest_program_address & 3U) != 0U)
        return failure(Error::InvalidAlignment, "Vertex-program pointer is not 4-byte aligned");
    if (!validate_guest_range(guest_program_address, sizeof(std::uint32_t), MemoryAccess::Read))
        return failure(Error::InvalidPointer, "Vertex-program object is not readable");
    context->second.vertex_program = guest_program_address;
    return {};
}

Result Runtime::set_fragment_program(std::uint32_t context_handle, std::uint32_t guest_program_address) {
    std::lock_guard lock(mutex_);
    auto context = contexts_.find(context_handle);
    if (context == contexts_.end()) return failure(Error::InvalidHandle, "Unknown GXM context handle");
    if ((guest_program_address & 3U) != 0U)
        return failure(Error::InvalidAlignment, "Fragment-program pointer is not 4-byte aligned");
    if (!validate_guest_range(guest_program_address, sizeof(std::uint32_t), MemoryAccess::Read))
        return failure(Error::InvalidPointer, "Fragment-program object is not readable");
    context->second.fragment_program = guest_program_address;
    return {};
}

Result Runtime::set_vertex_stream(std::uint32_t context_handle, std::uint32_t stream_index,
                                  std::uint32_t guest_stream_address) {
    std::lock_guard lock(mutex_);
    auto context = contexts_.find(context_handle);
    if (context == contexts_.end()) return failure(Error::InvalidHandle, "Unknown GXM context handle");
    if (stream_index >= kMaximumVertexStreams)
        return failure(Error::InvalidValue, "Vertex stream index exceeds SCE_GXM_MAX_VERTEX_STREAMS");
    if (!validate_guest_range(guest_stream_address, 1U, MemoryAccess::Read))
        return failure(Error::InvalidPointer, "Vertex-stream address is not readable");
    context->second.vertex_streams[stream_index] = guest_stream_address;
    return {};
}

Result Runtime::draw(std::uint32_t context_handle, std::uint32_t primitive_type,
                     std::uint32_t index_format, std::uint32_t guest_index_address,
                     std::uint32_t index_count) {
    std::lock_guard lock(mutex_);
    auto context = contexts_.find(context_handle);
    if (context == contexts_.end()) return failure(Error::InvalidHandle, "Unknown GXM context handle");
    if (!context->second.in_scene) return failure(Error::NotWithinScene, "sceGxmDraw requires an active scene");
    if (context->second.vertex_program == 0U || context->second.fragment_program == 0U)
        return failure(Error::NullProgram, "Both vertex and fragment programs must be set before drawing");
    if (!validate_guest_range(context->second.vertex_program, sizeof(std::uint32_t), MemoryAccess::Read) ||
        !validate_guest_range(context->second.fragment_program, sizeof(std::uint32_t), MemoryAccess::Read))
        return failure(Error::InvalidPointer, "A bound GXM program became inaccessible before draw");
    for (const std::uint32_t stream_address : context->second.vertex_streams) {
        if (stream_address != 0U && !validate_guest_range(stream_address, 1U, MemoryAccess::Read))
            return failure(Error::InvalidPointer, "A bound vertex stream became inaccessible before draw");
    }
    if (!is_supported_primitive(primitive_type))
        return failure(Error::InvalidValue, "Unsupported GXM primitive type");
    if (index_count == 0U || index_count > kMaximumIndicesPerDraw ||
        context->second.scene.draws.size() >= kMaximumDrawsPerScene)
        return failure(Error::InvalidIndexCount, "GXM draw count exceeds the bounded command-list limits");

    std::uint32_t index_width = 0U;
    if (index_format == kIndexFormatU16) index_width = 2U;
    else if (index_format == kIndexFormatU32) index_width = 4U;
    else return failure(Error::Unsupported, "Only the documented U16 and U32 index formats are accepted");

    if ((guest_index_address & (index_width - 1U)) != 0U)
        return failure(Error::InvalidAlignment, "Index-data address is not aligned to its element width");
    const std::uint64_t byte_count = static_cast<std::uint64_t>(index_count) * index_width;
    if (!validate_guest_range(guest_index_address, byte_count, MemoryAccess::Read))
        return failure(Error::InvalidPointer, "Index data range is not fully readable by guest user mode");
    if (context->second.scene_index_count + index_count > kMaximumIndicesPerScene)
        return failure(Error::InvalidIndexCount, "GXM scene index budget is exhausted");

    try {
        DrawCommand command;
        command.primitive_type = primitive_type;
        command.index_format = index_format;
        command.vertex_program = context->second.vertex_program;
        command.fragment_program = context->second.fragment_program;
        command.vertex_streams = context->second.vertex_streams;
        command.indices.reserve(index_count);
        for (std::uint32_t i = 0; i < index_count; ++i) {
            const std::uint64_t element_address =
                static_cast<std::uint64_t>(guest_index_address) + static_cast<std::uint64_t>(i) * index_width;
            const auto address = static_cast<std::uint32_t>(element_address);
            command.indices.push_back(index_width == 2U ? read_u16(address) : read_u32(address));
        }
        context->second.scene.draws.push_back(std::move(command));
        context->second.scene_index_count += index_count;
        return {};
    } catch (const std::bad_alloc&) {
        return failure(Error::OutOfMemory, "Host allocation failed while snapshotting GXM indices");
    } catch (const std::exception& error) {
        return make_result(Error::GuestMemoryFault, std::string("Unable to read GXM index data: ") + error.what());
    }
}

bool Runtime::read_notification(std::uint32_t guest_address,
                               abi::Notification32& notification) const noexcept {
    if (guest_address == 0U) {
        notification = {};
        return true;
    }
    if ((guest_address & 3U) != 0U ||
        !validate_guest_range(guest_address, abi::kNotificationSize, MemoryAccess::Read))
        return false;
    try {
        notification.address = read_u32(guest_address);
        notification.value = read_u32(guest_address + 4U);
        return notification.address == 0U ||
               ((notification.address & 3U) == 0U &&
                validate_guest_range(notification.address, sizeof(std::uint32_t), MemoryAccess::Write));
    } catch (...) {
        return false;
    }
}

Result Runtime::end_scene(std::uint32_t context_handle,
                          std::uint32_t vertex_notification_address,
                          std::uint32_t fragment_notification_address) {
    std::lock_guard lock(mutex_);
    auto context = contexts_.find(context_handle);
    if (context == contexts_.end()) return failure(Error::InvalidHandle, "Unknown GXM context handle");
    if (!context->second.in_scene) return failure(Error::NotWithinScene, "GXM context is not within a scene");

    abi::Notification32 vertex_notification{};
    abi::Notification32 fragment_notification{};
    if (!read_notification(vertex_notification_address, vertex_notification) ||
        !read_notification(fragment_notification_address, fragment_notification))
        return failure(Error::InvalidPointer, "GXM end-scene notification or destination is not valid");

    const ContextInfo& context_info = context->second.info;
    if (!validate_guest_buffer_pair(context_info.host_mem, context_info.host_mem_size) ||
        !validate_guest_buffer_pair(context_info.vdm_ring_buffer_mem, context_info.vdm_ring_buffer_mem_size) ||
        !validate_guest_buffer_pair(context_info.vertex_ring_buffer_mem, context_info.vertex_ring_buffer_mem_size) ||
        !validate_guest_buffer_pair(context_info.fragment_ring_buffer_mem, context_info.fragment_ring_buffer_mem_size) ||
        !validate_guest_buffer_pair(context_info.fragment_usse_ring_buffer_mem, context_info.fragment_usse_ring_buffer_mem_size))
        return failure(Error::InvalidPointer, "A GXM context buffer became inaccessible before scene submission");

    const ScenePacket& pending_scene = context->second.scene;
    for (const DrawCommand& command : pending_scene.draws) {
        if (!validate_guest_range(command.vertex_program, sizeof(std::uint32_t), MemoryAccess::Read) ||
            !validate_guest_range(command.fragment_program, sizeof(std::uint32_t), MemoryAccess::Read))
            return failure(Error::InvalidPointer, "A bound GXM program became inaccessible before scene submission");
        for (const std::uint32_t stream_address : command.vertex_streams) {
            if (stream_address != 0U && !validate_guest_range(stream_address, 1U, MemoryAccess::Read))
                return failure(Error::InvalidPointer, "A bound vertex stream became inaccessible before scene submission");
        }
    }
    if ((pending_scene.color_surface != 0U &&
         !validate_guest_range(pending_scene.color_surface, abi::kColorSurfaceSize, MemoryAccess::Read)) ||
        (pending_scene.depth_stencil_surface != 0U &&
         !validate_guest_range(pending_scene.depth_stencil_surface, abi::kDepthStencilSurfaceSize, MemoryAccess::Read)) ||
        (pending_scene.vertex_sync_object != 0U &&
         !validate_guest_range(pending_scene.vertex_sync_object, sizeof(std::uint32_t), MemoryAccess::Read)) ||
        (pending_scene.fragment_sync_object != 0U &&
         !validate_guest_range(pending_scene.fragment_sync_object, sizeof(std::uint32_t), MemoryAccess::Read)))
        return failure(Error::InvalidPointer, "A GXM scene resource became inaccessible before submission");

    const Error backend_status = backend_.submit_scene(pending_scene, guest_memory_);
    if (backend_status != Error::None) return backend_failure(backend_status, "GXM submit scene");

    try {
        if (vertex_notification.address != 0U)
            guest_memory_.write32(vertex_notification.address, vertex_notification.value, MemoryPrivilege::User);
        if (fragment_notification.address != 0U)
            guest_memory_.write32(fragment_notification.address, fragment_notification.value, MemoryPrivilege::User);
    } catch (const std::exception& error) {
        // Submission has completed, so close the scene even if a concurrent guest remap
        // invalidated a notification after preflight. The fault remains visible to the caller.
        context->second.in_scene = false;
        context->second.render_target_handle = 0U;
        context->second.scene = {};
        context->second.scene_index_count = 0U;
        return make_result(Error::GuestMemoryFault, std::string("Scene submitted but notification write failed: ") + error.what());
    }

    context->second.in_scene = false;
    context->second.render_target_handle = 0U;
    context->second.scene = {};
    context->second.scene_index_count = 0U;
    return {};
}

bool Runtime::initialized() const {
    std::lock_guard lock(mutex_);
    return initialized_;
}

std::size_t Runtime::context_count() const {
    std::lock_guard lock(mutex_);
    return contexts_.size();
}

std::size_t Runtime::render_target_count() const {
    std::lock_guard lock(mutex_);
    return render_targets_.size();
}

} // namespace vitabru::gxm
