#include "vitabru/gxm/gles3_backend.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace vitabru::armv7;
using namespace vitabru::gxm;

namespace {
struct Failure : std::runtime_error { using std::runtime_error::runtime_error; };
#define CHECK(x) do { if (!(x)) throw Failure(std::string("failed: ") + #x + " at line " + std::to_string(__LINE__)); } while (false)

struct FakeGlState {
    gl::UInt next_id{1U};
    gl::Enum error{};
    gl::Enum framebuffer_status{0x8CD5U};
    gl::Int maximum_texture_size{4096};
    gl::Int maximum_vertex_attributes{16};
    gl::Int viewport_x{}, viewport_y{}, viewport_width{}, viewport_height{};
    gl::Size last_draw_element_count{};
    gl::Size last_draw_array_count{};
    gl::Enum last_primitive{};
    std::uint64_t total_buffer_bytes{};
    std::uint64_t total_draw_elements{};
    std::uint64_t total_draw_arrays{};
    std::uint64_t total_framebuffers{};
    std::uint64_t total_textures{};
    std::uint64_t total_renderbuffers{};
};
FakeGlState fake{};

const unsigned char* fake_get_string(gl::Enum name) {
    static constexpr unsigned char version[] = "OpenGL ES 3.2 Fake Renderer";
    return name == 0x1F02U ? version : nullptr;
}
void fake_get_integerv(gl::Enum name, gl::Int* value) {
    if (name == 0x0D33U) *value = fake.maximum_texture_size;
    else if (name == 0x8869U) *value = fake.maximum_vertex_attributes;
    else *value = 0;
}
gl::Enum fake_get_error() { const auto value=fake.error; fake.error=0U; return value; }
void fake_gen(gl::Size count, gl::UInt* ids) {
    for (gl::Size i=0;i<count;++i) ids[i]=fake.next_id++;
}
void fake_delete(gl::Size, const gl::UInt*) {}
void fake_bind(gl::Enum, gl::UInt) {}
void fake_bind_vertex_array(gl::UInt) {}
gl::Enum fake_check_framebuffer(gl::Enum) { return fake.framebuffer_status; }
void fake_framebuffer_texture(gl::Enum,gl::Enum,gl::Enum,gl::UInt,gl::Int) {}
void fake_framebuffer_renderbuffer(gl::Enum,gl::Enum,gl::Enum,gl::UInt) {}
void fake_tex_parameter(gl::Enum,gl::Enum,gl::Int) {}
void fake_tex_image(gl::Enum,gl::Int,gl::Int,gl::Size,gl::Size,gl::Int,gl::Enum,gl::Enum,const void*) {
    ++fake.total_textures;
}
void fake_active_texture(gl::Enum) {}
void fake_renderbuffer_storage(gl::Enum,gl::Enum,gl::Size,gl::Size) { ++fake.total_renderbuffers; }
void fake_viewport(gl::Int x,gl::Int y,gl::Size w,gl::Size h) {
    fake.viewport_x=x;fake.viewport_y=y;fake.viewport_width=w;fake.viewport_height=h;
}
void fake_scissor(gl::Int,gl::Int,gl::Size,gl::Size) {}
void fake_toggle(gl::Enum) {}
void fake_clear_color(gl::Float,gl::Float,gl::Float,gl::Float) {}
void fake_clear(std::uint32_t) {}
void fake_depth_mask(gl::Boolean) {}
void fake_depth_func(gl::Enum) {}
void fake_blend_func(gl::Enum,gl::Enum) {}
void fake_blend_equation(gl::Enum) {}
void fake_cull_face(gl::Enum) {}
void fake_front_face(gl::Enum) {}
void fake_color_mask(gl::Boolean,gl::Boolean,gl::Boolean,gl::Boolean) {}

gl::UInt fake_create_shader(gl::Enum) { return fake.next_id++; }
void fake_shader_source(gl::UInt,gl::Size,const gl::Char* const*,const gl::Int*) {}
void fake_compile_shader(gl::UInt) {}
void fake_get_shaderiv(gl::UInt,gl::Enum name,gl::Int* value) {
    *value = name==0x8B81U ? 1 : 0;
}
void fake_get_shader_log(gl::UInt,gl::Size,gl::Size* length,gl::Char* log) {
    if(length) *length=0;
    if(log) log[0]='\0';
}
void fake_delete_shader(gl::UInt) {}
gl::UInt fake_create_program() { return fake.next_id++; }
void fake_attach_shader(gl::UInt,gl::UInt) {}
void fake_bind_attrib(gl::UInt,gl::UInt,const gl::Char*) {}
void fake_link_program(gl::UInt) {}
void fake_get_programiv(gl::UInt,gl::Enum name,gl::Int* value) {
    *value = name==0x8B82U ? 1 : 0;
}
void fake_get_program_log(gl::UInt,gl::Size,gl::Size* length,gl::Char* log) {
    if(length) *length=0;
    if(log) log[0]='\0';
}
void fake_delete_program(gl::UInt) {}
void fake_use_program(gl::UInt) {}
gl::Int fake_uniform_location(gl::UInt,const gl::Char*) { return 0; }
void fake_uniform1i(gl::Int,gl::Int) {}
void fake_buffer_data(gl::Enum,gl::SizePtr size,const void*,gl::Enum) {
    if(size>0)fake.total_buffer_bytes+=static_cast<std::uint64_t>(size);
}
void fake_enable_attrib(gl::UInt) {}
void fake_disable_attrib(gl::UInt) {}
void fake_attrib_pointer(gl::UInt,gl::Int,gl::Enum,gl::Boolean,gl::Size,const void*) {}
void fake_draw_elements(gl::Enum primitive,gl::Size count,gl::Enum,const void*) {
    fake.last_primitive=primitive;fake.last_draw_element_count=count;++fake.total_draw_elements;
}
void fake_draw_arrays(gl::Enum primitive,gl::Int,gl::Size count) {
    fake.last_primitive=primitive;fake.last_draw_array_count=count;++fake.total_draw_arrays;
}

Gles3Api fake_api() {
    Gles3Api api{};
    api.get_string=&fake_get_string;api.get_integerv=&fake_get_integerv;api.get_error=&fake_get_error;
    api.gen_framebuffers=&fake_gen;api.delete_framebuffers=&fake_delete;
    api.bind_framebuffer=&fake_bind;api.check_framebuffer_status=&fake_check_framebuffer;
    api.framebuffer_texture_2d=&fake_framebuffer_texture;
    api.framebuffer_renderbuffer=&fake_framebuffer_renderbuffer;
    api.gen_textures=&fake_gen;api.delete_textures=&fake_delete;
    api.bind_texture=&fake_bind;api.tex_parameteri=&fake_tex_parameter;
    api.tex_image_2d=&fake_tex_image;api.active_texture=&fake_active_texture;
    api.gen_renderbuffers=&fake_gen;api.delete_renderbuffers=&fake_delete;
    api.bind_renderbuffer=&fake_bind;api.renderbuffer_storage=&fake_renderbuffer_storage;
    api.viewport=&fake_viewport;api.scissor=&fake_scissor;
    api.enable=&fake_toggle;api.disable=&fake_toggle;
    api.clear_color=&fake_clear_color;api.clear=&fake_clear;
    api.depth_mask=&fake_depth_mask;api.depth_func=&fake_depth_func;
    api.blend_func=&fake_blend_func;api.blend_equation=&fake_blend_equation;
    api.cull_face=&fake_cull_face;api.front_face=&fake_front_face;api.color_mask=&fake_color_mask;
    api.create_shader=&fake_create_shader;api.shader_source=&fake_shader_source;
    api.compile_shader=&fake_compile_shader;api.get_shaderiv=&fake_get_shaderiv;
    api.get_shader_info_log=&fake_get_shader_log;api.delete_shader=&fake_delete_shader;
    api.create_program=&fake_create_program;api.attach_shader=&fake_attach_shader;
    api.bind_attrib_location=&fake_bind_attrib;api.link_program=&fake_link_program;
    api.get_programiv=&fake_get_programiv;api.get_program_info_log=&fake_get_program_log;
    api.delete_program=&fake_delete_program;api.use_program=&fake_use_program;
    api.get_uniform_location=&fake_uniform_location;api.uniform1i=&fake_uniform1i;
    api.gen_vertex_arrays=&fake_gen;api.delete_vertex_arrays=&fake_delete;
    api.bind_vertex_array=&fake_bind_vertex_array;api.gen_buffers=&fake_gen;api.delete_buffers=&fake_delete;
    api.bind_buffer=&fake_bind;api.buffer_data=&fake_buffer_data;
    api.enable_vertex_attrib_array=&fake_enable_attrib;api.disable_vertex_attrib_array=&fake_disable_attrib;
    api.vertex_attrib_pointer=&fake_attrib_pointer;
    api.draw_elements=&fake_draw_elements;api.draw_arrays=&fake_draw_arrays;
    return api;
}

void test_resolution_scale_and_memory_budget() {
    const auto vita = calculate_scaled_resolution(960U,544U,0.75F,4096U,1024ULL*1024ULL);
    CHECK(vita.width==720U);
    CHECK(vita.height==408U);
    CHECK(vita.effective_scale>0.749F && vita.effective_scale<0.751F);

    const auto capped = calculate_scaled_resolution(1920U,1080U,0.75F,1024U,500000ULL);
    CHECK(capped.width<=1024U);
    CHECK(capped.height<=1024U);
    CHECK(static_cast<std::uint64_t>(capped.width)*capped.height<=500000ULL);
    CHECK(capped.width>0U && capped.height>0U);

    const auto invalid = calculate_scaled_resolution(0U,544U,0.75F,4096U,100000ULL);
    CHECK(invalid.width==0U && invalid.height==0U);
}

void test_gles_dispatch_validation_and_device_requirement() {
    Gles3Api incomplete{};
    Gles3Backend invalid(incomplete);
    CHECK(invalid.initialize({})==Error::Unsupported);

    fake=FakeGlState{};
    Gles3Backend backend(fake_api());
    CHECK(backend.initialize({})==Error::None);
    CHECK(backend.terminate()==Error::None);

    fake=FakeGlState{};
    Gles3Api api=fake_api();
    static constexpr unsigned char es2[]="OpenGL ES 2.0 Fake";
    api.get_string=[](gl::Enum)->const unsigned char* { return es2; };
    Gles3Backend es2_backend(api);
    CHECK(es2_backend.initialize({})==Error::Unsupported);
}

struct GuestFixture {
    PhysicalMemory physical;
    VirtualMemory memory;
    static constexpr std::uint32_t virtual_base=0x81000000U;
    static constexpr std::uint32_t physical_base=0x31000000U;
    GuestFixture():memory(physical) {
        physical.add_region(physical_base,0x10000U,PhysicalMemoryKind::MainRam,
                            PhysicalMemory::ReadWrite,"GLES guest streams");
        memory.map(virtual_base,physical_base,0x10000U,PagePermissions::user_rw());
        for(std::uint32_t i=0;i<128U;++i)
            memory.write8(virtual_base+0x1000U+i,static_cast<std::uint8_t>(i),MemoryPrivilege::User);
    }
};

TranslatedProgramPair simple_program() {
    TranslatedProgramPair program;
    program.guest_vertex_program=0x81002000U;
    program.guest_fragment_program=0x81002004U;
    program.vertex_shader_source=R"(#version 300 es
precision highp float;
layout(location=0) in vec3 aPosition;
layout(location=1) in vec4 aColor;
out vec4 vColor;
void main(){gl_Position=vec4(aPosition,1.0);vColor=aColor;}
)";
    program.fragment_shader_source=R"(#version 300 es
precision mediump float;
in vec4 vColor;
out vec4 color;
void main(){color=vColor;}
)";
    program.attributes={
        {0U,0U,3U,VertexScalarType::Float32,false,28U,0U},
        {1U,0U,4U,VertexScalarType::Float32,false,28U,12U}
    };
    program.state.depth_test=true;
    program.state.depth_write=true;
    return program;
}

