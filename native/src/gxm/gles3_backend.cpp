#include "vitabru/gxm/gles3_backend.hpp"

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
constexpr gl::Enum GL_VERSION = 0x1F02U;
constexpr gl::Enum GL_MAX_TEXTURE_SIZE = 0x0D33U;
constexpr gl::Enum GL_MAX_VERTEX_ATTRIBS = 0x8869U;
constexpr gl::Enum GL_NO_ERROR = 0U;
constexpr gl::Enum GL_FRAMEBUFFER = 0x8D40U;
constexpr gl::Enum GL_FRAMEBUFFER_COMPLETE = 0x8CD5U;
constexpr gl::Enum GL_COLOR_ATTACHMENT0 = 0x8CE0U;
constexpr gl::Enum GL_DEPTH_STENCIL_ATTACHMENT = 0x821AU;
constexpr gl::Enum GL_RENDERBUFFER = 0x8D41U;
constexpr gl::Enum GL_DEPTH24_STENCIL8 = 0x88F0U;
constexpr gl::Enum GL_TEXTURE_2D = 0x0DE1U;
constexpr gl::Enum GL_TEXTURE_MIN_FILTER = 0x2801U;
constexpr gl::Enum GL_TEXTURE_MAG_FILTER = 0x2800U;
constexpr gl::Enum GL_TEXTURE_WRAP_S = 0x2802U;
constexpr gl::Enum GL_TEXTURE_WRAP_T = 0x2803U;
constexpr gl::Int GL_LINEAR = 0x2601;
constexpr gl::Int GL_CLAMP_TO_EDGE = 0x812F;
constexpr gl::Int GL_RGBA8 = 0x8058;
constexpr gl::Enum GL_RGBA = 0x1908U;
constexpr gl::Enum GL_UNSIGNED_BYTE = 0x1401U;
constexpr gl::Enum GL_COLOR_BUFFER_BIT = 0x00004000U;
constexpr gl::Enum GL_DEPTH_BUFFER_BIT = 0x00000100U;
constexpr gl::Enum GL_STENCIL_BUFFER_BIT = 0x00000400U;
constexpr gl::Enum GL_DEPTH_TEST = 0x0B71U;
constexpr gl::Enum GL_BLEND = 0x0BE2U;
constexpr gl::Enum GL_CULL_FACE = 0x0B44U;
constexpr gl::Enum GL_SCISSOR_TEST = 0x0C11U;
constexpr gl::Enum GL_LESS = 0x0201U;
constexpr gl::Enum GL_EQUAL = 0x0202U;
constexpr gl::Enum GL_LEQUAL = 0x0203U;
constexpr gl::Enum GL_GREATER = 0x0204U;
constexpr gl::Enum GL_NOTEQUAL = 0x0205U;
constexpr gl::Enum GL_GEQUAL = 0x0206U;
constexpr gl::Enum GL_ALWAYS = 0x0207U;
constexpr gl::Enum GL_NEVER = 0x0200U;
constexpr gl::Enum GL_ZERO = 0U;
constexpr gl::Enum GL_ONE = 1U;
constexpr gl::Enum GL_SRC_ALPHA = 0x0302U;
constexpr gl::Enum GL_ONE_MINUS_SRC_ALPHA = 0x0303U;
constexpr gl::Enum GL_DST_ALPHA = 0x0304U;
constexpr gl::Enum GL_ONE_MINUS_DST_ALPHA = 0x0305U;
constexpr gl::Enum GL_FRONT = 0x0404U;
constexpr gl::Enum GL_BACK = 0x0405U;
constexpr gl::Enum GL_FRONT_AND_BACK = 0x0408U;
constexpr gl::Enum GL_CW = 0x0900U;
constexpr gl::Enum GL_CCW = 0x0901U;
constexpr gl::Enum GL_FUNC_ADD = 0x8006U;
constexpr gl::Enum GL_ARRAY_BUFFER = 0x8892U;
constexpr gl::Enum GL_ELEMENT_ARRAY_BUFFER = 0x8893U;
constexpr gl::Enum GL_STREAM_DRAW = 0x88E0U;
constexpr gl::Enum GL_FLOAT = 0x1406U;
constexpr gl::Enum GL_HALF_FLOAT = 0x140BU;
constexpr gl::Enum GL_BYTE = 0x1400U;
constexpr gl::Enum GL_SHORT = 0x1402U;
constexpr gl::Enum GL_UNSIGNED_SHORT = 0x1403U;
constexpr gl::Enum GL_VERTEX_SHADER = 0x8B31U;
constexpr gl::Enum GL_FRAGMENT_SHADER = 0x8B30U;
constexpr gl::Enum GL_COMPILE_STATUS = 0x8B81U;
constexpr gl::Enum GL_LINK_STATUS = 0x8B82U;
constexpr gl::Enum GL_INFO_LOG_LENGTH = 0x8B84U;
constexpr gl::Enum GL_TEXTURE0 = 0x84C0U;
constexpr gl::Enum GL_TRIANGLES = 0x0004U;
constexpr gl::Enum GL_LINES = 0x0001U;
constexpr gl::Enum GL_POINTS = 0x0000U;
constexpr gl::Enum GL_TRIANGLE_STRIP = 0x0005U;
constexpr gl::Enum GL_TRIANGLE_FAN = 0x0006U;
constexpr gl::Enum GL_UNSIGNED_INT = 0x1405U;
constexpr gl::Int GL_FALSE = 0;
constexpr gl::Int GL_TRUE = 1;
constexpr std::uint64_t kGuestAddressEnd = 1ULL << 32U;
constexpr std::uint64_t kMaximumShaderSourceBytes = 256ULL * 1024ULL;
constexpr std::uint32_t kPrimitiveTriangles = 0x00000000U;
constexpr std::uint32_t kPrimitiveLines = 0x04000000U;
constexpr std::uint32_t kPrimitivePoints = 0x08000000U;
constexpr std::uint32_t kPrimitiveTriangleStrip = 0x0C000000U;
constexpr std::uint32_t kPrimitiveTriangleFan = 0x10000000U;
constexpr std::uint32_t kPrimitiveTriangleEdges = 0x14000000U;

[[nodiscard]] std::uint32_t round_scaled(std::uint32_t dimension, double scale) noexcept {
    if (dimension == 0U) return 0U;
    const double scaled = std::floor(static_cast<double>(dimension) * scale + 0.5);
    return static_cast<std::uint32_t>(std::max(1.0, scaled));
}

