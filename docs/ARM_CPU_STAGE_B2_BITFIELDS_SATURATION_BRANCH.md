# CPU-B follow-up — A32/T32 bitfields, saturation and wide branches

Based on the Stage 16 CPU runtime, this follow-up extends the existing decoder without replacing CPU state, VFP/NEON support, kernel thread ownership, or the memory contract.

## Added A32
- BFI and BFC with lsb/msb validation and source-field insertion.
- UBFX and SBFX with width/range validation and correct zero/sign extension.
- QADD, QSUB, QDADD and QDSUB with signed saturation and sticky CPSR.Q. QDADD/QDSUB saturate the doubled Rn operand before the final add/subtract and set Q if either operation saturates.

## Added Thumb-2
- B.W and B<cond>.W, including signed displacement reconstruction, condition evaluation and aligned Thumb target handling.
- BFI/BFC and UBFX/SBFX.
- QADD/QSUB/QDADD/QDSUB.
- Immediate-offset LDR/STR word, byte and halfword forms, LDRSB/LDRSH, plus word LDR literal using the aligned Thumb PC base.

## Tests
The CPU regression test target now checks:
- A32 bitfield destination preservation, clear, zero extension, sign extension and invalid width rejection.
- A32 saturating addition/subtraction and sticky Q flag behavior.
- Thumb-2 B.W target, conditional branch taken/not-taken, bitfield operations, Q arithmetic and immediate-offset memory transfers (including signed loads and PC-relative literal load).
- Existing CPU-A/B/C/D test cases remain registered in the same vitabru_armv7_tests executable.

The instruction encodings were cross-checked with an ARMv7 assembler and architectural operation definitions. Native, sanitizer and Android CI jobs must still pass before this change is considered validated.

## Remaining ARMv7-A/T32 gaps
This is not complete architectural conformance. Remaining major work includes T32 general modified-immediate data-processing, T32 register-offset/pre-indexed/post-indexed load/store and multiple-transfer families (only the unsigned immediate-offset subset is included here), T32 table branches, A32/T32 exclusive accesses and local/global exclusive monitors, DMB/DSB/ISB semantics, additional A32 DSP/parallel arithmetic, CP15/MMU/TLB access and exception fault status, and differential testing against a trusted ARM interpreter. Current thread scheduling also does not make the emulator a cycle-accurate Cortex-A9 multiprocessor.