void test_backend_create_scaled_target_register_pipeline_draw_and_present() {
    fake=FakeGlState{};
    GuestFixture guest;
    Gles3Backend backend(fake_api());
    CHECK(backend.initialize({})==Error::None);
    CHECK(backend.create_context(1U,{})==Error::None);

    RenderTargetInfo target_info;
    target_info.width=960U;target_info.height=544U;target_info.scenes_per_frame=1U;
    CHECK(backend.create_render_target(7U,target_info)==Error::None);
    const auto resolution=backend.target_resolution(7U);
    CHECK(resolution.width==720U && resolution.height==408U);
    CHECK(backend.render_scale()>0.749F && backend.render_scale()<0.751F);

    const auto program=simple_program();
    CHECK(backend.register_translated_program(program)==Error::None);

    ScenePacket scene;
    scene.context_handle=1U;scene.render_target_handle=7U;
    DrawCommand draw;
    draw.primitive_type=0U;
    draw.index_format=0U;
    draw.vertex_program=program.guest_vertex_program;
    draw.fragment_program=program.guest_fragment_program;
    draw.vertex_streams[0]=GuestFixture::virtual_base+0x1000U;
    draw.indices={0U,1U,2U};
    scene.draws.push_back(draw);
    CHECK(backend.submit_scene(scene,guest.memory)==Error::None);
    CHECK(fake.total_draw_elements==1U);
    CHECK(fake.last_draw_element_count==3);
    CHECK(fake.total_buffer_bytes>=84U+3U*sizeof(std::uint32_t));

    CHECK(backend.present(7U,0U,1920U,1080U)==Error::None);
    CHECK(fake.total_draw_arrays==1U);
    CHECK(fake.last_draw_array_count==4);
    CHECK(fake.last_primitive==0x0005U);
    CHECK(fake.viewport_width==1905);
    CHECK(fake.viewport_height==1080);
    CHECK(fake.viewport_x==7);

    const auto stats=backend.stats();
    CHECK(stats.submitted_scenes==1U);
    CHECK(stats.submitted_draws==1U);
    CHECK(stats.uploaded_vertex_bytes==84U);
    CHECK(stats.uploaded_index_bytes==12U);
    CHECK(stats.presented_frames==1U);
    CHECK(stats.maximum_texture_size==4096U);

    CHECK(backend.unregister_translated_program(program.guest_vertex_program,
                                                  program.guest_fragment_program)==Error::None);
    CHECK(backend.destroy_render_target(7U)==Error::None);
    CHECK(backend.destroy_context(1U)==Error::None);
    CHECK(backend.terminate()==Error::None);
}