[[nodiscard]] std::uint32_t element_scalar_bytes(VertexScalarType type) noexcept {
    switch (type) {
    case VertexScalarType::Float32: return 4U;
    case VertexScalarType::Float16: return 2U;
    case VertexScalarType::Int8:
    case VertexScalarType::UInt8: return 1U;
    case VertexScalarType::Int16:
    case VertexScalarType::UInt16: return 2U;
    }
    return 0U;
}

[[nodiscard]] gl::Enum to_gl_scalar_type(VertexScalarType type) noexcept {
    switch (type) {
    case VertexScalarType::Float32: return GL_FLOAT;
    case VertexScalarType::Float16: return GL_HALF_FLOAT;
    case VertexScalarType::Int8: return GL_BYTE;
    case VertexScalarType::UInt8: return GL_UNSIGNED_BYTE;
    case VertexScalarType::Int16: return GL_SHORT;
    case VertexScalarType::UInt16: return GL_UNSIGNED_SHORT;
    }
    return 0U;
}

[[nodiscard]] gl::Enum to_gl_depth_function(GlesDepthFunction function) noexcept {
    switch (function) {
    case GlesDepthFunction::Never: return GL_NEVER;
    case GlesDepthFunction::Less: return GL_LESS;
    case GlesDepthFunction::Equal: return GL_EQUAL;
    case GlesDepthFunction::LessEqual: return GL_LEQUAL;
    case GlesDepthFunction::Greater: return GL_GREATER;
    case GlesDepthFunction::NotEqual: return GL_NOTEQUAL;
    case GlesDepthFunction::GreaterEqual: return GL_GEQUAL;
    case GlesDepthFunction::Always: return GL_ALWAYS;
    }
    return GL_LEQUAL;
}

[[nodiscard]] gl::Enum to_gl_blend_factor(GlesBlendFactor factor) noexcept {
    switch (factor) {
    case GlesBlendFactor::Zero: return GL_ZERO;
    case GlesBlendFactor::One: return GL_ONE;
    case GlesBlendFactor::SourceAlpha: return GL_SRC_ALPHA;
    case GlesBlendFactor::OneMinusSourceAlpha: return GL_ONE_MINUS_SRC_ALPHA;
    case GlesBlendFactor::DestinationAlpha: return GL_DST_ALPHA;
    case GlesBlendFactor::OneMinusDestinationAlpha: return GL_ONE_MINUS_DST_ALPHA;
    }
    return GL_ONE;
}

[[nodiscard]] bool valid_pipeline_state(const GlesPipelineState& state) noexcept {
    return static_cast<unsigned>(state.depth_function) <=
               static_cast<unsigned>(GlesDepthFunction::Always) &&
           static_cast<unsigned>(state.source_blend) <=
               static_cast<unsigned>(GlesBlendFactor::OneMinusDestinationAlpha) &&
           static_cast<unsigned>(state.destination_blend) <=
               static_cast<unsigned>(GlesBlendFactor::OneMinusDestinationAlpha) &&
           static_cast<unsigned>(state.cull_mode) <=
               static_cast<unsigned>(GlesCullMode::FrontAndBack);
}

[[nodiscard]] std::string gl_error_string(gl::Enum error) {
    std::ostringstream stream;
    stream << "0x" << std::hex << error;
    return stream.str();
}
} // namespace

bool Gles3Api::complete() const noexcept {
    return get_string && get_integerv && get_error &&
        gen_framebuffers && delete_framebuffers && bind_framebuffer &&
        check_framebuffer_status && framebuffer_texture_2d && framebuffer_renderbuffer &&
        gen_textures && delete_textures && bind_texture && tex_parameteri &&
        tex_image_2d && active_texture &&
        gen_renderbuffers && delete_renderbuffers && bind_renderbuffer && renderbuffer_storage &&
        viewport && scissor && enable && disable && clear_color && clear &&
        depth_mask && depth_func && blend_func && blend_equation &&
        cull_face && front_face && color_mask &&
        create_shader && shader_source && compile_shader && get_shaderiv &&
        get_shader_info_log && delete_shader &&
        create_program && attach_shader && bind_attrib_location && link_program &&
        get_programiv && get_program_info_log && delete_program && use_program &&
        get_uniform_location && uniform1i &&
        gen_vertex_arrays && delete_vertex_arrays && bind_vertex_array &&
        gen_buffers && delete_buffers && bind_buffer && buffer_data &&
        enable_vertex_attrib_array && disable_vertex_attrib_array &&
        vertex_attrib_pointer && draw_elements && draw_arrays;
}

ScaledResolution calculate_scaled_resolution(std::uint32_t width, std::uint32_t height,
                                               float scale, std::uint32_t maximum_texture_size,
                                               std::uint64_t maximum_pixels) noexcept {
    if (width == 0U || height == 0U || maximum_texture_size == 0U ||
        maximum_pixels == 0U || !std::isfinite(scale) || scale <= 0.0F) {
        return {};
    }

    double effective = std::clamp(static_cast<double>(scale), 0.25, 1.0);
    std::uint32_t scaled_width = round_scaled(width, effective);
    std::uint32_t scaled_height = round_scaled(height, effective);

    const double dimension_scale = std::min(
        static_cast<double>(maximum_texture_size) / scaled_width,
        static_cast<double>(maximum_texture_size) / scaled_height);
    effective = std::min(effective, effective * dimension_scale);

    scaled_width = round_scaled(width, effective);
    scaled_height = round_scaled(height, effective);

    const long double pixel_count =
        static_cast<long double>(scaled_width) * static_cast<long double>(scaled_height);
    if (pixel_count > static_cast<long double>(maximum_pixels)) {
        const double pixel_scale = std::sqrt(
            static_cast<double>(maximum_pixels) / static_cast<double>(pixel_count));
        effective *= pixel_scale;
        scaled_width = round_scaled(width, effective);
        scaled_height = round_scaled(height, effective);
        while (static_cast<std::uint64_t>(scaled_width) * scaled_height > maximum_pixels) {
            if (scaled_width >= scaled_height && scaled_width > 1U) --scaled_width;
            else if (scaled_height > 1U) --scaled_height;
            else break;
        }
    }

    scaled_width = std::min(scaled_width, maximum_texture_size);
    scaled_height = std::min(scaled_height, maximum_texture_size);
    const double width_scale = static_cast<double>(scaled_width) / width;
    const double height_scale = static_cast<double>(scaled_height) / height;
    return {scaled_width, scaled_height,
            static_cast<float>(std::min(width_scale, height_scale))};
}

