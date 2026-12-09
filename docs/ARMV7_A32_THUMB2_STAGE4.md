# VITA BRU — ARMv7-A A32 and Thumb-2 CPU extension pass

This change extends the existing C++20 interpreter while preserving its CPU state, guest-memory abstraction, and exception entry path. It is a bounded instruction-family milestone, not a complete ARMv7-A/T32 implementation.

## Added A32 instructions

- CLZ.
- UMULL, UMLAL, SMULL and SMLAL.
- SWP and SWPB.
- QADD, QSUB, QDADD and QDSUB with signed saturation and sticky CPSR.Q behavior.
- REV, REV16, REVSH and RBIT.

For the saturating arithmetic family, the opcode field is decoded as QADD (00), QSUB (01), QDADD (10), and QDSUB (11). QDADD/QDSUB saturate the doubled operand before the final add/subtract stage; either saturation stage sets CPSR.Q, which remains sticky.

## Added Thumb-2 instruction families

- 32-bit Thumb instruction framing for the E800–FFFF prefix space.
- BL, BLX immediate, B.W and conditional B.W branches.
- MOVW and MOVT.
- ADDW and SUBW, including PC-relative ADDW.
- Selected immediate-offset LDR/STR, LDRB/STRB, LDRH/STRH, LDRSB and LDRSH forms.
- Selected shifted-register AND, BIC, ORR, ORN, EOR, ADD, ADC, SBC, SUB and RSB forms.

Unsupported 32-bit encodings enter the Undefined Instruction path after both halfwords are consumed. They are not silently treated as NOPs.

## Validation coverage

`native/tests/armv7_extended_tests.cpp` adds executable tests for:

- A32 CLZ, unsigned/signed long multiply, and swap operations.
- QADD/QSUB/QDADD/QDSUB results, both saturation stages, and sticky CPSR.Q.
- REV/REV16/REVSH/RBIT byte and bit ordering.
- Thumb-2 MOVW/MOVT/ADDW, register ALU, word/byte/halfword transfers and signed extension.
- B.W, conditional branch taken/not-taken, BL, BLX state exchange, and 32-bit undefined-instruction length.

The GitHub Actions workflow executes the native CTest suite and a separate AddressSanitizer/UndefinedBehaviorSanitizer build. The checkout action is pinned to a full commit SHA to satisfy repositories that disallow mutable action tags.

## Still outside this pass

This is not full ARMv7-A/T32 conformance. Still required are the full A32/Thumb-2 instruction matrix, media/DSP and exclusive-access operations, VFPv3, NEON, CP15/MMU/TLB, precise architectural corner cases, memory ordering, and timing. The interpreter remains single-core. SWP is serialized only by the current single-core execution model and is not evidence of SMP atomicity or a complete ARM exclusive monitor.

## Build and run native tests

Requirements: CMake 3.22+ and a C++20 compiler.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DVITABRU_BUILD_TESTS=ON
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

The workflow also runs sanitizer-instrumented native tests. Passing unit tests validates only the covered CPU/memory behaviors; it does not establish that Vita binaries or commercial games boot. Kernel/HLE, loader, GXM/GXP/USSE, audio/input, firmware services, and Android runtime integration remain separate requirements.
