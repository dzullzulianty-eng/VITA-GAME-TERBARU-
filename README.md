# VITA BRU

Android-first PlayStation Vita emulator project using a native C++20 core. The repository currently contains an ARMv7 interpreter subset and a physical/virtual memory foundation. It is not yet a runnable PS Vita emulator and does not include an Android APK, SELF/ELF loader, kernel/HLE, PowerVR renderer, audio backend, or game installer.

## Stage 1 — ARMv7 CPU interpreter

- ARM architectural state, register banks, CPSR/SPSR, A32 and initial Thumb interpreter subsets.
- Selected arithmetic, branch, load/store, status-register and exception instructions.
- IRQ/FIQ and basic exception paths.
- CMake native library and CPU unit tests.

Stage 1 is an instruction subset, not complete ARMv7-A / Thumb-2. VFP/NEON, CP15, many Cortex-A9 instructions, cycle accuracy, and full exception conformance remain future work.

## Stage 2 — Physical and virtual memory

- PhysicalMemory stores explicitly configured RAM/VRAM/scratch/device regions with physical read/write/execute permissions.
- VirtualMemory maps virtual address ranges to physically backed regions and checks alignment, overlap, overflow and permissions.
- User and privileged CPU access are distinguished; Armv7Cpu now passes its current privilege to instruction fetches, loads and stores.
- Software mapping sizes: 4 KiB, 64 KiB, 1 MiB and 16 MiB.
- VirtualAddressAllocator reserves virtual ranges for later loader/kernel integration.
- Separate native tests cover mapping, permission, cross-page, allocator and CPU integration behavior.

The Vita Developer wiki documents the physical VRAM interval 0x20000000–0x27FFFFFF and the shared-DRAM start 0x40200000. Its virtual mapping section is marked missing, so this project does not pretend to know the full retail/devkit virtual address layout or automatically reserve a guessed RAM capacity. See docs/VIRTUAL_MEMORY_STAGE2.md.

## Current limitations

The CPU is not a complete ARMv7 implementation and the memory layer is not yet a CP15/MMU implementation. No SELF/ELF loading, relocations, Vita kernel/HLE, thread scheduler, SGX543 command processor, shader translation, Vulkan backend, audio/input service, firmware manager, or Android UI/APK is present yet. Passing native unit tests does not imply game compatibility.

## Build and run native tests

Requirements: CMake 3.22+ and a C++20 compiler.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

The Android NDK can build the native static library once an NDK toolchain file is supplied; the Android application/JNI integration and APK assembly are planned for later stages.

## Repository layout

    .
    ├── CMakeLists.txt
    ├── README.md
    ├── docs/
    │   ├── ARM_CPU_STAGE1.md
    │   └── VIRTUAL_MEMORY_STAGE2.md
    └── native/
        ├── CMakeLists.txt
        ├── include/vitabru/armv7/
        │   ├── cpu.hpp
        │   ├── memory.hpp
        │   ├── types.hpp
        │   └── virtual_memory.hpp
        ├── src/armv7/
        │   ├── arm.cpp
        │   ├── cpu.cpp
        │   ├── memory.cpp
        │   ├── thumb.cpp
        │   └── virtual_memory.cpp
        └── tests/
            ├── armv7_cpu_tests.cpp
            ├── memory_cpu_integration_tests.cpp
            └── virtual_memory_tests.cpp

Continue in small, testable increments. Do not claim console/game compatibility from subsystem smoke tests alone.
