# VITA BRU — CPU-B ARMv7 integer and Thumb-2 expansion

**Base:** CPU-A commit `85e9195dd0e31498f22f11db0b9c8194365a3770`  
**Implementation branch:** `stage10-cpu-b-armv7-thumb2`

## Scope and audit order

CPU-B follows CPU-A's instruction-stream and exception foundation. The change set audits the public CPU declaration, stepper dispatch, A32 decoder, T16/T32 decoder, existing GuestMemory boundary, CPU test harness, CMake test registration, and the existing kernel/game-boot call path. It intentionally does not change the kernel ABI or the memory subsystem.

## Implemented in this stage

### A32
- UMULL and SMULL 32-bit operands to 64-bit result.
- UMLAL and SMLAL 64-bit accumulate forms.
- Optional A32 long-multiply flag updates: N and Z only; C and V are preserved.
- CLZ.
- REV, REV16, REVSH and RBIT.
- SXTB, SXTH, UXTB and UXTH, including ROR #0/#8/#16/#24.
- SXTAB, SXTAH, UXTAB and UXTAH accumulate forms.

### T16
- SXTB, SXTH, UXTB and UXTH.
- REV, REV16 and REVSH.

### T32
- MOVW and MOVT.
- ADDW and SUBW, including PC-relative ADR alias calculation using Align(PC, 4).
- CLZ T1 with the duplicated source-register encoding constraint.
- Existing BL/BLX immediate execution is routed through the unified 32-bit decoder. BLX uses the aligned PC-relative base and validates its reserved low bit.

Unsupported encodings still take Undefined Instruction. No unimplemented instruction is silently mapped to a NOP.

## Regression tests added

- Signed/unsigned long multiply and accumulate result lanes.
- Long-multiply destination collision rejection.
- N/Z update with C/V preservation.
- A32 CLZ, REV, REV16, RBIT, REVSH and rotated extend/add-extend behavior.
- T16 signed/unsigned extend and reverse operations.
- T32 MOVW/MOVT constant construction, ADDW/SUBW arithmetic, PC-relative ADR and CLZ.
- BLX immediate target alignment from a halfword-aligned Thumb address.

## Deliberate exclusions

CPU-B does not claim complete ARMv7-A or Thumb-2 coverage. Remaining decoder work includes the rest of the T32 data-processing groups, general T32 load/store and multiple-transfer groups, T32 long multiply, bitfield insert/extract, saturating/DSP families not listed above, exclusive access, barriers, table branches, divide, and additional architectural corner cases.

VFPv3-D16, NEON, CP15, hardware ARM MMU/TLB, full exception/fault state, and the Vita interrupt controller remain separate stages. The existing `VirtualMemory` remains the emulator's guest address-map layer, not a complete ARM MMU.

## Validation interpretation

CI must pass both native CTest and ASan/UBSan CTest before the implementation is considered validated for this subset. Those tests are deterministic interpreter tests; they do not establish instruction-set completeness, firmware compatibility, or commercial PS Vita game compatibility.
