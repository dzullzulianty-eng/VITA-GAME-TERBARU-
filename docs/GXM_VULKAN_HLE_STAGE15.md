# Stage 15 — Vulkan GXM renderer and verified HLE expansion

## Scope and audit result

The Stage 14 branch contained an OpenGL ES 3 backend but no Vulkan source, Vulkan dependency, Android Vulkan linkage, or Vulkan renderer tests. Stage 15 therefore introduces a separate Vulkan backend next to GLES3. The GLES3 implementation and its public backend contract remain intact.

The HLE audit found that the previous firmware 3.60 catalog contained only sceKernelGetThreadId, that game boot did not install the catalog automatically, and that kernel synchronization objects were immediate state machines without blocking wait queues/timeouts. This stage adds a small set of independently verified user-mode library calls; it does not claim full firmware HLE coverage.

## Vulkan backend

### Borrowed device ownership

VulkanBackend borrows a VkPhysicalDevice, VkDevice, graphics VkQueue, queue-family index, and VkCommandPool created by the Android/application layer. The caller owns instance/device creation, Android surface and swapchain, acquire/present synchronization, and final presentation. The backend does not secretly create a second device or own the window lifecycle.

All backend operations are restricted to the thread that called initialize. The queue and command pool must belong to the same graphics queue family. Scene submission is synchronous and waits for its fence before releasing temporary guest-upload buffers, matching the current GXM backend contract.

### Render path implemented

- Creates an off-screen RGBA8 color image and a supported depth image, image views, a render pass, and one framebuffer per GXM render target.
- Applies the existing 0.75x default internal scale. A 960×544 guest target becomes 720×408. Dimension and aggregate pixel limits are applied before Vulkan allocation.
- Enforces an aggregate default target budget of 1,048,576 pixels, at most 64 targets, and an 8 MiB per-scene guest vertex/index upload cap.
- Accepts explicitly registered translated vertex/fragment SPIR-V modules, builds Vulkan shader modules, pipeline layouts and graphics pipelines, and binds guest vertex streams plus 32-bit index buffers.
- Supports triangle lists, line lists, point lists, triangle strips, triangle fans and an explicit triangle-edge expansion path.
- Applies the implemented depth, blend, cull and front-face pipeline subset.
- Records an aspect-preserving linear blit to a caller-owned output image, with black letterbox/pillarbox bars. The caller must ensure the output image has transfer-destination usage and a compatible blit format, record the command while the image is acquired, submit with correct synchronization, then present it.

This is a real off-screen Vulkan draw/clear backend, but not yet a complete Vita GXM implementation. Raw guest GXP/USSE binaries are not accepted as SPIR-V. The current backend intentionally rejects non-zero GXM scene flags, unsupported target flags/MSAA, guest color/depth surface records, vertex/fragment sync objects, and draws whose guest shader pair has not been translated and registered.

### Graphics work still required for games

1. GXP container parsing, USSE instruction decoding/disassembly and a tested translation pipeline for Vita vertex and fragment programs.
2. Vita PBE and ZLS surface descriptor decoding, guest backing-store formats, tiled/swizzled layouts and render-target semantics.
3. Vita texture format/pitch/swizzle/mipmap/palette/compression decoding and sampler conversion.
4. Guest uniform/constants, shader parameter blocks, descriptors and supported resource binding.
5. GXM sync-object and display-queue semantics, notification ordering and asynchronous frame pacing.
6. Android Vulkan instance/device/surface/swapchain lifecycle, image acquisition, JNI/UI integration and an APK.

No Android phone/Helio benchmark has been performed by the CI build. The native Vulkan test uses an installed Vulkan driver where available and may skip the physical-device smoke test when no driver is available. The sanitizer job skips only that external loader/driver enumeration step because the Mesa/Vulkan loader retains a small process-global allocation; the backend is still exercised by the regular native Vulkan smoke test. Neither compile success nor an off-screen clear test proves commercial-game compatibility.

## Verified HLE catalog expansion

SceSystemModuleProvider::install_verified_catalog installs the explicitly listed firmware 3.60 handlers. GameBootConfig::firmware_version defaults to 3.60 and the boot pipeline installs/reuses the catalog during the LoadingSystemModules stage, before NID import patching. Unknown firmware versions fail with a clear HLE-install diagnostic rather than silently selecting 3.60 behavior.

| Library | Symbol | Function NID | Implemented AAPCS32 behavior |
|---|---|---:|---|
| SceLibKernel | sceKernelGetThreadId | 0x0FB972F9 | no arguments; returns current thread UID in r0 |
| SceLibKernel | sceClibMemcpy | 0x14E9DBD7 | r0=dst, r1=src, r2=size; returns dst |
| SceLibKernel | sceClibMemmove | 0x736753C8 | same arguments; overlap-safe copy; returns dst |
| SceLibKernel | sceClibMemset | 0x632980D7 | r0=dst, r1=value, r2=size; returns dst |
| SceLibKernel | sceClibMemcmp | 0x9CC2BFDF | r0=lhs, r1=rhs, r2=size; returns -1/0/1 |
| SceThreadmgr | sceKernelGetProcessId | 0x9DCB4B7A | no arguments; returns current process UID in r0 |

Module/library identity and NID records are sourced from the matching firmware 3.60 data in the VitaSDK header database:
- https://github.com/vitasdk/vita-headers/blob/master/db/360/SceLibKernel.yml
- https://github.com/vitasdk/vita-headers/blob/master/db/360/SceKernelThreadMgr.yml

The copy/set/compare handlers validate the entire guest User-accessible range before touching memory, reject 32-bit address wrap, use bounded 4 KiB scratch storage, reject any one memory operation larger than 64 MiB, and do not allocate a buffer proportional to guest request size. Zero-length operations perform no memory access. The repeat-install path reuses an existing matching library/version/NID registration rather than generating duplicate SVC tokens.

The older loaded-module export-validation path remains available. It still verifies module identity, importable library flags, compatible versions, actual export tables and User memory permissions before registering module-specific exports. It now uses the same symbol-specific audited handler instead of returning the thread ID for every function.

## HLE still incomplete

This is not a complete Vita firmware implementation. The HLE catalog remains intentionally small and only covers firmware 3.60 entries explicitly listed above. Missing areas include process-specific address spaces and MMU isolation, a full syscall/NID database, module lifecycle bootstrap from installed firmware, thread scheduling semantics, blocking mutex/semaphore/event-flag wait queues and timeouts, TLS, callbacks, file system, network, controller, display, audio, GPU services, and other system-module services. No unknown NID is fabricated or silently mapped to a generic success handler.

## Validation

The CI workflow is extended to:
- install native Vulkan headers/loader and Mesa's software Vulkan driver for native builds/tests;
- build and run the existing CTest suite, including the Vulkan scale and off-screen render-pass smoke test;
- run AddressSanitizer/UndefinedBehaviorSanitizer tests;
- cross-compile the combined GLES3 and Vulkan native library for Android arm64-v8a with NDK 27.

A successful Android NDK build only confirms compilation/linking for ARM64. It is not a runtime test on Mali/Helio, does not measure frame rate, and does not establish that a Vita title renders.
