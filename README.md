# VITA BRU

Android-first PlayStation Vita emulator foundation using a native C++20 core. The repository contains an ARMv7 interpreter subset, software physical/virtual memory, a bounded ELF/SELF loader, SCE module metadata parsing and linking, explicit HLE dispatch, an early kernel runtime, a GXM guest command front end, an OpenGL ES 3 backend, and a Vulkan off-screen renderer with a 0.75x internal render scale. A small verified firmware 3.60 HLE catalog is wired into the boot path. It is not yet a complete or runnable PS Vita emulator: GXP/USSE shader translation, Vita surface/texture decoding, broad firmware/HLE coverage, isolated process MMU, Android EGL/Vulkan/JNI application integration, and APK packaging remain incomplete.

## Stage 1 — ARMv7 CPU interpreter

- ARM architectural state, banked registers, CPSR/SPSR, A32 and initial Thumb interpreter subsets.
- Selected arithmetic, branch, load/store, status-register and exception instructions.
- IRQ/FIQ and basic exception paths.

Stage 1 is an instruction subset, not complete ARMv7-A / Thumb-2. VFP/NEON, CP15, many Cortex-A9 instructions, cycle accuracy, and full exception conformance remain future work.

## Stage 2 — Physical and virtual memory

- Explicit physical RAM/VRAM/scratch/device regions with read/write/execute permissions.
- Virtual address mappings, user/kernel access checks, mapping validation and memory fault reporting.
- Software mapping sizes: 4 KiB, 64 KiB, 1 MiB and 16 MiB.
- Virtual range allocator and CPU-to-VirtualMemory integration.

The public Vita memory reference lists physical VRAM at 0x20000000–0x27FFFFFF and shared DRAM beginning at 0x40200000, but its virtual mapping section is marked missing. The emulator therefore requires configurable memory profiles rather than guessing the entire Vita virtual address space.

## Stage 3 — ELF / SELF loader foundation

- Validated little-endian ARM ELF32 parsing.
- Vita SELF v3 metadata and embedded ELF parsing.
- PT_LOAD mapping into Stage 2 VirtualMemory with ELF read/write/execute permissions.
- BSS zero-fill and CPU entry-point handoff, including Thumb mode.
- Rollback on mapping failures and explicit error codes for unsupported input.

The Stage 3 loader accepted ET_EXEC / ET_SCE_EXEC and uncompressed, unencrypted FSELF. Stage 4 adds selected ET_SCE_RELEXEC relocation and zlib-compressed FSELF support as documented in docs/ELF_SELF_LOADER_STAGE4.md. Retail encrypted SELF decryption, dual-patch long relocations, branch interworking/veneers, imports/NIDs, TLS, dynamic linking and kernel/HLE services remain unsupported.

## Stage 4 — SCE relocations and compressed FSELF

- Parses Vita `PT_SCE_RELA` short (8-byte) and long (12-byte) relocation records for `ET_SCE_RELEXEC`.
- Rebases PT_LOAD segments, resolves `sce_module_info.module_start`, and supports selected ARM/Thumb relocations with bounds and instruction-opcode checks.
- Decompresses unencrypted FSELF zlib/DEFLATE payloads with exact output-size and alignment-padding validation.
- Uses transactional rollback for image mappings and the dedicated physical pool.
- Adds positive relocation and compressed-FSELF fixtures plus malformed-input and rollback tests.

Dual-patch long relocations, branch interworking/veneers, encrypted SELF, imports/NIDs and kernel/HLE services remain unsupported. See docs/ELF_SELF_LOADER_STAGE4.md for the supported relocation codes and exact limitations.

See docs/ELF_SELF_LOADER_STAGE3.md and docs/ELF_SELF_LOADER_STAGE4.md.

## Stage 5 — SCE module metadata and NID link planning

- Parses `sce_module_info`, export tables (`0x20`), legacy imports (`0x34`) and compact imports (`0x24`).
- Preserves original PT_LOAD segment ordinals so the top-two-bit/low-30-bit SCE offsets can be resolved after mapping.
- Builds read-only NID link plans for function stubs and imported variable slots, including weak-import reporting.
- Allows relocatable PRX libraries with `module_start == 0` to load without pretending they are executable processes.

Stage 5 does not yet patch imports or implement firmware/HLE providers. See docs/SCE_MODULE_LINKER_STAGE5.md.

## Stage 6B — Variable imports and explicit HLE dispatch

