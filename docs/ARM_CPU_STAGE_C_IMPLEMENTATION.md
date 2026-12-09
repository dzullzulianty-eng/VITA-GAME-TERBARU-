# VITA BRU — CPU-C VFPv3-D16 implementation

**Base:** CPU-B commit `db5ca5247b02077e32c73769da145e3f38568c63`  
**Implementation branch:** `stage11-cpu-c-vfpv3-d16`

## Audit scope and integration

CPU-C re-audited the CPU configuration and state, A32 decoder dispatch, instruction-level memory access, CMake source registration, kernel thread construction, ephemeral guest module-entry CPU construction, and native CPU/kernel regression tests. The existing runtime retains one `Armv7Cpu` object per guest thread. The VFP register file, FPSCR and FPEXC therefore live inside that per-thread CPU object and survive cooperative scheduler interleaving without a shared global floating-point bank.

The kernel sets FPEXC.EN while the CPU is still privileged, before switching the new thread or temporary module-entry context to User mode. CPACR/CP10/CP11 architectural access control is not present yet; the existing `CpuConfig::enable_vfp` is a feature-availability switch, not a CP15 implementation.

## Implemented A32 VFP subset

### Register and control state
- S0-S31 as 32 independently stored 32-bit registers.
- D0-D15 alias the even/odd S-register pairs, low word first.
- FPSCR storage with writable control/status fields, NZCV compare flags, rounding mode, DN/FZ, and cumulative invalid/divide-by-zero/overflow/underflow/inexact/input-denormal status. FPSCR transfers require FPEXC.EN.
- FPEXC.EN storage and privileged enable/disable path.
- CPU reset clears the VFP register bank, FPSCR and FPEXC.

### Instructions
- VMRS/VMSR for FPSCR and FPEXC, including VMRS APSR_nzcv,FPSCR.
- VMOV between an ARM core register and one S register; VMOV between S/D extension registers.
- VADD, VSUB, VMUL and VDIV for S and D registers.
- VABS, VNEG and VSQRT for S and D registers.
- VCMP/VCMPE register and zero forms for S and D registers.
- VCVT between F32 and F64.
- VLDR/VSTR scalar immediate forms for S and D registers with pre-indexed addressing and the architectural 4-byte-scaled displacement.

The decoder validates D16 register limits. Unsupported encodings continue to take Undefined Instruction.

## Floating-point behavior and limitations

Arithmetic is computed with the host C++ floating-point implementation. The VFP translation unit is compiled with strict floating-environment handling so FPSCR.RMode selects the host rounding mode for supported arithmetic and narrowing conversions. Host floating-point exception flags are translated to FPSCR cumulative status bits. DN and FZ handling is applied at the input/output boundaries. This is a useful interpreter implementation, but it is not a bit-exact software IEEE-754 engine: host/target NaN payload propagation, signaling behavior, subnormal edge cases and exception trap timing can differ. FPSCR exception-enable bits are stored but precise VFP exception trapping is not implemented in CPU-C.

## Explicit remaining work

- Thumb-2 VFP instruction encodings and T32 memory forms.
- VFP multiple transfers (VLDM/VSTM/VPUSH/VPOP), register-list validation and writeback corner cases. The implemented scalar VLDR/VSTR decoder intentionally accepts only pre-indexed, no-writeback forms.
- VFP immediate constants, integer/fixed-point conversions, VCVTR/round-to-integral families, multiply-accumulate and fused operations.
- Precise ARM VFP exception/trap model and fully architecture-defined NaN/denormal behavior.
- CPACR/CP10/CP11 access control and CP15 integration.
- AAPCS32 hard-float argument marshalling where required by the guest ABI.
- Differential validation against a trusted ARM VFP implementation and real Vita guest binaries.

NEON remains a separate stage. The D16 bank here is VFP double precision D0-D15; it is not a NEON Q-register implementation.

## Validation interpretation

Native and sanitizer CTest runs validate only the instruction forms represented by the current regression vectors. They do not establish complete VFPv3-D16, Thumb VFP, firmware, or commercial PS Vita game compatibility.
