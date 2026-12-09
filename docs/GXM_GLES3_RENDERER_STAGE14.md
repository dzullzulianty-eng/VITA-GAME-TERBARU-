# VITA BRU — Stage 14: GLES 3 scaled GXM renderer foundation

## Objective and scale policy

This stage adds an OpenGL ES 3 backend to the previously abstract GXM backend contract. Its default internal render scale is **0.75** on both axes:

\[
W_{internal} = round(0.75 W_{guest}), \qquad
H_{internal} = round(0.75 H_{guest})
\]

A 960×544 guest target therefore produces a 720×408 internal target. This has 56.25% of the guest full-resolution pixel count, i.e. 43.75% fewer color/depth pixels before upscaling. It does not guarantee a proportional reduction in frame time because shader, vertex, memory-bandwidth, synchronization and CPU costs remain.

The backend has a default aggregate maximum of 1,048,576 internal pixels across all live render targets and clamps each dimension to the GLES device's GL_MAX_TEXTURE_SIZE. With RGBA8 plus DEPTH24_STENCIL8 this caps the nominal attachment payload at about 8 MiB before driver allocation overhead. The default per-draw guest vertex upload limit is 8 MiB. These limits are configurable.

## Implemented path

1. An Android EGL owner creates a GLES 3 context and makes it current on the rendering thread.
2. The caller creates a Gles3Backend using make_android_gles3_api() and initializes it on that thread.
3. GXM context and render-target lifecycle calls create backend records and scaled off-screen framebuffer objects.
4. A future GXP/USSE translator (or a test fixture today) registers a translated vertex/fragment GLSL ES 3 pair keyed by the guest program object addresses, with an explicit vertex-attribute layout and bounded pipeline state.
5. GXM ScenePacket submissions locate the registered pair, validate required vertex ranges against guest VirtualMemory using User privilege, snapshot bounded vertex buffers, upload those buffers and U32 index snapshots, then submit supported primitive draws to the scaled FBO.
6. present() samples the target color texture with linear filtering and draws a fullscreen quad into the caller-selected framebuffer. It fits the original guest aspect ratio into the output dimensions and clears uncovered bars to black.

The presentation quad and game-mesh VAOs are separate so a guest draw cannot overwrite the present pipeline's attribute bindings. GL object creation, submission and destruction are tied to the EGL owner thread. Missing program translation or unsupported guest resources return errors; no arbitrary guest binary is treated as GLES shader source.

## Implemented subset

- GLES 3.x function dispatch, Android GLES3 symbol adapter, context-thread affinity.
- Scaled RGBA8 color texture + DEPTH24_STENCIL8 renderbuffer + framebuffer per GXM target.
- Default 0.75x render resolution, maximum texture-size and aggregate active-target internal-pixel caps.
- Explicitly registered translated shader pairs; compile/link status and bounded info logs.
- Vertex attribute layout support for float32/float16 and signed/unsigned 8/16-bit scalar data through glVertexAttribPointer conversion.
- Per-draw guest vertex stream range calculation from maximum index and explicit attribute stride/offset/component size; guest bytes are read through VirtualMemory with User privilege and capped before host upload.
- U32 index buffer upload, triangles, lines, points, triangle strip/fan and triangle-edge expansion to line pairs.
- Depth test/write/function, additive blend equation and selected blend factors, cull mode/front-face state.
- Linear filtered presentation and aspect-ratio fit to the output framebuffer.
- GPU error propagation, exception-to-backend-error translation and basic submission/upload/presentation counters.

## Deliberately unsupported

The GXM frontend currently supplies guest program object addresses and stream start addresses, but does not parse Vita GXP program metadata. This backend therefore requires an external translator to register valid GLSL ES 3 programs and their vertex layouts.

This stage does not yet implement:
- GXP container/program parser, USSE instruction decoder, shader patcher and guest-to-GLSL/SPIR-V translation.
- Vita PBE color-surface word interpretation, render-target backing address lookup, tiled/swizzled layout translation or guest color/depth storage coherence.
- Vita ZLS/depth-stencil surface interpretation.
- SceGxmTexture format/type/pitch/tile/swizzle decoding, PVRTC/ETC/UBC formats, palettes, mip chains, sampler state or texture uploads.
- Guest uniforms, uniform buffers, shader constants and sampler binding.
- Complete GXM blend/depth/stencil/viewport/scissor/raster state, masks, clear commands, resolve and multisampling.
- Vertex/index-source remapping, instancing, non-indexed draws, all indexed primitive variants and full attribute-format conversion semantics.
- Vertex/fragment sync objects, deferred contexts, display queue callbacks/fences and asynchronous GPU completion.
- Android Java/Kotlin Surface lifecycle, EGL surface recreation/resizing, swap-buffers integration, JNI bridge, audio/input and APK.

Because the existing GXM Runtime validates a guest color surface as a 0x30-byte record and a depth/stencil surface as a 0x14-byte record but does not decode the embedded Vita PBE/ZLS state, the GLES backend explicitly rejects scenes carrying those non-null surface records. It does not silently redirect such a scene to a private FBO and claim success.

## Helio/mobile performance interpretation

At 0.75x per axis, target pixel count falls to 56.25% of full resolution. The GLES backend also caps target dimensions and per-draw guest vertex upload memory. This is a workload bound, not a benchmark. No real Helio/Mali device profiling, thermal test, frame pacing measurement, GPU timer query or sustained game test is claimed by the native mock-dispatch CI.

The backend requests an OpenGL ES 3.x context. The Android symbol adapter maps GLES 3 entry points but does not create EGL contexts or Android window surfaces; those belong to the absent Android platform layer.

## Validation

The GLES backend test target injects a fake GLES dispatch and validates:
- 960×544 to 720×408 scale and memory cap.
- GLES3 requirement and complete dispatch table.
- off-screen color/depth target creation and presentation viewport/aspect fit.
- translated program registration, indexed draw calls and byte upload counters.
- absent shader translation and unknown Vita surface records rejected explicitly.
- vertex layout bounds and guest User-memory access.
- render scale changes blocked while targets are alive.
- aggregate internal-pixel budget across simultaneous render targets.
- GL thread ownership, incomplete framebuffer/MSAA errors and GL error propagation.

Native CTest and ASan/UBSan validate the host-side contracts, and the CI additionally cross-compiles the Android arm64-v8a target with the NDK (including the Android GLES3 symbol adapter). The Android cross-build verifies compilation/link configuration only: it does not execute the Android GLES driver, verify a Mali GPU, translate Vita shaders, render retail game frames, or prove commercial game compatibility.