- Parses SCE variable reference blocks and bounded format-1 / format-2 records.
- Applies the implemented ABS8, ABS32, REL32, TARGET1, TARGET2 and PREL31 data relocations transactionally.
- Adds an explicit, empty-by-default HLE registry and SVC dispatch path with CPU exception return.
- Rejects unsupported relocation codes and unresolved required imports instead of inventing NID addresses.

See docs/VARIABLE_IMPORT_AND_HLE_STAGE6B.md.

## Stage 6C — Kernel runtime foundation

- Adds caller-configured physical/virtual memory block allocation with rollback.
- Tracks process lifecycle records and per-thread ARM CPU contexts.
- Adds cooperative instruction scheduling and non-blocking mutex, semaphore and event-flag state machines.
- Adds a module manager that loads, parses, resolves, links, tracks module dependencies and guards provider unload.
- The legacy module manager still exposes an explicit entry callback for external callers; Stage 8B's boot pipeline invokes module_start through an actual temporary guest ARM CPU context and the registered HLE dispatcher.

See docs/KERNEL_RUNTIME_STAGE6C.md.

## Stage 7A — GXM guest front end and command processor contract

- Adds 32-bit Vita GXM ABI records and fixed-size checks for initialize/context/render-target/surface/notification structures.
- Adds a guest-memory-safe GXM runtime for context and render-target lifecycles, scene state, program/stream binding, and indexed draw command recording.
- Checks guest ranges with User permissions, snapshots bounded U16/U32 index data, and signals guest notifications only after backend submission succeeds.
- Introduces an injectable backend contract; no OpenGL ES/Vulkan backend or GXP/USSE shader translator is claimed in this stage.

See docs/GXM_STAGE7A.md for the implemented API subset, safety rules, tests, and remaining work.

## CPU-B follow-up — A32/T32 extension

The Stage 16 CPU decoder has been extended with A32 and Thumb-2 bitfield insert/extract instructions, signed saturating arithmetic, wide Thumb branches, and a bounded Thumb-2 immediate-offset word/byte/halfword load-store subset. See docs/ARM_CPU_STAGE_B2_BITFIELDS_SATURATION_BRANCH.md for the implementation scope and regression tests. This is a partial decoder expansion; it does not claim complete ARMv7-A/T32 conformance.

## Current limitations

This is still not a complete PS Vita emulator and cannot yet promise commercial game compatibility or prevent all blank screens/crashes.

- CPU: ARMv7/Thumb remains a subset; CPU-C adds bounded A32 VFPv3-D16 scalar operations and CPU-D adds a bounded A32 integer NEON subset. CP15, hardware MMU/TLB behavior, cycle accuracy and many exception semantics remain missing.
- Kernel/runtime: process records still share one VirtualMemory; process address-space isolation, preemption, blocking wait queues, timeouts, priority inheritance and TLS remain missing. Stage 15 adds only six verified firmware 3.60 user-mode HLE entries (thread/process ID and bounded C memory routines); a broad firmware NID database and full syscall coverage remain missing.
- Modules/filesystem: Stage 13 adds bounded ZIP/VPK import for already-readable application folders. Firmware discovery, application file-system services, VPK signature verification, retail PKG installation and package-specific services remain incomplete.
- Graphics: Stage 14 adds OpenGL ES 3 off-screen rendering; Stage 15 adds a Vulkan off-screen renderer with RGBA8/depth targets, explicit SPIR-V program registration, indexed draws, guest vertex/index upload validation, bounded allocations, and an aspect-preserving output-image blit path. Default internal rendering is 0.75x per dimension (56.25% of full-resolution pixels). Vulkan device/queue/command-pool handles are borrowed; Android surface/swapchain lifecycle and final presentation remain caller responsibilities. Neither backend translates Vita GXP/USSE yet: guest programs must first be translated and registered. Vita PBE/ZLS surface backing, texture formats/swizzles/compression, palettes, uniforms/descriptors, broad pipeline state, synchronization and guest display-queue semantics remain incomplete; non-null unsupported guest surface records fail explicitly. No Mali/Helio device benchmark has been performed, and the smoke tests do not prove commercial-game rendering.
- Platform: no Android UI/JNI integration, audio/input backend or APK packaging is present.
- Loader: only documented ELF/SELF profiles and selected relocation codes are supported; encrypted retail SELF, unsupported relocation variants, branch veneers/interworking and TLS remain unsupported. ZIP import does not decrypt or bypass retail package protection.

