#pragma once

#include "vitabru/gxm/runtime.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vitabru::gxm {

namespace gl {
using Enum = std::uint32_t;
using UInt = std::uint32_t;
using Int = std::int32_t;
using Size = std::int32_t;
using SizePtr = std::ptrdiff_t;
using Char = char;
using Boolean = std::uint8_t;
using Float = float;
} // namespace gl

// GLES 3 entry points are injected by the Android EGL owner. The backend never
// creates or steals an EGL context; all methods must run on its owning GL thread.
struct Gles3Api {
    const unsigned char* (*get_string)(gl::Enum){};
    void (*get_integerv)(gl::Enum, gl::Int*){};
    gl::Enum (*get_error)(){};

    void (*gen_framebuffers)(gl::Size, gl::UInt*){};
    void (*delete_framebuffers)(gl::Size, const gl::UInt*){};
    void (*bind_framebuffer)(gl::Enum, gl::UInt){};
    gl::Enum (*check_framebuffer_status)(gl::Enum){};
    void (*framebuffer_texture_2d)(gl::Enum, gl::Enum, gl::Enum, gl::UInt, gl::Int){};
    void (*framebuffer_renderbuffer)(gl::Enum, gl::Enum, gl::Enum, gl::UInt){};

    void (*gen_textures)(gl::Size, gl::UInt*){};
    void (*delete_textures)(gl::Size, const gl::UInt*){};
    void (*bind_texture)(gl::Enum, gl::UInt){};
    void (*tex_parameteri)(gl::Enum, gl::Enum, gl::Int){};
    void (*tex_image_2d)(gl::Enum, gl::Int, gl::Int, gl::Size, gl::Size,
                         gl::Int, gl::Enum, gl::Enum, const void*){};
    void (*active_texture)(gl::Enum){};

    void (*gen_renderbuffers)(gl::Size, gl::UInt*){};
    void (*delete_renderbuffers)(gl::Size, const gl::UInt*){};
    void (*bind_renderbuffer)(gl::Enum, gl::UInt){};
    void (*renderbuffer_storage)(gl::Enum, gl::Enum, gl::Size, gl::Size){};

    void (*viewport)(gl::Int, gl::Int, gl::Size, gl::Size){};
    void (*scissor)(gl::Int, gl::Int, gl::Size, gl::Size){};
    void (*enable)(gl::Enum){};
    void (*disable)(gl::Enum){};
    void (*clear_color)(gl::Float, gl::Float, gl::Float, gl::Float){};
    void (*clear)(std::uint32_t){};
    void (*depth_mask)(gl::Boolean){};
    void (*depth_func)(gl::Enum){};
    void (*blend_func)(gl::Enum, gl::Enum){};
    void (*blend_equation)(gl::Enum){};
    void (*cull_face)(gl::Enum){};
    void (*front_face)(gl::Enum){};
    void (*color_mask)(gl::Boolean, gl::Boolean, gl::Boolean, gl::Boolean){};

    gl::UInt (*create_shader)(gl::Enum){};
    void (*shader_source)(gl::UInt, gl::Size, const gl::Char* const*, const gl::Int*){};
    void (*compile_shader)(gl::UInt){};
    void (*get_shaderiv)(gl::UInt, gl::Enum, gl::Int*){};
    void (*get_shader_info_log)(gl::UInt, gl::Size, gl::Size*, gl::Char*){};
    void (*delete_shader)(gl::UInt){};

    gl::UInt (*create_program)(){};
    void (*attach_shader)(gl::UInt, gl::UInt){};
    void (*bind_attrib_location)(gl::UInt, gl::UInt, const gl::Char*){};
    void (*link_program)(gl::UInt){};
    void (*get_programiv)(gl::UInt, gl::Enum, gl::Int*){};
    void (*get_program_info_log)(gl::UInt, gl::Size, gl::Size*, gl::Char*){};
    void (*delete_program)(gl::UInt){};
    void (*use_program)(gl::UInt){};
    gl::Int (*get_uniform_location)(gl::UInt, const gl::Char*){};
    void (*uniform1i)(gl::Int, gl::Int){};