Gles3Backend::Gles3Backend(Gles3Api api, Gles3BackendConfig config) noexcept
    : api_(api), config_(config) {}

Gles3Backend::~Gles3Backend() {
    std::lock_guard lock(mutex_);
    if (initialized_ && on_gl_thread()) {
        destroy_gl_resources();
        initialized_ = false;
    }
}

bool Gles3Backend::on_gl_thread() const noexcept {
    return initialized_ && gl_thread_ == std::this_thread::get_id();
}

Error Gles3Backend::fail(Error error, const char* message) noexcept {
    try {
        last_error_ = message ? message : "GLES backend error";
    } catch (...) {
        // Error reporting must never escape a noexcept backend entry point.
    }
    return error;
}

Error Gles3Backend::check_gl(const char* operation) noexcept {
    if (!api_.get_error) return fail(Error::BackendFailure, "glGetError entry point is unavailable");
    gl::Enum first_error = GL_NO_ERROR;
    for (unsigned i = 0U; i < 16U; ++i) {
        const gl::Enum error = api_.get_error();
        if (error == GL_NO_ERROR) break;
        if (first_error == GL_NO_ERROR) first_error = error;
    }
    if (first_error == GL_NO_ERROR) return Error::None;
    try {
        last_error_ = std::string(operation ? operation : "GLES operation") +
                      " generated GL error " + gl_error_string(first_error);
    } catch (...) {
        last_error_ = "GLES operation generated a GL error";
    }
    return Error::BackendFailure;
}

gl::UInt Gles3Backend::compile_shader(gl::Enum type, const std::string& source) noexcept {
    if (source.empty() || source.size() > kMaximumShaderSourceBytes) {
        (void)fail(Error::InvalidValue, "Translated GLES shader source is empty or exceeds 256 KiB");
        return 0U;
    }
    const gl::UInt shader = api_.create_shader(type);
    if (shader == 0U) {
        (void)fail(Error::OutOfMemory, "glCreateShader returned zero");
        return 0U;
    }
    const char* text = source.c_str();
    const gl::Int length = static_cast<gl::Int>(source.size());
    api_.shader_source(shader, 1, &text, &length);
    api_.compile_shader(shader);
    gl::Int compiled = 0;
    api_.get_shaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_TRUE) return shader;

    gl::Int log_length = 0;
    api_.get_shaderiv(shader, GL_INFO_LOG_LENGTH, &log_length);
    std::string log;
    try {
        const gl::Size capacity = static_cast<gl::Size>(
            std::clamp(log_length, 1, 4096));
        log.resize(static_cast<std::size_t>(capacity));
        gl::Size actual = 0;
        api_.get_shader_info_log(shader, capacity, &actual, log.data());
        if (actual >= 0 && static_cast<std::size_t>(actual) < log.size())
            log.resize(static_cast<std::size_t>(actual));
    } catch (...) {
        log = "Shader compilation failed (unable to allocate info log)";
    }
    api_.delete_shader(shader);
    try {
        last_error_ = "GLES shader compilation failed: " + log;
    } catch (...) {
        last_error_ = "GLES shader compilation failed";
    }
    return 0U;
}

gl::UInt Gles3Backend::link_program(const std::string& vertex_source,
                                   const std::string& fragment_source,
                                   const std::vector<VertexAttributeLayout>& attributes) noexcept {
    const gl::UInt vertex = compile_shader(GL_VERTEX_SHADER, vertex_source);
    if (vertex == 0U) return 0U;
    const gl::UInt fragment = compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    if (fragment == 0U) {
        api_.delete_shader(vertex);
        return 0U;
    }

    const gl::UInt program = api_.create_program();
    if (program == 0U) {
        api_.delete_shader(vertex);
        api_.delete_shader(fragment);
        (void)fail(Error::OutOfMemory, "glCreateProgram returned zero");
        return 0U;
    }

    api_.attach_shader(program, vertex);
    api_.attach_shader(program, fragment);
    // Sources generated by the GXP translator must carry explicit layout(location=N).
    // No attribute names are guessed from guest register numbers here.
    (void)attributes;
    api_.link_program(program);
    gl::Int linked = 0;
    api_.get_programiv(program, GL_LINK_STATUS, &linked);
    api_.delete_shader(vertex);
    api_.delete_shader(fragment);
    if (linked == GL_TRUE) return program;

    gl::Int log_length = 0;
    api_.get_programiv(program, GL_INFO_LOG_LENGTH, &log_length);
    std::string log;
    try {
        const gl::Size capacity = static_cast<gl::Size>(
            std::clamp(log_length, 1, 4096));
        log.resize(static_cast<std::size_t>(capacity));
        gl::Size actual = 0;
        api_.get_program_info_log(program, capacity, &actual, log.data());
        if (actual >= 0 && static_cast<std::size_t>(actual) < log.size())
            log.resize(static_cast<std::size_t>(actual));
    } catch (...) {
        log = "Program linking failed (unable to allocate info log)";
    }
    api_.delete_program(program);
    try {
        last_error_ = "GLES program link failed: " + log;
    } catch (...) {
        last_error_ = "GLES program link failed";
    }
    return 0U;
}

Error Gles3Backend::create_present_resources() noexcept {
    static const std::string vertex_source = R"(#version 300 es
precision highp float;
layout(location = 0) in vec2 aPosition;
layout(location = 1) in vec2 aTexCoord;
out vec2 vTexCoord;
void main() {
    gl_Position = vec4(aPosition, 0.0, 1.0);
    vTexCoord = aTexCoord;
}
)";
    static const std::string fragment_source = R"(#version 300 es
