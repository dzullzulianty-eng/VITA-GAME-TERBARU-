# VITA BRU

Android-first PlayStation Vita emulator foundation using a native C++20 core. The repository currently contains an ARMv7 interpreter subset, software physical/virtual memory, a bounded ELF/SELF loader, SCE module metadata parsing, import linking, an explicit HLE dispatch registry, and an early kernel runtime. It is not yet a complete or runnable PS Vita emulator: there is no GXM renderer, full firmware/HLE implementation, isolated process MMU, Android application, or APK.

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
- Delegates module_start/module_stop execution to an explicit guest-entry callback.

See docs/KERNEL_RUNTIME_STAGE6C.md.

## Current limitations

This is still not a complete PS Vita emulator and cannot yet promise commercial game compatibility or prevent all blank screens/crashes.

- CPU: ARMv7/Thumb remains a subset; VFP/NEON, CP15, real MMU/TLB behavior, cycle accuracy and many exception semantics are missing.
- Kernel/runtime: process records share one VirtualMemory; process address-space isolation, preemption, blocking wait queues, timeouts, priority inheritance, TLS, full syscall/HLE coverage and verified firmware NID databases remain missing.
- Modules/filesystem: module entry execution is delegated to a callback; firmware discovery, application boot context, file-system services, VPK/PKG installation and package metadata are incomplete.
- Graphics: no Vita GXM command processor, shader translator, render-target/framebuffer path, texture decoding or Android Vulkan/OpenGL ES backend exists. Stage 6B/6C therefore do not fix GPU black screens.
- Platform: no Android UI/JNI integration, audio/input backend or APK packaging is present.
- Loader: only documented ELF/SELF profiles and selected relocation codes are supported; encrypted retail SELF, unsupported relocation variants, branch veneers/interworking and TLS remain unsupported.

Passing native tests verifies only the synthetic code paths covered by those tests. It does not establish that a real commercial title boots or renders.

## Build and run native tests

Requirements: CMake 3.22+, a C++20 compiler and zlib development headers/library.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

The native core links zlib through `ZLIB::ZLIB`. An Android NDK can build the native static library once its toolchain file and an available zlib package/library are supplied. APK/JNI integration is planned for a later stage.

## Repository layout

    .
    ├── CMakeLists.txt
    ├── README.md
    ├── docs/
    │   ├── ARM_CPU_STAGE1.md
    │   ├── VIRTUAL_MEMORY_STAGE2.md
    │   ├── ELF_SELF_LOADER_STAGE3.md
    │   ├── ELF_SELF_LOADER_STAGE4.md
    │   └── SCE_MODULE_LINKER_STAGE5.md
    └── native/
        ├── CMakeLists.txt
        ├── include/vitabru/armv7/
        │   ├── cpu.hpp
        │   ├── elf_loader.hpp
        │   ├── module_linker.hpp
        │   ├── import_patcher.hpp
        │   ├── hle_registry.hpp
        │   └── kernel_runtime.hpp
        │   ├── memory.hpp
        │   ├── types.hpp
        │   └── virtual_memory.hpp
        ├── src/armv7/
        │   ├── arm.cpp
        │   ├── cpu.cpp
        │   ├── elf_loader.cpp
        │   ├── module_linker.cpp
        │   ├── import_patcher.cpp
        │   ├── hle_registry.cpp
        │   └── kernel_runtime.cpp
        │   ├── memory.cpp
        │   ├── thumb.cpp
        │   └── virtual_memory.cpp
        └── tests/
            ├── armv7_cpu_tests.cpp
            ├── elf_loader_tests.cpp
            ├── module_linker_tests.cpp
            ├── import_patcher_tests.cpp
            └── kernel_runtime_tests.cpp
            ├── memory_cpu_integration_tests.cpp
            └── virtual_memory_tests.cpp

Extend this project in small testable increments. Do not claim console/game compatibility from subsystem smoke tests alone.