Passing native tests verifies only the synthetic code paths covered by those tests. It does not establish that a real commercial title boots or renders.

## Build and run native tests

Requirements: CMake 3.22+, a C++20 compiler, zlib development headers/library, and Vulkan development headers/loader for native builds (for example libvulkan-dev on Ubuntu).

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

The native core links zlib through `ZLIB::ZLIB` and Vulkan through `Vulkan::Vulkan`. The Android NDK provides Vulkan headers/system library; configure with the NDK toolchain and an available zlib package/library. APK/JNI and window/swapchain integration are planned for a later stage.

## Repository layout

    .
    ├── CMakeLists.txt
    ├── README.md
    ├── docs/
    │   ├── ARM_CPU_STAGE1.md
    │   ├── VIRTUAL_MEMORY_STAGE2.md
    │   ├── ELF_SELF_LOADER_STAGE3.md
    │   ├── ELF_SELF_LOADER_STAGE4.md
    │   ├── SCE_MODULE_LINKER_STAGE5.md
    │   ├── GXM_GLES3_RENDERER_STAGE14.md
    │   └── GXM_VULKAN_HLE_STAGE15.md
    └── native/
        ├── CMakeLists.txt
        ├── include/vitabru/
        │   ├── armv7/
        │   └── gxm/
        │       ├── abi.hpp
        │       ├── runtime.hpp
        │       └── gles3_backend.hpp
        ├── src/
        │   ├── armv7/
        │   └── gxm/
        │       ├── runtime.cpp
        │       ├── gles3_backend.cpp
        │       └── gles3_backend_android.cpp (Android only)
        └── tests/
            ├── armv7 and kernel subsystem tests
            ├── gxm_runtime_tests.cpp
            ├── gles3_backend_tests.cpp
            └── vulkan_backend_tests.cpp

Extend this project in small testable increments. Do not claim console/game compatibility from subsystem smoke tests alone.


## Stage 6A — Safe function import linking

- Preserves import-library version and flags from SCE metadata.
- Resolves an import only when library NID, exact library name, importable export flag, and minimum library version match. A higher compatible provider version wins; an ambiguous best-version provider is rejected.
- Adds a transactional ARM function-stub patcher. Each supported stub is written as ARMv7 MOVW/MOVT/BX with target-state exchange, after checking the complete stub and executable target.
- Temporarily enables write access only on affected guest mappings, restores their original page permissions, and restores original stub words if a write or permission-restore step fails.
- Extends the ARM interpreter with MOVW/MOVT, which are required by the generated import veneer.

This is not yet a game-ready kernel. Variable imports (which use separate relocation-reference records), TLS, HLE NID implementations, module lifecycle, thread/process services, GXM GPU rendering, audio/input and Android integration remain unsupported. Unresolved strong imports stop linking; unresolved weak function imports are left at their original module stubs. The import patcher never fabricates HLE addresses.

## Stage 8A — Application discovery and metadata validation

- Discovers already-extracted Vita application directories containing sce_sys/param.sfo.
- Parses bounded Vita PARAM.SFO/PSF metadata and validates TITLE, TITLE_ID, CATEGORY, optional APP_VER and BOOT_FILE.
- Uses eboot.bin only when BOOT_FILE is absent; validates canonical paths, rejects traversal/symlink escapes, and checks metadata/executable file limits.
- Does not unpack VPK/PKG archives or infer missing metadata.

See docs/APPLICATION_DISCOVERY_STAGE8A.md.

## Stage 8B — Bounded homebrew game boot pipeline

- Adds a validated boot state machine from application discovery through ELF loading, process bookkeeping, stack allocation, dependency resolution, main-thread creation, optional guest module_start, guest entry execution, exit and checked cleanup.
- Supports a plain ARM ELF32 standalone process image when sce_module_info is absent.
- When SCE module metadata exists, parses imports and resolves them against caller-supplied, already-loaded providers and the verified HLE registry. Missing strong imports stop boot with library/symbol NIDs.
- Runs module initialization and the finite homebrew smoke-test entry using guest ARM CPU instructions, real User memory permissions and registered SVC/HLE dispatch. An instruction budget prevents unbounded test runs.
- Records boot stage, structured error, application identity, module/library/NID context, guest address and rollback status.

See docs/GAME_BOOT_PIPELINE_STAGE8B.md.