precision mediump float;
in vec2 vTexCoord;
uniform sampler2D uImage;
out vec4 fragColor;
void main() {
    fragColor = texture(uImage, vTexCoord);
}
)";

    present_program_ = link_program(vertex_source, fragment_source, {});
    if (present_program_ == 0U) return Error::BackendFailure;
    present_sampler_location_ = api_.get_uniform_location(present_program_, "uImage");
    if (present_sampler_location_ < 0) {
        (void)fail(Error::BackendFailure, "Presentation shader sampler uImage was optimized out or missing");
        return Error::BackendFailure;
    }

    api_.gen_vertex_arrays(1, &present_vertex_array_);
    api_.gen_vertex_arrays(1, &guest_vertex_array_);
    api_.gen_buffers(1, &present_vertex_buffer_);
    api_.gen_buffers(1, &index_buffer_);
    api_.gen_buffers(static_cast<gl::Size>(stream_buffers_.size()), stream_buffers_.data());
    if (present_vertex_array_ == 0U || guest_vertex_array_ == 0U || present_vertex_buffer_ == 0U || index_buffer_ == 0U ||
        std::any_of(stream_buffers_.begin(), stream_buffers_.end(),
                    [](gl::UInt id) { return id == 0U; })) {
        (void)fail(Error::OutOfMemory, "GLES failed to allocate renderer VAO/VBO objects");
        return Error::OutOfMemory;
    }

    constexpr std::array<gl::Float, 16U> vertices{
        -1.0F, -1.0F, 0.0F, 0.0F,
         1.0F, -1.0F, 1.0F, 0.0F,
        -1.0F,  1.0F, 0.0F, 1.0F,
         1.0F,  1.0F, 1.0F, 1.0F
    };
    api_.bind_vertex_array(present_vertex_array_);
    api_.bind_buffer(GL_ARRAY_BUFFER, present_vertex_buffer_);
    api_.buffer_data(GL_ARRAY_BUFFER,
        static_cast<gl::SizePtr>(vertices.size() * sizeof(gl::Float)),
        vertices.data(), GL_STREAM_DRAW);
    api_.enable_vertex_attrib_array(0U);
    api_.vertex_attrib_pointer(0U, 2, GL_FLOAT, GL_FALSE,
        static_cast<gl::Size>(4U * sizeof(gl::Float)), nullptr);
    api_.enable_vertex_attrib_array(1U);
    api_.vertex_attrib_pointer(1U, 2, GL_FLOAT, GL_FALSE,
        static_cast<gl::Size>(4U * sizeof(gl::Float)),
        reinterpret_cast<const void*>(2U * sizeof(gl::Float)));
    api_.bind_vertex_array(0U);
    api_.bind_buffer(GL_ARRAY_BUFFER, 0U);
    api_.use_program(present_program_);
    api_.uniform1i(present_sampler_location_, 0);
    api_.use_program(0U);
    return check_gl("creating presentation pipeline");
}

void Gles3Backend::destroy_target(TargetState& target) noexcept {
    if (target.framebuffer != 0U) {
        api_.delete_framebuffers(1, &target.framebuffer);
        target.framebuffer = 0U;
    }
    if (target.color_texture != 0U) {
        api_.delete_textures(1, &target.color_texture);
        target.color_texture = 0U;
    }
    if (target.depth_stencil_buffer != 0U) {
        api_.delete_renderbuffers(1, &target.depth_stencil_buffer);
        target.depth_stencil_buffer = 0U;
    }
}

void Gles3Backend::destroy_gl_resources() noexcept {
    for (auto& [handle, target] : targets_) {
        (void)handle;
        destroy_target(target);
    }
    targets_.clear();
    contexts_.clear();
    internal_pixels_allocated_ = 0U;
    stats_.internal_pixels_allocated = 0U;

    for (auto& [key, program] : programs_) {
        (void)key;
        if (program.program != 0U) api_.delete_program(program.program);
    }
    programs_.clear();

    if (index_buffer_ != 0U) {
        api_.delete_buffers(1, &index_buffer_);
        index_buffer_ = 0U;
    }
    if (std::any_of(stream_buffers_.begin(), stream_buffers_.end(),
                    [](gl::UInt id) { return id != 0U; })) {
        api_.delete_buffers(static_cast<gl::Size>(stream_buffers_.size()), stream_buffers_.data());
        stream_buffers_.fill(0U);
    }
    if (present_vertex_buffer_ != 0U) {
        api_.delete_buffers(1, &present_vertex_buffer_);
        present_vertex_buffer_ = 0U;
    }
    if (present_vertex_array_ != 0U) {
        api_.delete_vertex_arrays(1, &present_vertex_array_);
        present_vertex_array_ = 0U;
    }
    if (guest_vertex_array_ != 0U) {
        api_.delete_vertex_arrays(1, &guest_vertex_array_);
        guest_vertex_array_ = 0U;
    }
    if (present_program_ != 0U) {
        api_.delete_program(present_program_);
        present_program_ = 0U;
    }
    present_sampler_location_ = -1;
    enabled_attributes_.clear();
}

Error Gles3Backend::initialize(const InitializeInfo& info) noexcept {
    std::lock_guard lock(mutex_);
    if (initialized_) return fail(Error::AlreadyInitialized, "GLES renderer is already initialized");
    if (!api_.complete()) return fail(Error::Unsupported, "GLES 3 dispatch table is incomplete");
    if (!std::isfinite(config_.render_scale) || config_.render_scale < 0.25F ||
        config_.render_scale > 1.0F || config_.maximum_internal_pixels == 0U ||
        config_.maximum_vertex_upload_bytes_per_draw == 0U) {
        return fail(Error::InvalidValue, "GLES renderer scale must be 0.25..1.0 and resource limits must be non-zero");
    }

    try {
        gl_thread_ = std::this_thread::get_id();
        const unsigned char* version = api_.get_string(GL_VERSION);
        if (version == nullptr) {
            gl_thread_ = {};
            return fail(Error::BackendFailure, "No current GLES context on the calling thread");
        }
        const std::string version_string(reinterpret_cast<const char*>(version));
        if (version_string.find("OpenGL ES 3") == std::string::npos) {
            gl_thread_ = {};
            return fail(Error::Unsupported, "The GXM GLES backend requires an OpenGL ES 3.x context");
        }

        api_.get_integerv(GL_MAX_TEXTURE_SIZE, &maximum_texture_size_);
        api_.get_integerv(GL_MAX_VERTEX_ATTRIBS, &maximum_vertex_attributes_);
        if (maximum_texture_size_ < 64 || maximum_vertex_attributes_ < 8) {
            gl_thread_ = {};
            maximum_texture_size_ = 0;
            maximum_vertex_attributes_ = 0;
            return fail(Error::Unsupported, "GLES device limits are too small for the GXM renderer");
        }

        enabled_attributes_.reserve(static_cast<std::size_t>(maximum_vertex_attributes_));
        stats_ = {};
        stats_.maximum_texture_size = static_cast<std::uint32_t>(maximum_texture_size_);
        const Error resources = create_present_resources();
        if (resources != Error::None) {
            destroy_gl_resources();
            gl_thread_ = {};
            maximum_texture_size_ = 0;
            maximum_vertex_attributes_ = 0;
            return resources;
        }
        initialized_ = true;
        last_error_.clear();
        (void)info;
        return Error::None;
    } catch (const std::bad_alloc&) {
        destroy_gl_resources();
        gl_thread_ = {};
        maximum_texture_size_ = 0;
        maximum_vertex_attributes_ = 0;
        return fail(Error::OutOfMemory, "Host allocation failed while initializing the GLES renderer");
    } catch (...) {
        destroy_gl_resources();
        gl_thread_ = {};
        maximum_texture_size_ = 0;
        maximum_vertex_attributes_ = 0;
        return fail(Error::BackendFailure, "Unexpected exception while initializing the GLES renderer");
    }
}

