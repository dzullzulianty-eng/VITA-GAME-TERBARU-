#include "vitabru/gxm/gles3_backend.hpp"

#if defined(__ANDROID__)
#include <GLES3/gl3.h>

namespace vitabru::gxm {

Gles3Api make_android_gles3_api() noexcept {
    Gles3Api api{};
    api.get_string = &glGetString;
    api.get_integerv = &glGetIntegerv;
    api.get_error = &glGetError;

    api.gen_framebuffers = &glGenFramebuffers;
    api.delete_framebuffers = &glDeleteFramebuffers;
    api.bind_framebuffer = &glBindFramebuffer;
    api.check_framebuffer_status = &glCheckFramebufferStatus;
    api.framebuffer_texture_2d = &glFramebufferTexture2D;
    api.framebuffer_renderbuffer = &glFramebufferRenderbuffer;

    api.gen_textures = &glGenTextures;
    api.delete_textures = &glDeleteTextures;
    api.bind_texture = &glBindTexture;
    api.tex_parameteri = &glTexParameteri;
    api.tex_image_2d = &glTexImage2D;
    api.active_texture = &glActiveTexture;

    api.gen_renderbuffers = &glGenRenderbuffers;
    api.delete_renderbuffers = &glDeleteRenderbuffers;
    api.bind_renderbuffer = &glBindRenderbuffer;
    api.renderbuffer_storage = &glRenderbufferStorage;

    api.viewport = &glViewport;
    api.scissor = &glScissor;
    api.enable = &glEnable;
    api.disable = &glDisable;
    api.clear_color = &glClearColor;
    api.clear = &glClear;
    api.depth_mask = &glDepthMask;
    api.depth_func = &glDepthFunc;
    api.blend_func = &glBlendFunc;
    api.blend_equation = &glBlendEquation;
    api.cull_face = &glCullFace;
    api.front_face = &glFrontFace;
    api.color_mask = &glColorMask;

    api.create_shader = &glCreateShader;
    api.shader_source = &glShaderSource;
    api.compile_shader = &glCompileShader;
    api.get_shaderiv = &glGetShaderiv;
    api.get_shader_info_log = &glGetShaderInfoLog;
    api.delete_shader = &glDeleteShader;

    api.create_program = &glCreateProgram;
    api.attach_shader = &glAttachShader;
    api.bind_attrib_location = &glBindAttribLocation;
    api.link_program = &glLinkProgram;
    api.get_programiv = &glGetProgramiv;
    api.get_program_info_log = &glGetProgramInfoLog;
    api.delete_program = &glDeleteProgram;
    api.use_program = &glUseProgram;
    api.get_uniform_location = &glGetUniformLocation;
    api.uniform1i = &glUniform1i;

    api.gen_vertex_arrays = &glGenVertexArrays;
    api.delete_vertex_arrays = &glDeleteVertexArrays;
    api.bind_vertex_array = &glBindVertexArray;
    api.gen_buffers = &glGenBuffers;
    api.delete_buffers = &glDeleteBuffers;
    api.bind_buffer = &glBindBuffer;
    api.buffer_data = &glBufferData;
    api.enable_vertex_attrib_array = &glEnableVertexAttribArray;
    api.disable_vertex_attrib_array = &glDisableVertexAttribArray;
    api.vertex_attrib_pointer = &glVertexAttribPointer;
    api.draw_elements = &glDrawElements;
    api.draw_arrays = &glDrawArrays;
    return api;
}

} // namespace vitabru::gxm
#endif