void test_aggregate_internal_pixel_budget_bounds_multiple_targets() {
    fake=FakeGlState{};
    Gles3BackendConfig config;
    config.maximum_internal_pixels=300000U;
    Gles3Backend backend(fake_api(),config);
    CHECK(backend.initialize({})==Error::None);
    RenderTargetInfo info;info.width=960U;info.height=544U;
    CHECK(backend.create_render_target(1U,info)==Error::None);
    CHECK(backend.target_resolution(1U).width==720U);
    CHECK(backend.stats().internal_pixels_allocated==293760U);
    CHECK(backend.create_render_target(2U,info)==Error::OutOfMemory);
    CHECK(backend.stats().internal_pixels_allocated==293760U);
    CHECK(backend.destroy_render_target(1U)==Error::None);
    CHECK(backend.stats().internal_pixels_allocated==0U);
    CHECK(backend.create_render_target(2U,info)==Error::None);
    CHECK(backend.destroy_render_target(2U)==Error::None);
    CHECK(backend.terminate()==Error::None);
}

void test_backend_rejects_untranslated_program_and_guest_surface_records() {
    fake=FakeGlState{};
    GuestFixture guest;
    Gles3Backend backend(fake_api());
    CHECK(backend.initialize({})==Error::None);
    CHECK(backend.create_context(1U,{})==Error::None);
    RenderTargetInfo target_info;target_info.width=960U;target_info.height=544U;
    CHECK(backend.create_render_target(7U,target_info)==Error::None);

    ScenePacket missing;
    missing.context_handle=1U;missing.render_target_handle=7U;
    DrawCommand draw;draw.vertex_program=0x81002000U;draw.fragment_program=0x81002004U;
    draw.vertex_streams[0]=GuestFixture::virtual_base+0x1000U;
    draw.indices={0U,1U,2U};missing.draws.push_back(draw);
    CHECK(backend.submit_scene(missing,guest.memory)==Error::Unsupported);
    CHECK(fake.total_draw_elements==0U);

    auto program=simple_program();
    CHECK(backend.register_translated_program(program)==Error::None);
    missing.color_surface=GuestFixture::virtual_base+0x1800U;
    CHECK(backend.submit_scene(missing,guest.memory)==Error::Unsupported);
    CHECK(fake.total_draw_elements==0U);

    CHECK(backend.destroy_render_target(7U)==Error::None);
    CHECK(backend.destroy_context(1U)==Error::None);
    CHECK(backend.terminate()==Error::None);
}

