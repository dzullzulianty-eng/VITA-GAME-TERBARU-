# VITA BRU

Android-first PlayStation Vita emulator project. The repository starts with a native C++20 CPU foundation; it is not yet a runnable PS Vita emulator and does not currently include an Android APK, Vita executable loader, kernel/HLE, PowerVR renderer, audio backend, or game installer.

## Stage 1 — ARMv7 CPU interpreter foundation

This stage adds a portable ARM-state / Thumb interpreter core intended to become the CPU execution component used by later memory, loader, kernel, and GPU stages.

### Included

- ARM architectural state: r0-r15 view, CPSR, exception-mode SPSRs, and banked FIQ / IRQ / SVC / Abort / Undefined / User-System registers.
- ARM condition evaluation and arithmetic flag helpers (N, Z, C, V).
- A32 instruction decode and execution for the implemented data-processing, multiply/accumulate, branch, BX/BLX-register, selected MRS/MSR, SVC, single-transfer, halfword/signed-transfer, and block-transfer families.
- Initial Thumb-1 instruction set coverage for common arithmetic, ALU, memory, stack, branch, SVC, and IT/hint instructions, plus Thumb BL/BLX long-branch pairs.
- Guest memory abstraction with little-endian accesses, executable/read/write permissions, mapping checks, and explicit memory faults.
- Instruction-boundary IRQ/FIQ delivery, Undefined/SVC/Prefetch Abort/Data Abort exception entry, and SPSR-backed exception return support in data-processing/LDM forms.
- CMake build and a standalone native unit-test executable.

### Deliberate limitations

This is an **initial interpreter subset**, not a complete ARMv7-A / Thumb-2 implementation. Unsupported or reserved encodings enter the Undefined Instruction exception. In particular, many Cortex-A9 instructions remain unimplemented, including VFP/NEON, coprocessor operations, exclusive accesses, cache/TLB maintenance, much of Thumb-2, and long multiply variants. Timing is instruction-count based and is not cycle-accurate. The guest address space is a simple region map, not yet the PS Vita process memory map.

The CPU core is also not yet sufficient to boot a commercial Vita game. Later stages must supply the accurate Vita virtual memory layout, SELF/ELF loading and relocation, kernel/HLE services, threading, GPU command processing, shader translation, and audio/input services.

## Build and run tests (desktop host)

Requirements: CMake 3.22+ and a C++20 compiler.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build --output-on-failure
```

To build only the library (for an Android NDK integration in a later stage):

```sh
cmake -S . -B build-android -D VITABRU_BUILD_TESTS=OFF \
  -D CMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -D ANDROID_ABI=arm64-v8a -D ANDROID_PLATFORM=android-26
cmake --build build-android --config Release
```

The Android command builds a native static library only. It does not create an APK because the Android application shell and JNI bridge are scheduled for a later integration step.

## Repository layout

```text
.
├── CMakeLists.txt
├── README.md
├── docs/
│   └── ARM_CPU_STAGE1.md
└── native/
    ├── CMakeLists.txt
    ├── include/vitabru/armv7/
    │   ├── cpu.hpp
    │   ├── memory.hpp
    │   └── types.hpp
    ├── src/armv7/
    │   ├── arm.cpp
    │   ├── cpu.cpp
    │   ├── memory.cpp
    │   └── thumb.cpp
    └── tests/
        └── armv7_cpu_tests.cpp
```

## Development rule

Extend this implementation in small, testable changes. Do not claim game compatibility based only on CPU unit tests; add instruction conformance tests and subsystem integration tests as the loader, kernel, and renderer arrive.