Error Gles3Backend::terminate() noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return Error::NotInitialized;
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "GLES renderer must terminate on its EGL context thread");
    if (!contexts_.empty() || !targets_.empty()) {
        return fail(Error::ResourceBusy, "Destroy GXM contexts and render targets before terminating GLES renderer");
    }
    destroy_gl_resources();
    initialized_ = false;
    gl_thread_ = {};
    maximum_texture_size_ = 0;
    maximum_vertex_attributes_ = 0;
    return Error::None;
}

Error Gles3Backend::create_context(std::uint32_t handle, const ContextInfo& info) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return fail(Error::NotInitialized, "GLES renderer is not initialized");
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "GXM context creation must run on the EGL context thread");
    if (handle == 0U || contexts_.contains(handle))
        return fail(Error::InvalidHandle, "GXM context handle is zero or already exists");
    try {
        contexts_.emplace(handle, info);
        return Error::None;
    } catch (const std::bad_alloc&) {
        return fail(Error::OutOfMemory, "Host allocation failed tracking GLES GXM context");
    } catch (...) {
        return fail(Error::BackendFailure, "Unexpected error tracking GLES GXM context");
    }
}

Error Gles3Backend::destroy_context(std::uint32_t handle) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return Error::NotInitialized;
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "GXM context destruction must run on the EGL context thread");
    const auto found = contexts_.find(handle);
    if (found == contexts_.end()) return fail(Error::InvalidHandle, "Unknown GLES GXM context");
    contexts_.erase(found);
    return Error::None;
}

Error Gles3Backend::create_render_target(std::uint32_t handle,
                                         const RenderTargetInfo& info) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return Error::NotInitialized;
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "Render-target creation must run on the EGL context thread");
    if (handle == 0U || targets_.contains(handle))
        return fail(Error::InvalidHandle, "Render-target handle is zero or already exists");
    if (info.width == 0U || info.height == 0U)
        return fail(Error::InvalidValue, "Render-target dimensions must be non-zero");
    if (info.multisample_mode != 0U || info.flags != 0U)
        return fail(Error::Unsupported, "This low-overhead GLES backend supports non-MSAA color targets only");

    TargetState target;
    target.info = info;
    target.resolution = calculate_scaled_resolution(info.width, info.height,
        config_.render_scale, static_cast<std::uint32_t>(maximum_texture_size_),
        config_.maximum_internal_pixels);
    if (target.resolution.width == 0U || target.resolution.height == 0U)
        return fail(Error::InvalidValue, "Could not calculate a valid scaled render-target size");

    const std::uint64_t requested_pixels =
        static_cast<std::uint64_t>(target.resolution.width) * target.resolution.height;
    if (requested_pixels > config_.maximum_internal_pixels -
            std::min(internal_pixels_allocated_, config_.maximum_internal_pixels)) {
        return fail(Error::OutOfMemory,
            "Active scaled render targets would exceed the aggregate internal-pixel budget");
    }

    api_.gen_framebuffers(1, &target.framebuffer);
    api_.gen_textures(1, &target.color_texture);
    api_.gen_renderbuffers(1, &target.depth_stencil_buffer);
    if (target.framebuffer == 0U || target.color_texture == 0U ||
        target.depth_stencil_buffer == 0U) {
        destroy_target(target);
        return fail(Error::OutOfMemory, "GLES failed to allocate scaled render-target attachments");
    }

    api_.bind_texture(GL_TEXTURE_2D, target.color_texture);
    api_.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    api_.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    api_.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    api_.tex_parameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    api_.tex_image_2d(GL_TEXTURE_2D, 0, GL_RGBA8,
        static_cast<gl::Size>(target.resolution.width),
        static_cast<gl::Size>(target.resolution.height), 0,
        GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    api_.bind_renderbuffer(GL_RENDERBUFFER, target.depth_stencil_buffer);
    api_.renderbuffer_storage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8,
        static_cast<gl::Size>(target.resolution.width),
        static_cast<gl::Size>(target.resolution.height));

    api_.bind_framebuffer(GL_FRAMEBUFFER, target.framebuffer);
    api_.framebuffer_texture_2d(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
        GL_TEXTURE_2D, target.color_texture, 0);
    api_.framebuffer_renderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
        GL_RENDERBUFFER, target.depth_stencil_buffer);
    const gl::Enum status = api_.check_framebuffer_status(GL_FRAMEBUFFER);
    api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
    api_.bind_texture(GL_TEXTURE_2D, 0U);
    api_.bind_renderbuffer(GL_RENDERBUFFER, 0U);

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        destroy_target(target);
        return fail(Error::BackendFailure, "Scaled GLES render target framebuffer is incomplete");
    }
    const Error gl_status = check_gl("creating scaled render target");
    if (gl_status != Error::None) {
        destroy_target(target);
        return gl_status;
    }

    try {
        api_.bind_framebuffer(GL_FRAMEBUFFER, target.framebuffer);
        api_.viewport(0, 0, static_cast<gl::Size>(target.resolution.width),
                      static_cast<gl::Size>(target.resolution.height));
        api_.clear_color(0.0F, 0.0F, 0.0F, 1.0F);
        api_.clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
        const Error clear_status = check_gl("initializing scaled render target");
        if (clear_status != Error::None) {
            destroy_target(target);
            return clear_status;
        }
        targets_.emplace(handle, target);
        internal_pixels_allocated_ += requested_pixels;
        stats_.internal_pixels_allocated = internal_pixels_allocated_;
        return Error::None;
    } catch (const std::bad_alloc&) {
        destroy_target(target);
        return fail(Error::OutOfMemory, "Host allocation failed tracking GLES render target");
    } catch (...) {
        destroy_target(target);
        return fail(Error::BackendFailure, "Unexpected failure creating GLES render target");
    }
}