The Stage 8B pipeline currently targets a finite homebrew smoke test rather than an indefinite interactive game loop. It supports one active process at a time because all processes still share the existing VirtualMemory; address_space_isolated remains false. System-module bootstrap is not automatic: providers must already be loaded/mapped and supplied by the caller. Module startup arguments/environment, Thumb SVC-to-HLE dispatch, and encrypted retail SELF decryption are not implemented.


## Stage 13 — ZIP/VPK application archive import

- Adds a classic ZIP container reader using the existing zlib dependency; accepts stored and raw DEFLATE entries, including .vpk files that use ZIP containers.
- Validates the end record, central directory, local headers, entry flags, method/size consistency, data descriptors and local-record overlap before extracting.
- Checks CRC-32 after each file, rejects encrypted entries, ZIP64, multi-disk archives, unsupported compression methods, symlinks/special files, duplicate/case-colliding paths and traversal paths.
- Applies compressed archive, entry count, per-file, total expansion, path-length and compression-ratio limits.
- Extracts to a fresh staging directory, requires exactly one sce_sys/param.sfo application candidate, validates it through Stage 8A discovery, then atomically renames it to installation_root/TITLE_ID. Existing installations are never overwritten.
- Adds GameBootPipeline::boot_archive, which imports the archive and passes the installed application directory into the existing boot pipeline.

This is an archive intake/install step, not a commercial-game compatibility milestone. It supports only classic ZIP (not ZIP64), stored and DEFLATE entries, and already-readable extracted application content. It does not install retail PKG packages, verify package signatures, decrypt retail SELF content, bootstrap firmware, implement missing NIDs/HLE, provide a full Vita filesystem, render GXM, or run an indefinite interactive game loop. The current boot runner remains a bounded homebrew test path; successful archive import must not be interpreted as a commercial title being playable. See docs/VITA_ARCHIVE_IMPORT_STAGE13.md.


## Stage 14 — GLES 3 scaled GXM renderer foundation

- Adds an Android GLES 3 dispatch adapter and a platform-neutral native backend, cross-compiled in CI for Android arm64-v8a. The EGL owner must create and make the GLES context current before backend initialization; the backend enforces single-thread GL ownership.
- Allocates per-GXM-render-target RGBA8 color textures, DEPTH24_STENCIL8 renderbuffers and framebuffer objects at the configured internal scale.
- Defaults to 0.75x width and 0.75x height. For a 960x544 guest target this is 720x408 (56.25% of full-resolution pixel count) before linear upscale.
- Enforces GLES maximum texture size and a default aggregate budget of 1,048,576 internal pixels across all active targets (about 8 MiB for RGBA8 + DEPTH24_STENCIL8 attachments); vertex uploads are capped at 8 MiB per draw by default.
- Registers explicitly translated GLES shader pairs and bounded vertex-attribute layouts, snapshots required guest vertex data with User memory checks, uploads U32 indices and draws a supported primitive subset.
- Presents the internal color texture to a caller-selected framebuffer using linear filtering and aspect-ratio-preserving viewport fit.
- Rejects missing translated shader pairs, unsupported guest surface/depth/sync records, unsupported multisample modes and unimplemented flags instead of reporting a false successful draw.

See docs/GXM_GLES3_RENDERER_STAGE14.md. This is a renderer backend foundation, not an end-to-end Vita GPU implementation. GXP/USSE parsing and translation, PBE/ZLS surface interpretation, texture decoding, guest uniforms/samplers, full GXM state, synchronization/display queue, EGL/JNI activity integration and actual Android hardware testing remain necessary. A passing mock-dispatch test does not demonstrate that a commercial title renders.


## Stage 15 — Vulkan renderer and verified firmware HLE

- Adds a Vulkan off-screen GXM backend alongside GLES3, with 0.75x render targets, depth/color attachments, explicitly registered translated SPIR-V programs, bounded guest stream uploads, a supported primitive/pipeline subset and caller-recorded output blit.
- Adds a native Vulkan driver smoke test when a physical device/graphics queue is available, plus Android arm64-v8a Vulkan link/compile coverage.
- Expands the firmware 3.60 HLE catalog with thread/process ID and bounded memcpy/memmove/memset/memcmp implementations, and installs/reuses those exact catalog entries in the boot pipeline.
- Unknown firmware versions, unknown NIDs, unsupported scene surfaces, synchronization objects and unimplemented GPU semantics are rejected rather than mapped to generic success.

See docs/GXM_VULKAN_HLE_STAGE15.md for audited scope, NIDs, ABI details, resource limits, test coverage and remaining blockers. This stage does not yet translate GXP/USSE programs or render commercial Vita titles.
