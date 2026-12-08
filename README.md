# VITA BRU

Android-first PlayStation Vita emulator project using a native C++20 core. The repository currently contains an ARMv7 interpreter subset, physical/virtual memory primitives, and an initial ELF/SELF executable loader foundation. It is not yet a runnable PS Vita emulator and does not include an Android APK, full Vita kernel/HLE, PowerVR renderer, audio backend, or game installer.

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

## Current limitations

No full ARMv7/NEON implementation, CP15/MMU/TLB, Vita firmware process map, NID import patching, kernel/HLE services, thread scheduler, SGX543 command processor, shader translation, Vulkan backend, audio/input service, firmware manager, VPK/PKG installer, Android UI/JNI or APK assembly is present yet. Only the documented subset of static SCE relocations is applied; dual-patch long relocations, branch interworking and veneers remain unsupported. Passing native unit tests does not imply game compatibility.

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
        │   ├── memory.hpp
        │   ├── types.hpp
        │   └── virtual_memory.hpp
        ├── src/armv7/
        │   ├── arm.cpp
        │   ├── cpu.cpp
        │   ├── elf_loader.cpp
        │   ├── module_linker.cpp
        │   ├── memory.cpp
        │   ├── thumb.cpp
        │   └── virtual_memory.cpp
        └── tests/
            ├── armv7_cpu_tests.cpp
            ├── elf_loader_tests.cpp
            ├── module_linker_tests.cpp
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