    void (*gen_vertex_arrays)(gl::Size, gl::UInt*){};
    void (*delete_vertex_arrays)(gl::Size, const gl::UInt*){};
    void (*bind_vertex_array)(gl::UInt){};
    void (*gen_buffers)(gl::Size, gl::UInt*){};
    void (*delete_buffers)(gl::Size, const gl::UInt*){};
    void (*bind_buffer)(gl::Enum, gl::UInt){};
    void (*buffer_data)(gl::Enum, gl::SizePtr, const void*, gl::Enum){};
    void (*enable_vertex_attrib_array)(gl::UInt){};
    void (*disable_vertex_attrib_array)(gl::UInt){};
    void (*vertex_attrib_pointer)(gl::UInt, gl::Int, gl::Enum, gl::Boolean,
                                  gl::Size, const void*){};
    void (*draw_elements)(gl::Enum, gl::Size, gl::Enum, const void*){};
    void (*draw_arrays)(gl::Enum, gl::Int, gl::Size){};

    [[nodiscard]] bool complete() const noexcept;
};

// GLES attribute scalar types accepted by the bounded first renderer.
enum class VertexScalarType : std::uint8_t {
    Float32,
    Float16,
    Int8,
    UInt8,
    Int16,
    UInt16
};

struct VertexAttributeLayout {
    std::uint8_t location{};
    std::uint8_t stream_index{};
    std::uint8_t component_count{};
    VertexScalarType scalar_type{VertexScalarType::Float32};
    bool normalized{false};
    std::uint16_t stride{};
    std::uint32_t offset{};
};

enum class GlesDepthFunction : std::uint8_t {
    Never, Less, Equal, LessEqual, Greater, NotEqual, GreaterEqual, Always
};
enum class GlesBlendFactor : std::uint8_t {
    Zero, One, SourceAlpha, OneMinusSourceAlpha,
    DestinationAlpha, OneMinusDestinationAlpha
};
enum class GlesCullMode : std::uint8_t { None, Front, Back, FrontAndBack };

struct GlesPipelineState {
    bool depth_test{true};
    bool depth_write{true};
    GlesDepthFunction depth_function{GlesDepthFunction::LessEqual};
    bool blend{false};
    GlesBlendFactor source_blend{GlesBlendFactor::One};
    GlesBlendFactor destination_blend{GlesBlendFactor::Zero};
    GlesCullMode cull_mode{GlesCullMode::None};
    bool clockwise_front_face{false};
};

struct TranslatedProgramPair {
    std::uint32_t guest_vertex_program{};
    std::uint32_t guest_fragment_program{};
    std::string vertex_shader_source{};
    std::string fragment_shader_source{};
    std::vector<VertexAttributeLayout> attributes{};
    GlesPipelineState state{};
};

struct Gles3BackendConfig {
    // User target: 0.75 means 75% width and 75% height before linear upscale.
    float render_scale{0.75F};
    // Bounds memory use on mobile GPUs. Larger outputs are downscaled uniformly.
    std::uint64_t maximum_internal_pixels{1024ULL * 1024ULL};
    std::uint64_t maximum_vertex_upload_bytes_per_draw{8ULL * 1024ULL * 1024ULL};
};

struct ScaledResolution {
    std::uint32_t width{};
    std::uint32_t height{};
    float effective_scale{};
};

struct Gles3BackendStats {
    std::uint64_t submitted_scenes{};
    std::uint64_t submitted_draws{};
    std::uint64_t uploaded_vertex_bytes{};
    std::uint64_t uploaded_index_bytes{};
    std::uint64_t presented_frames{};
    std::uint64_t internal_pixels_allocated{};
    std::uint32_t maximum_texture_size{};
};

[[nodiscard]] ScaledResolution calculate_scaled_resolution(
    std::uint32_t width, std::uint32_t height, float scale,
    std::uint32_t maximum_texture_size,
    std::uint64_t maximum_pixels) noexcept;

class Gles3Backend final : public Backend {
public:
    explicit Gles3Backend(Gles3Api api, Gles3BackendConfig config = {}) noexcept;
    ~Gles3Backend() override;

    Gles3Backend(const Gles3Backend&) = delete;
    Gles3Backend& operator=(const Gles3Backend&) = delete;