Error Gles3Backend::destroy_render_target(std::uint32_t handle) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return Error::NotInitialized;
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "Render-target destruction must run on the EGL context thread");
    const auto found = targets_.find(handle);
    if (found == targets_.end()) return fail(Error::InvalidHandle, "Unknown GLES render target");
    const std::uint64_t released_pixels =
        static_cast<std::uint64_t>(found->second.resolution.width) * found->second.resolution.height;
    destroy_target(found->second);
    targets_.erase(found);
    internal_pixels_allocated_ -= std::min(internal_pixels_allocated_, released_pixels);
    stats_.internal_pixels_allocated = internal_pixels_allocated_;
    return Error::None;
}

std::uint64_t Gles3Backend::program_key(std::uint32_t vertex,
                                        std::uint32_t fragment) noexcept {
    return (static_cast<std::uint64_t>(vertex) << 32U) | fragment;
}

Error Gles3Backend::register_translated_program(const TranslatedProgramPair& description) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return Error::NotInitialized;
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "Translated programs must be registered on the EGL context thread");
    if (description.guest_vertex_program == 0U || description.guest_fragment_program == 0U ||
        (description.guest_vertex_program & 3U) != 0U ||
        (description.guest_fragment_program & 3U) != 0U ||
        description.vertex_shader_source.empty() || description.fragment_shader_source.empty()) {
        return fail(Error::InvalidValue, "Translated program pair has invalid guest keys or empty GLES source");
    }
    if (!valid_pipeline_state(description.state))
        return fail(Error::InvalidValue, "Translated program contains an invalid GLES pipeline state");

    gl::UInt program = 0U;
    try {
        std::array<bool, 256U> occupied_locations{};
        for (const VertexAttributeLayout& attribute : description.attributes) {
            const std::uint32_t scalar_bytes = element_scalar_bytes(attribute.scalar_type);
            if (scalar_bytes == 0U || attribute.component_count == 0U ||
                attribute.component_count > 4U || attribute.stream_index >= kMaximumVertexStreams ||
                attribute.location >= static_cast<std::uint32_t>(maximum_vertex_attributes_) ||
                attribute.location >= occupied_locations.size() || attribute.stride == 0U ||
                static_cast<std::uint64_t>(attribute.offset) +
                    static_cast<std::uint64_t>(scalar_bytes) * attribute.component_count > attribute.stride ||
                occupied_locations[attribute.location]) {
                return fail(Error::InvalidValue, "Translated vertex attribute layout is invalid or exceeds GLES limits");
            }
            occupied_locations[attribute.location] = true;
        }

        program = link_program(description.vertex_shader_source,
            description.fragment_shader_source, description.attributes);
        if (program == 0U) return Error::BackendFailure;

        const Error gl_status = check_gl("linking translated GXM pipeline");
        if (gl_status != Error::None) {
            api_.delete_program(program);
            return gl_status;
        }

        ProgramState replacement;
        replacement.program = program;
        replacement.attributes = description.attributes;
        replacement.state = description.state;

        const std::uint64_t key = program_key(description.guest_vertex_program,
                                              description.guest_fragment_program);
        auto found = programs_.find(key);
        if (found == programs_.end()) {
            programs_.emplace(key, std::move(replacement));
        } else {
            const gl::UInt previous = found->second.program;
            found->second = std::move(replacement);
            if (previous != 0U) api_.delete_program(previous);
        }
        return Error::None;
    } catch (const std::bad_alloc&) {
        if (program != 0U) api_.delete_program(program);
        return fail(Error::OutOfMemory, "Host allocation failed caching translated GXM program pair");
    } catch (...) {
        if (program != 0U) api_.delete_program(program);
        return fail(Error::BackendFailure, "Unexpected failure registering translated GXM program pair");
    }
}

Error Gles3Backend::unregister_translated_program(std::uint32_t vertex_program,
                                                  std::uint32_t fragment_program) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return Error::NotInitialized;
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "Translated programs must be unregistered on the EGL context thread");
    const auto found = programs_.find(program_key(vertex_program, fragment_program));
    if (found == programs_.end()) return fail(Error::InvalidHandle, "Unknown translated GXM program pair");
    if (found->second.program != 0U) api_.delete_program(found->second.program);
    programs_.erase(found);
    return check_gl("unregistering translated GXM program pair");
}

