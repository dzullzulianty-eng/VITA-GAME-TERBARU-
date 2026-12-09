# VITA BRU — ARMv7-A A32 and Thumb-2 CPU extension pass

This change expands the existing interpreter without replacing its architectural state, memory interface, or exception model.

## Added A32 instructions

- CLZ
- UMULL, UMLAL, SMULL, SMLAL
- SWP and SWPB
- QADD, QDADD, QSUB and QDSUB with signed saturation and sticky CPSR.Q
- REV, REV16, REVSH and RBIT

## Added Thumb-2 instruction families

- Correct 32-bit Thumb instruction width detection for E800–FFFF prefix space.
- BL, BLX immediate, B.W and conditional B.W branches.
- MOVW and MOVT.
- ADDW and SUBW, including PC-relative ADDW.
- Immediate-offset LDR/STR, LDRB/STRB, LDRH/STRH, LDRSB and LDRSH.
- Shifted-register AND, BIC, ORR, ORN, EOR, ADD, ADC, SBC, SUB and RSB.

Unsupported 32-bit encodings enter the Undefined Instruction path after consuming both halfwords. Unsupported instructions are not silently treated as NOPs.

## Still outside this pass

This is not full ARMv7-A/T32 conformance. Still required are the full Thumb-2 instruction matrix, additional media/DSP and exclusive-access operations, VFPv3, NEON, CP15/MMU/TLB, precise architectural corner cases and timing. The interpreter remains single-core and SWP execution is serialized only by the current single-core execution model; it is not evidence of SMP atomicity.

## Validation

native/tests/armv7_extended_tests.cpp adds executable tests for A32 CLZ, long multiply/accumulate, swap, saturating arithmetic, Thumb-2 wide instruction decoding, immediate moves/arithmetic, memory transfers, and wide-instruction fault length.

Run:

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

A GitHub Actions workflow builds and runs all native tests for this branch. Passing these tests is a subsystem milestone; it does not establish that Vita game binaries can boot before kernel/HLE, loader, GXM and Android runtime layers are implemented.