## Stage 6A — Safe function import linking

- Preserves import-library version and flags from SCE metadata.
- Resolves an import only when library NID, exact library name, importable export flag, and minimum library version match. A higher compatible provider version wins; an ambiguous best-version provider is rejected.
- Adds a transactional ARM function-stub patcher. Each supported stub is written as ARMv7 MOVW/MOVT/BX with target-state exchange, after checking the complete stub and executable target.
- Temporarily enables write access only on affected guest mappings, restores their original page permissions, and restores original stub words if a write or permission-restore step fails.
- Extends the ARM interpreter with MOVW/MOVT, which are required by the generated import veneer.

This is not yet a game-ready kernel. Variable imports (which use separate relocation-reference records), TLS, HLE NID implementations, module lifecycle, thread/process services, GXM GPU rendering, audio/input and Android integration remain unsupported. Unresolved strong imports stop linking; unresolved weak function imports are left at their original module stubs. The import patcher never fabricates HLE addresses.


## Stage 6D — verified system-module provider and ARM HLE context

Stage 6D reuses the existing `SceModuleLinker::parse` export-table parser. It does not synthesize firmware addresses: the provider compares firmware-scoped metadata against the export records in the actual parsed `SceModuleImage`, and only registers a handler when module identity, library identity/version, symbol NID, and user-executable export address all match.

The initial verified catalogue is deliberately narrow: **one firmware profile (3.60) and one function**. Metadata is sourced from `vitasdk/vita-headers/db/360/SceLibKernel.yml`:

- Module `SceLibKernel`, module NID `0xF9C9C52F`.
- Library `SceLibKernel`, library NID `0xCAE9ACE6`.
- `sceKernelGetThreadId`, function NID `0x0FB972F9`.
- The documented API takes no arguments and returns the calling thread ID.

The HLE boundary now receives `HleCallContext` with CPU state, guest memory, process ID, and thread ID. Its core-word accessor reads arguments 0–3 from r0–r3 and subsequent words from the **banked User SP** (not the Supervisor SP after SVC). Integer results use r0; explicit 64-bit results can be returned in r0/r1. Existing four-register handlers remain supported through a compatibility registration function.

Unknown firmware profiles, mismatched modules, missing exports, duplicate exports, non-executable export addresses, and duplicate HLE registrations fail closed. A missing catalog entry is not registered. Retail firmware data is not bundled; callers must parse the module loaded from their own firmware and pass that image to the provider.

### Verification and limits

The native provider tests use synthetic module metadata and mapped guest memory. They test export matching, firmware/module rejection, missing-symbol rejection, User-SP argument access, thread context propagation, and 64-bit return registers. They do **not** prove that a physical Vita firmware image has been loaded or that a retail game boots.

The loaded module image can be queried through `SceModuleManager::loaded_image(module_id)` while the module remains loaded, then passed to `SceSystemModuleProvider::install_verified_handlers`. Registered verified handlers take precedence over a resolved guest function target when the import patcher prepares that function stub, so the HLE route is actually used for matching imports.\n\nThe bridge is still a core-word adapter, not complete AAPCS32/VFP marshalling: floating-point/VFP arguments, aggregates, variadic calls, full 64-bit argument alignment, callbacks, and exception/unwind semantics remain unsupported. The catalogue is not a complete Vita NID database or a complete SceLibKernel HLE implementation.

References:
- https://github.com/vitasdk/vita-headers/blob/master/db/360/SceLibKernel.yml
- https://docs.vitasdk.org/group__SceThreadMgrUser.html
- https://wiki.henkaku.xyz/images/a/a2/Vita_SDK_specifications.pdf

### Next stages

Stage 6E must provide process-owned address spaces backed by shared physical RAM, then thread blocking/wait queues with timeout and wakeup semantics. GXM work follows that foundation: command submission, render targets/framebuffers, synchronization, shader translation, and GPU backend integration. No GXM renderer is included in Stage 6D.
