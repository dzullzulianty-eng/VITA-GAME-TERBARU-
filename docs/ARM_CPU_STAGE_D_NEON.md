# VITA BRU — CPU-D Advanced SIMD (NEON)

**Base:** CPU-C commit \`4d495f433b7782808aa1369d50343469c5040b3a\`  
**Branch:** \`stage12-cpu-d-neon\`

## Register architecture and thread state

CPU-D extends the backing register bank to 64 32-bit words, providing the Advanced SIMD view of D0-D31 and Q0-Q15. Qn aliases D(2n) in its low 64 bits and D(2n+1) in its high 64 bits. The low 32-bit word is stored first in each D register.

The first 32 words remain S0-S31, shared with VFPv3-D16 D0-D15. VFP accessors retain strict S0-S31 and D0-D15 limits; D16-D31 are accessible only through the NEON view. The state remains in each Armv7Cpu instance, matching the existing one-CPU-object-per-thread runtime. NEON execution is gated by the NEON and VFP feature flags and FPEXC.EN. CPACR/CP10/CP11 access control remains outside this stage pending CP15.

## Implemented A32 Advanced SIMD subset

- VADD.I8/I16/I32 and VSUB.I8/I16/I32 lane-wise modulo arithmetic.
- VMUL.I8/I16/I32 lane-wise low-product results.
- VCEQ.I8/I16/I32 lane comparisons yielding all-one or zero elements.
- VREV16.8, VREV32.8 and VREV64.8 for D and Q vectors.
- VEXT.8 byte extraction on D and Q vectors.
- VDUP.8, VDUP.16 and VDUP.32 from one D-register scalar lane into a D/Q destination.
- VLD1/VST1 structure transfers of one D register or two consecutive D registers, offset addressing only, without explicit alignment qualifiers.

Unsupported encodings remain Undefined Instruction; no unimplemented instruction silently succeeds.

## Remaining work

Thumb-2 Advanced SIMD; broader arithmetic/logical/saturating/widening/narrowing/polynomial/multiply-accumulate families; floating-point NEON; full VLDn/VSTn and lane/replicate/post-index forms; VMOV between core registers and NEON lanes; architectural CPACR integration through CP15; precise partial-transfer abort behavior; and differential testing against trusted ARM emulators and actual Vita guest binaries.

## Validation scope

Regression tests validate this implemented subset, D/Q aliases, VFP D16 compatibility, memory transfers and per-thread isolation. They do not prove complete NEON support, firmware compatibility or commercial PS Vita game compatibility.