    [[nodiscard]] Error initialize(const InitializeInfo& info) noexcept override;
    [[nodiscard]] Error terminate() noexcept override;
    [[nodiscard]] Error create_context(std::uint32_t handle, const ContextInfo& info) noexcept override;
    [[nodiscard]] Error destroy_context(std::uint32_t handle) noexcept override;
    [[nodiscard]] Error create_render_target(std::uint32_t handle, const RenderTargetInfo& info) noexcept override;
    [[nodiscard]] Error destroy_render_target(std::uint32_t handle) noexcept override;
    [[nodiscard]] Error submit_scene(const ScenePacket& scene,
                                     armv7::VirtualMemory& guest_memory) noexcept override;

    // The GXP/USSE translator will register its generated GLES shader pair here.
    // This explicit cache prevents unparsed guest binaries from being treated as GLSL.
    [[nodiscard]] Error register_translated_program(const TranslatedProgramPair& program) noexcept;
    [[nodiscard]] Error unregister_translated_program(std::uint32_t vertex_program,
                                                       std::uint32_t fragment_program) noexcept;

    // Present the selected guest render target to the current EGL surface. A zero
    // destination framebuffer targets the Android EGL window's default framebuffer.
    [[nodiscard]] Error present(std::uint32_t render_target_handle,
                                std::uint32_t destination_framebuffer,
                                std::uint32_t output_width,
                                std::uint32_t output_height) noexcept;

    [[nodiscard]] Error set_render_scale(float scale) noexcept;
    [[nodiscard]] float render_scale() const noexcept;
    [[nodiscard]] ScaledResolution target_resolution(std::uint32_t handle) const noexcept;
    [[nodiscard]] Gles3BackendStats stats() const noexcept;
    [[nodiscard]] std::string last_error() const;

private:
    struct TargetState {
        RenderTargetInfo info{};
        ScaledResolution resolution{};
        gl::UInt framebuffer{};
        gl::UInt color_texture{};
        gl::UInt depth_stencil_buffer{};
    };
    struct ProgramState {
        gl::UInt program{};
        std::vector<VertexAttributeLayout> attributes{};
        GlesPipelineState state{};
    };

    [[nodiscard]] bool on_gl_thread() const noexcept;
    [[nodiscard]] Error fail(Error error, const char* message) noexcept;
    [[nodiscard]] Error check_gl(const char* operation) noexcept;
    [[nodiscard]] gl::UInt compile_shader(gl::Enum type, const std::string& source) noexcept;
    [[nodiscard]] gl::UInt link_program(const std::string& vertex_source,
                                        const std::string& fragment_source,
                                        const std::vector<VertexAttributeLayout>& attributes) noexcept;
    [[nodiscard]] Error create_present_resources() noexcept;
    void destroy_target(TargetState& target) noexcept;
    void destroy_gl_resources() noexcept;
    [[nodiscard]] static std::uint64_t program_key(std::uint32_t vertex,
                                                   std::uint32_t fragment) noexcept;

    mutable std::mutex mutex_{};
    Gles3Api api_{};
    Gles3BackendConfig config_{};
    std::thread::id gl_thread_{};
    bool initialized_{false};
    gl::Int maximum_texture_size_{};
    gl::Int maximum_vertex_attributes_{};
    std::uint64_t internal_pixels_allocated_{};
    gl::UInt present_program_{};
    gl::Int present_sampler_location_{-1};
    gl::UInt present_vertex_array_{};
    gl::UInt guest_vertex_array_{};
    gl::UInt present_vertex_buffer_{};
    gl::UInt index_buffer_{};
    std::array<gl::UInt, kMaximumVertexStreams> stream_buffers_{};
    std::vector<gl::UInt> enabled_attributes_{};
    std::map<std::uint32_t, ContextInfo> contexts_{};
    std::map<std::uint32_t, TargetState> targets_{};
    std::map<std::uint64_t, ProgramState> programs_{};
    Gles3BackendStats stats_{};
    std::string last_error_{};
};

#if defined(__ANDROID__)
// Requires a current EGL context on the caller's thread before this factory is called.
[[nodiscard]] Gles3Api make_android_gles3_api() noexcept;
#endif

} // namespace vitabru::gxm