void test_backend_validates_vertex_layout_and_user_memory() {
    fake=FakeGlState{};
    GuestFixture guest;
    Gles3Backend backend(fake_api());
    CHECK(backend.initialize({})==Error::None);
    CHECK(backend.create_context(1U,{})==Error::None);
    RenderTargetInfo target_info;target_info.width=960U;target_info.height=544U;
    CHECK(backend.create_render_target(7U,target_info)==Error::None);

    auto invalid=simple_program();
    invalid.attributes[0].stride=8U;
    CHECK(backend.register_translated_program(invalid)==Error::InvalidValue);
    auto valid=simple_program();
    CHECK(backend.register_translated_program(valid)==Error::None);

    ScenePacket scene;scene.context_handle=1U;scene.render_target_handle=7U;
    DrawCommand draw;draw.vertex_program=valid.guest_vertex_program;
    draw.fragment_program=valid.guest_fragment_program;
    draw.vertex_streams[0]=0x90000000U;draw.indices={0U,1U,2U};
    scene.draws.push_back(draw);
    CHECK(backend.submit_scene(scene,guest.memory)==Error::GuestMemoryFault);
    CHECK(fake.total_draw_elements==0U);

    draw.vertex_streams[0]=GuestFixture::virtual_base+0x1000U;
    scene.draws[0]=draw;
    CHECK(backend.submit_scene(scene,guest.memory)==Error::None);
    CHECK(fake.total_draw_elements==1U);

    CHECK(backend.destroy_render_target(7U)==Error::None);
    CHECK(backend.destroy_context(1U)==Error::None);
    CHECK(backend.terminate()==Error::None);
}