Error Gles3Backend::submit_scene(const ScenePacket& scene,
                                 armv7::VirtualMemory& guest_memory) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return Error::NotInitialized;
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "GXM scenes must be submitted on the EGL context thread");
    if (!contexts_.contains(scene.context_handle))
        return fail(Error::InvalidHandle, "Scene references an unknown GLES GXM context");
    auto target = targets_.find(scene.render_target_handle);
    if (target == targets_.end())
        return fail(Error::InvalidHandle, "Scene references an unknown GLES render target");

    const auto cleanup_bindings = [this]() noexcept {
        api_.use_program(0U);
        api_.bind_vertex_array(0U);
        api_.bind_buffer(GL_ARRAY_BUFFER, 0U);
        api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
    };
    try {
    // These guest records contain Vita PBE/ZLS layout and backing-memory semantics.
    // They are not interchangeable with the private GLES FBO; reject until decoded.
    if (scene.color_surface != 0U || scene.depth_stencil_surface != 0U ||
        scene.fragment_sync_object != 0U) {
        return fail(Error::Unsupported,
            "Guest color/depth surface backing or fragment sync semantics are not implemented by this GLES stage");
    }

    TargetState& render_target = target->second;
    api_.bind_framebuffer(GL_FRAMEBUFFER, render_target.framebuffer);
    api_.viewport(0, 0, static_cast<gl::Size>(render_target.resolution.width),
                  static_cast<gl::Size>(render_target.resolution.height));
    api_.color_mask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

    if (scene.has_valid_region) {
        const std::uint64_t source_width = render_target.info.width;
        const std::uint64_t source_height = render_target.info.height;
        const std::uint32_t scissor_width = std::max(1U, static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(scene.valid_region.x_max + 1U) *
             render_target.resolution.width) / source_width));
        const std::uint32_t scissor_height = std::max(1U, static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(scene.valid_region.y_max + 1U) *
             render_target.resolution.height) / source_height));
        api_.enable(GL_SCISSOR_TEST);
        api_.scissor(0, 0,
            static_cast<gl::Size>(std::min(scissor_width, render_target.resolution.width)),
            static_cast<gl::Size>(std::min(scissor_height, render_target.resolution.height)));
    } else {
        api_.disable(GL_SCISSOR_TEST);
    }

    for (const DrawCommand& draw : scene.draws) {
        const auto program_it = programs_.find(program_key(
            draw.vertex_program, draw.fragment_program));
        if (program_it == programs_.end()) {
            api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
            return fail(Error::Unsupported,
                "No translated GLES pipeline is registered for this guest vertex/fragment program pair");
        }
        if (draw.indices.empty() || draw.indices.size() > kMaximumIndicesPerDraw) {
            api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
            return fail(Error::InvalidIndexCount, "Scene draw has an invalid index snapshot");
        }

        gl::Enum primitive = GL_TRIANGLES;
        std::vector<std::uint32_t> expanded_edges;
        const std::vector<std::uint32_t>* indices = &draw.indices;
        switch (draw.primitive_type) {
        case kPrimitiveTriangles: primitive = GL_TRIANGLES; break;
        case kPrimitiveLines: primitive = GL_LINES; break;
        case kPrimitivePoints: primitive = GL_POINTS; break;
        case kPrimitiveTriangleStrip: primitive = GL_TRIANGLE_STRIP; break;
        case kPrimitiveTriangleFan: primitive = GL_TRIANGLE_FAN; break;
        case kPrimitiveTriangleEdges:
            if ((draw.indices.size() % 3U) != 0U) {
                api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
                return fail(Error::InvalidIndexCount, "Triangle-edge draw index count must be divisible by three");
            }
            expanded_edges.reserve(draw.indices.size() * 2U);
            for (std::size_t i = 0U; i < draw.indices.size(); i += 3U) {
                const std::uint32_t a = draw.indices[i];
                const std::uint32_t b = draw.indices[i + 1U];
                const std::uint32_t c = draw.indices[i + 2U];
                expanded_edges.insert(expanded_edges.end(), {a,b,b,c,c,a});
            }
            indices = &expanded_edges;
            primitive = GL_LINES;
            break;
        default:
            api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
            return fail(Error::Unsupported, "GXM primitive type has no GLES mapping");
        }

        const std::uint32_t maximum_index = *std::max_element(indices->begin(), indices->end());
        const std::uint64_t vertex_count = static_cast<std::uint64_t>(maximum_index) + 1U;
        const ProgramState& pipeline = program_it->second;
        std::array<std::uint64_t, kMaximumVertexStreams> required_bytes{};

        for (const VertexAttributeLayout& attribute : pipeline.attributes) {
            const std::uint64_t scalar_bytes = element_scalar_bytes(attribute.scalar_type);
            const std::uint64_t attribute_bytes =
                scalar_bytes * static_cast<std::uint64_t>(attribute.component_count);
            const std::uint64_t last_offset =
                static_cast<std::uint64_t>(maximum_index) * attribute.stride +
                attribute.offset + attribute_bytes;
            required_bytes[attribute.stream_index] =
                std::max(required_bytes[attribute.stream_index], last_offset);
        }

        std::uint64_t total_upload = 0U;
        for (std::size_t stream = 0U; stream < required_bytes.size(); ++stream) {
            if (required_bytes[stream] == 0U) continue;
            if (draw.vertex_streams[stream] == 0U) {
                api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
                return fail(Error::InvalidPointer, "Translated vertex layout references an unbound guest stream");
            }
            if (required_bytes[stream] >
                config_.maximum_vertex_upload_bytes_per_draw -
                    std::min(total_upload, config_.maximum_vertex_upload_bytes_per_draw)) {
                api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
                return fail(Error::OutOfMemory, "Guest vertex upload exceeds the configured per-draw mobile memory budget");
            }
            const std::uint64_t end = static_cast<std::uint64_t>(draw.vertex_streams[stream]) +
                                      required_bytes[stream];
            if (end > kGuestAddressEnd ||
                required_bytes[stream] > std::numeric_limits<std::size_t>::max()) {
                api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
                return fail(Error::InvalidPointer, "Guest vertex buffer range wraps the 32-bit address space");
            }
            total_upload += required_bytes[stream];

            try {
                std::vector<std::uint8_t> snapshot(static_cast<std::size_t>(required_bytes[stream]));
                for (std::size_t byte = 0U; byte < snapshot.size(); ++byte) {
                    snapshot[byte] = guest_memory.read8(
                        draw.vertex_streams[stream] + static_cast<std::uint32_t>(byte),
                        armv7::MemoryPrivilege::User);
                }
                api_.bind_buffer(GL_ARRAY_BUFFER, stream_buffers_[stream]);
                api_.buffer_data(GL_ARRAY_BUFFER,
                    static_cast<gl::SizePtr>(snapshot.size()), snapshot.data(), GL_STREAM_DRAW);
                stats_.uploaded_vertex_bytes += snapshot.size();
            } catch (const std::bad_alloc&) {
                api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
                return fail(Error::OutOfMemory, "Host allocation failed snapshotting guest vertex data");
            } catch (const std::exception&) {
                api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
                return fail(Error::GuestMemoryFault, "Guest vertex stream is not fully readable with User permissions");
            }
        }

        api_.bind_vertex_array(guest_vertex_array_);
        for (const gl::UInt previous : enabled_attributes_) {
            api_.disable_vertex_attrib_array(previous);
        }
        enabled_attributes_.clear();

        for (const VertexAttributeLayout& attribute : pipeline.attributes) {
            api_.bind_buffer(GL_ARRAY_BUFFER, stream_buffers_[attribute.stream_index]);
            api_.enable_vertex_attrib_array(attribute.location);
            api_.vertex_attrib_pointer(attribute.location,
                static_cast<gl::Int>(attribute.component_count),
                to_gl_scalar_type(attribute.scalar_type),
                attribute.normalized ? GL_TRUE : GL_FALSE,
                static_cast<gl::Size>(attribute.stride),
                reinterpret_cast<const void*>(static_cast<std::uintptr_t>(attribute.offset)));
            enabled_attributes_.push_back(attribute.location);
        }

        const std::uint64_t index_bytes =
            static_cast<std::uint64_t>(indices->size()) * sizeof(std::uint32_t);
        if (index_bytes > static_cast<std::uint64_t>(std::numeric_limits<gl::SizePtr>::max())) {
            api_.bind_vertex_array(0U);
            api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
            return fail(Error::InvalidIndexCount, "Expanded index buffer exceeds GLES size range");
        }
        api_.bind_buffer(GL_ELEMENT_ARRAY_BUFFER, index_buffer_);
        api_.buffer_data(GL_ELEMENT_ARRAY_BUFFER, static_cast<gl::SizePtr>(index_bytes),
                         indices->data(), GL_STREAM_DRAW);
        stats_.uploaded_index_bytes += index_bytes;

        api_.use_program(pipeline.program);
        if (pipeline.state.depth_test) api_.enable(GL_DEPTH_TEST);
        else api_.disable(GL_DEPTH_TEST);
        api_.depth_mask(pipeline.state.depth_write ? GL_TRUE : GL_FALSE);
        api_.depth_func(to_gl_depth_function(pipeline.state.depth_function));
        if (pipeline.state.blend) {
            api_.enable(GL_BLEND);
            api_.blend_equation(GL_FUNC_ADD);
            api_.blend_func(to_gl_blend_factor(pipeline.state.source_blend),
                            to_gl_blend_factor(pipeline.state.destination_blend));
        } else {
            api_.disable(GL_BLEND);
        }
        if (pipeline.state.cull_mode == GlesCullMode::None) {
            api_.disable(GL_CULL_FACE);
        } else {
            api_.enable(GL_CULL_FACE);
            const gl::Enum cull = pipeline.state.cull_mode == GlesCullMode::Front ? GL_FRONT :
                pipeline.state.cull_mode == GlesCullMode::Back ? GL_BACK : GL_FRONT_AND_BACK;
            api_.cull_face(cull);
        }
        api_.front_face(pipeline.state.clockwise_front_face ? GL_CW : GL_CCW);
        api_.draw_elements(primitive, static_cast<gl::Size>(indices->size()),
                           GL_UNSIGNED_INT, nullptr);
        const Error draw_status = check_gl("submitting GLES indexed draw");
        if (draw_status != Error::None) {
            api_.use_program(0U);
            api_.bind_vertex_array(0U);
            api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
            return draw_status;
        }
        api_.use_program(0U);
        ++stats_.submitted_draws;
        (void)vertex_count;
    }

    api_.bind_vertex_array(0U);
    api_.bind_buffer(GL_ARRAY_BUFFER, 0U);
    api_.bind_framebuffer(GL_FRAMEBUFFER, 0U);
    ++stats_.submitted_scenes;
    return check_gl("submitting GXM scene");
    } catch (const std::bad_alloc&) {
        cleanup_bindings();
        return fail(Error::OutOfMemory, "Host allocation failed while submitting GXM scene");
    } catch (...) {
        cleanup_bindings();
        return fail(Error::BackendFailure, "Unexpected exception while submitting GXM scene");
    }
}

