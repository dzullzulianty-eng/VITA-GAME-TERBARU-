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

Current Stage 3 supports plain ELF32 ET_EXEC / ET_SCE_EXEC and unencrypted, uncompressed Vita FSELF segments. Retail encrypted SELF decryption, compressed SELF payloads, ET_SCE_RELEXEC relocations, imports/NIDs, TLS and dynamic modules are not implemented. These are necessary parts of broader Vita homebrew/commercial compatibility and are not implied by the current loader.

Note: the official Vita CMake toolchain enables FSELF compression by default unless `UNCOMPRESSED` is selected, so a standard build may be rejected by this initial loader. The accepted input profile and next required work are documented in docs/ELF_SELF_LOADER_STAGE3.md.

See docs/ELF_SELF_LOADER_STAGE3.md.

## Stage 4 — A32 and Thumb-2 interpreter extension

The CPU core now has additional decoders for CLZ, 64-bit long multiply/accumulate, SWP/SWPB, saturating Q arithmetic, REV/REV16/REVSH/RBIT, Thumb-2 32-bit branch forms, MOVW/MOVT, ADDW/SUBW, selected shifted-register ALU operations and immediate-offset load/store forms. A dedicated CTest target and GitHub Actions workflow exercise these additions.

This remains a partial ARMv7-A implementation. The full A32/T32 instruction space, VFPv3, NEON, CP15/MMU/TLB, exclusive-monitor behavior across multiple cores, timing, and exhaustive architectural conformance are not implemented. The native workflow runs both CTest and ASan/UBSan configurations. See docs/ARMV7_A32_THUMB2_STAGE4.md for the exact scope and validation commands.

## Current limitations

No full ARMv7/NEON implementation, CP15/MMU/TLB, Vita firmware process map, relocations, NID resolver, kernel/HLE, thread scheduler, SGX543 command processor, shader translation, Vulkan backend, audio/input service, firmware manager, VPK/PKG installer, Android UI/JNI or APK assembly is present yet. Passing native unit tests does not imply game compatibility.

## Build and run native tests

Requirements: CMake 3.22+ and a C++20 compiler.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

An Android NDK can build the native static library once its toolchain file is supplied. APK/JNI integration is planned for a later stage.

## Repository layout

    .
    ├── .github/
    │   └── workflows/
    │       └── native-armv7-tests.yml
    ├── CMakeLists.txt
    ├── README.md
    ├── docs/
    │   ├── ARM_CPU_STAGE1.md
    │   ├── VIRTUAL_MEMORY_STAGE2.md
    │   ├── ELF_SELF_LOADER_STAGE3.md
    │   └── ARMV7_A32_THUMB2_STAGE4.md
    └── native/
        ├── CMakeLists.txt
        ├── include/vitabru/armv7/
        │   ├── cpu.hpp
        │   ├── elf_loader.hpp
        │   ├── memory.hpp
        │   ├── types.hpp
        │   └── virtual_memory.hpp
        ├── src/armv7/
        │   ├── arm.cpp
        │   ├── armv7_extended.cpp
        │   ├── cpu.cpp
        │   ├── elf_loader.cpp
        │   ├── memory.cpp
        │   ├── thumb.cpp
        │   ├── thumb2.cpp
        │   └── virtual_memory.cpp
        └── tests/
            ├── armv7_cpu_tests.cpp
            ├── armv7_extended_tests.cpp
            ├── elf_loader_tests.cpp
            ├── memory_cpu_integration_tests.cpp
            └── virtual_memory_tests.cpp

Extend this project in small testable increments. Do not claim console/game compatibility from subsystem smoke tests alone.
