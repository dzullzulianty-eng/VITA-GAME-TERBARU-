# Stage 7A — GXM guest front end and command processor contract

## Scope

This stage introduces the first GXM-specific subsystem without claiming that the emulator can render a retail game yet. It provides:

- Explicit 32-bit guest ABI records for SceGxmInitializeParams, SceGxmContextParams, SceGxmRenderTargetParams, valid regions, notifications and fixed-size surface records.
- A guest-memory-safe GXM runtime for initialization, context and render-target lifetime, scene begin/end, vertex/fragment program binding, vertex stream binding and indexed draw recording.
- User-mode permission checks for every guest range. Guest virtual addresses remain 32-bit values; they are never cast to host pointers.
- Bounded index snapshots and scene command limits to protect the host from malformed guest input.
- An injectable backend contract. A backend must implement resource creation/destruction and submit scene packets; it receives the guest VirtualMemory object to decode guest resources safely.
- Notification writes occur only after the backend accepts a submitted scene. A backend submission failure leaves the scene active and does not signal guest notifications.

## ABI source and implemented subset

The record sizes and selected constants are aligned with the public VitaSDK psp2/gxm.h declarations:

- SceGxmInitializeParams: 0x14 bytes.
- SceGxmContextParams: 0x2C bytes.
- SceGxmRenderTargetParams: 0x14 bytes.
- SceGxmValidRegion and SceGxmNotification: 8 bytes each.
- SceGxmColorSurface: 0x30 bytes.
- SceGxmDepthStencilSurface: 0x14 bytes.
- Primitive values and U16/U32 index-format values use the published GXM enum values.

The standard initialize path currently accepts DEFAULT flags only, requires the parameter buffer to be at least 0x40000 bytes and 0x40000-aligned, and rejects a non-null guest display callback because guest callback scheduling is not implemented. Context buffers must be paired pointer/size values and be user-readable and user-writable. A context host-memory allocation must be at least 2 KiB. Render target dimensions and scene count must be non-zero; the backend decides whether a requested multisample mode is supported.

## Safety and state rules

- All guest addresses are validated with MemoryPrivilege::User.
- Structure pointer alignment and full structure ranges are checked before reading.
- Buffer-range validation walks the emulator's virtual mapping entries and rejects wraparound, unmapped memory and privileged-only mappings.
- Index type is limited to U16 or U32, index data alignment is checked, and indices are copied into host-owned storage before the draw is queued.
- Maximum indices per draw: 1,048,576. Maximum indices in one scene: 4,194,304. Maximum draws per scene: 4,096. Maximum live render targets: 64.
- Context destruction during a scene, render-target destruction while in use, and GXM termination while resources remain are rejected.
- GXM backend calls are serialized by the runtime mutex and the backend interface is non-throwing. A backend must not re-enter the same runtime from one of its callbacks. Scene submission is synchronous in this stage; asynchronous GPU-fence completion is future work. Backend implementations must catch their own platform exceptions and return an Error value.

## What this stage does not implement

This is a GXM command front end, not a finished GPU renderer:

- No OpenGL ES or Vulkan backend is included.
- No GXP program parser, USSE instruction decoder or GXP-to-GLSL/SPIR-V translator is included. The VitaGL base-vertex extension encoded into the low 24 bits of indexType is also rejected; only the exact SDK U16/U32 enum values are accepted.
- Vertex-stream lengths and attribute formats are not inferred yet; only the stream start address is validated. A real backend must parse program metadata and validate complete attribute fetch ranges before touching data.
- Color/depth surface records are range-checked but their embedded GPU formats, tiling, address swizzling and backing allocations are not decoded.
- Textures, texture formats/compression, palettes, uniforms, blending, depth/stencil state, viewport/scissor, visibility buffers, transfer operations, fragment sync-object semantics, deferred contexts and display queue are not implemented. The initial immediate-context path rejects a non-null vertex sync object rather than silently ignoring it.
- GXM calls are not registered as firmware HLE exports yet. Registration waits for a verified firmware NID catalogue and exact ABI signatures; no NIDs or guest addresses are fabricated.
- The current process model still shares one VirtualMemory; process-isolated GPU address spaces and device/queue scheduling are future work.
- No Android JNI surface, presentation integration, APK, retail SELF decryption or end-to-end game boot path is included.

The runtime revalidates context buffers, bound programs, vertex streams, surfaces and sync-object pointers at scene submission, because guest mappings can change after initial binding. The runtime intentionally returns explicit unsupported/validation errors instead of silently treating an unimplemented GPU feature as a successful draw. A passing GXM unit test verifies the host-side validation and command contract only. It does not prove shader execution, framebuffer output, compatibility with any commercial title, or a fix for the black screen.

## Next stages

1. Add firmware-verified SceGxm HLE exports and thread-aware guest API dispatch.
2. Implement GXP program parsing, shader-patcher objects and a minimal shader translator with conformance tests.
3. Implement texture and surface decoders, including format, pitch, tile/swizzle and address validation.
4. Implement a real Vulkan backend, then an OpenGL ES fallback if required by the target device profile.
5. Connect guest display queue/synchronization and Android presentation; run deterministic GXM conformance samples before retail-game testing.