void test_backend_rejects_non_owner_thread_and_scale_change_with_live_target() {
    fake=FakeGlState{};
    Gles3Backend backend(fake_api());
    CHECK(backend.initialize({})==Error::None);
    RenderTargetInfo info;info.width=960U;info.height=544U;
    CHECK(backend.create_render_target(7U,info)==Error::None);
    CHECK(backend.set_render_scale(0.5F)==Error::ResourceBusy);

    std::atomic<Error> thread_result{Error::None};
    std::thread other([&] {
        thread_result.store(backend.present(7U,0U,1920U,1080U),std::memory_order_release);
    });
    other.join();
    CHECK(thread_result.load(std::memory_order_acquire)==Error::ResourceBusy);

    CHECK(backend.destroy_render_target(7U)==Error::None);
    CHECK(backend.set_render_scale(0.75F)==Error::None);
    CHECK(backend.terminate()==Error::None);
}

void test_gl_error_is_not_discarded_during_target_creation() {
    fake=FakeGlState{};
    Gles3Backend backend(fake_api());
    CHECK(backend.initialize({})==Error::None);
    RenderTargetInfo info;info.width=960U;info.height=544U;
    fake.error=0x0502U;
    CHECK(backend.create_render_target(3U,info)==Error::BackendFailure);
    const std::string diagnostic=backend.last_error();
    CHECK(diagnostic.find("0x502")!=std::string::npos);
    CHECK(backend.destroy_render_target(3U)==Error::InvalidHandle);
    CHECK(backend.terminate()==Error::None);
}

void test_backend_multisample_and_gl_failures_are_explicit() {
    fake=FakeGlState{};
    Gles3Backend backend(fake_api());
    CHECK(backend.initialize({})==Error::None);
    RenderTargetInfo info;info.width=960U;info.height=544U;info.multisample_mode=1U;
    CHECK(backend.create_render_target(9U,info)==Error::Unsupported);

    fake.framebuffer_status=0x8CD6U;
    info.multisample_mode=0U;info.flags=1U;
    CHECK(backend.create_render_target(10U,info)==Error::Unsupported);
    info.flags=0U;
    CHECK(backend.create_render_target(10U,info)==Error::BackendFailure);
    CHECK(backend.destroy_render_target(10U)==Error::InvalidHandle);
    CHECK(backend.terminate()==Error::None);
}

} // namespace

int main() {
    const std::vector<std::pair<const char*,void(*)()>> tests{
        {"0.75 scale resolution and mobile pixel budget",test_resolution_scale_and_memory_budget},
        {"GLES dispatch and GLES 3 context requirement",test_gles_dispatch_validation_and_device_requirement},
        {"scaled target, translated pipeline, indexed draw and present",test_backend_create_scaled_target_register_pipeline_draw_and_present},
        {"aggregate internal pixel budget across render targets",test_aggregate_internal_pixel_budget_bounds_multiple_targets},
        {"untranslated guest shader and unknown surface rejection",test_backend_rejects_untranslated_program_and_guest_surface_records},
        {"vertex layout and User memory validation",test_backend_validates_vertex_layout_and_user_memory},
        {"GL thread ownership and safe render-scale changes",test_backend_rejects_non_owner_thread_and_scale_change_with_live_target},
        {"GL errors are reported rather than swallowed",test_gl_error_is_not_discarded_during_target_creation},
        {"unsupported multisample and incomplete framebuffer errors",test_backend_multisample_and_gl_failures_are_explicit},
    };
    unsigned passed=0U;
    for(const auto& [name,test]:tests){
        try{test();++passed;std::cout<<"[PASS] "<<name<<'\n';}
        catch(const std::exception& error){std::cerr<<"[FAIL] "<<name<<": "<<error.what()<<'\n';return 1;}
    }
    std::cout<<passed<<"/"<<tests.size()<<" tests passed\n";
    return 0;
}