Error Gles3Backend::present(std::uint32_t render_target_handle,
                            std::uint32_t destination_framebuffer,
                            std::uint32_t output_width,
                            std::uint32_t output_height) noexcept {
    std::lock_guard lock(mutex_);
    if (!initialized_) return Error::NotInitialized;
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "GLES presentation must run on the EGL context thread");
    if (output_width == 0U || output_height == 0U)
        return fail(Error::InvalidValue, "Output surface dimensions must be non-zero");
    const auto found = targets_.find(render_target_handle);
    if (found == targets_.end()) return fail(Error::InvalidHandle, "Unknown GLES render target");

    const TargetState& target = found->second;
    const double fit = std::min(
        static_cast<double>(output_width) / target.info.width,
        static_cast<double>(output_height) / target.info.height);
    const gl::Size viewport_width = static_cast<gl::Size>(std::max(1.0,
        std::floor(target.info.width * fit)));
    const gl::Size viewport_height = static_cast<gl::Size>(std::max(1.0,
        std::floor(target.info.height * fit)));
    const gl::Int viewport_x = static_cast<gl::Int>((output_width -
        static_cast<std::uint32_t>(viewport_width)) / 2U);
    const gl::Int viewport_y = static_cast<gl::Int>((output_height -
        static_cast<std::uint32_t>(viewport_height)) / 2U);

    api_.bind_framebuffer(GL_FRAMEBUFFER, static_cast<gl::UInt>(destination_framebuffer));
    api_.viewport(0, 0, static_cast<gl::Size>(output_width),
                  static_cast<gl::Size>(output_height));
    api_.disable(GL_DEPTH_TEST);
    api_.disable(GL_BLEND);
    api_.disable(GL_CULL_FACE);
    api_.disable(GL_SCISSOR_TEST);
    api_.color_mask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    api_.clear_color(0.0F, 0.0F, 0.0F, 1.0F);
    api_.clear(GL_COLOR_BUFFER_BIT);

    api_.viewport(viewport_x, viewport_y, viewport_width, viewport_height);
    api_.use_program(present_program_);
    api_.active_texture(GL_TEXTURE0);
    api_.bind_texture(GL_TEXTURE_2D, target.color_texture);
    api_.bind_vertex_array(present_vertex_array_);
    api_.draw_arrays(GL_TRIANGLE_STRIP, 0, 4);
    api_.bind_vertex_array(0U);
    api_.bind_texture(GL_TEXTURE_2D, 0U);
    api_.use_program(0U);

    const Error status = check_gl("presenting scaled GXM framebuffer");
    if (status != Error::None) return status;
    ++stats_.presented_frames;
    return Error::None;
}

Error Gles3Backend::set_render_scale(float scale) noexcept {
    std::lock_guard lock(mutex_);
    if (!std::isfinite(scale) || scale < 0.25F || scale > 1.0F)
        return fail(Error::InvalidValue, "Render scale must be within 0.25..1.0");
    if (!initialized_) {
        config_.render_scale = scale;
        return Error::None;
    }
    if (!on_gl_thread()) return fail(Error::ResourceBusy, "Render scale must be changed on the EGL context thread");
    if (!targets_.empty())
        return fail(Error::ResourceBusy, "Destroy render targets before changing render scale");
    config_.render_scale = scale;
    return Error::None;
}

float Gles3Backend::render_scale() const noexcept {
    std::lock_guard lock(mutex_);
    return config_.render_scale;
}

ScaledResolution Gles3Backend::target_resolution(std::uint32_t handle) const noexcept {
    std::lock_guard lock(mutex_);
    const auto found = targets_.find(handle);
    return found == targets_.end() ? ScaledResolution{} : found->second.resolution;
}

Gles3BackendStats Gles3Backend::stats() const noexcept {
    std::lock_guard lock(mutex_);
    return stats_;
}

std::string Gles3Backend::last_error() const {
    std::lock_guard lock(mutex_);
    return last_error_;
}

} // namespace vitabru::gxm
