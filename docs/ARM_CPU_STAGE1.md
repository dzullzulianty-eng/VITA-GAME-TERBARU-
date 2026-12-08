# VITA BRU — Stage 1 CPU implementation notes

## Purpose

Provide a deterministic, testable C++20 execution core for the ARMv7-A CPU family used by the PlayStation Vita. The implementation separates guest architectural state from host C++ state and talks to guest memory only through \`GuestMemory\`.

## Stage 1 work packages

| Work package | Implemented in this stage | Current boundary |
|---|---|---|
| 1A — architectural state | A32/Thumb state, r0-r14 visible bank, PC pipeline reads, CPSR, banked registers, SPSRs | CP15 system control and full reset-vector behavior are not included |
| 1B — decoder | Decode paths for A32 data-processing, transfer, branch, multiply, status-register and exception encodings | This is a family decoder, not the complete ARMv7 encoding space |
| 1C — ALU | Logical/arithmetic operations, shifts, carry/overflow, conditions, basic multiply/accumulate | Long multiply, saturating/DSP, SIMD and VFP operations are deferred |
| 1D — memory/control flow | LDR/STR, byte/halfword/signed forms, LDM/STM, B/BL, BX/BLX, literal and stack operations | Exclusive accesses, coprocessor transfers and all corner-case alignment models are deferred |
| 1E — Thumb | Common Thumb-1 16-bit forms and BL/BLX long-branch pairs; IT state is represented in CPSR | Broad Thumb-2 instruction coverage is not yet implemented |
| 1F — exceptions/tests | IRQ/FIQ boundary delivery, Undefined/SVC/abort entry, banked mode state and host unit tests | No cycle-accurate pipeline, MMU/CP15, asynchronous device interrupt controller, or exhaustive ARM conformance suite |

## Architectural conventions

- Guest instructions and data are little-endian.
- \`pc_\` stores the address of the next instruction to fetch. Reads of r15 use the architectural pipeline value: current instruction address + 8 in A32 or +4 in Thumb.
- A32 instruction fetch advances by four bytes. Thumb fetch advances by two bytes; the implemented BL/BLX pair consumes two halfwords.
- Branch targets are aligned according to the active instruction state. BX/BLX and loaded PC values use bit 0 for ARM/Thumb exchange where implemented.
- FIQ banks r8-r14. IRQ, Supervisor, Abort and Undefined modes each bank r13-r14. User and System share the user bank. Exception modes have their own SPSR.
- \`GuestMemory\` checks permissions per byte. The initial \`AddressSpace\` is a deterministic region map useful for CPU tests; it is not a Vita memory manager.

## Exception vectors

The default vector base is zero and can be configured through \`CpuConfig::vector_base\`.

| Exception | Vector offset | Target mode |
|---|---:|---|
| Undefined instruction | 0x04 | Undefined |
| SVC | 0x08 | Supervisor |
| Prefetch abort | 0x0C | Abort |
| Data abort | 0x10 | Abort |
| IRQ | 0x18 | IRQ |
| FIQ | 0x1C | FIQ |

The exception entry path saves the old CPSR to the target mode's SPSR, switches the banked registers, masks interrupts as required, enters ARM state, and loads the vector PC. Return-address details still require conformance review against ARM ARM exception pseudocode before production compatibility work.

## Safety and correctness boundaries

- Undefined or unsupported instructions are routed through the Undefined Instruction exception; they are not silently treated as NOPs.
- Memory permission violations become Prefetch Abort or Data Abort at the CPU step boundary.
- Strict data alignment is optional in \`CpuConfig\`; the default currently permits bytewise little-endian unaligned accesses for the initial test memory.
- IRQ/FIQ requests are atomic and accepted only between instructions. A real Vita interrupt controller and timing source are not present yet.
- The interpreter does not make a claim about FPS or commercial-game compatibility.

## Validation

The desktop unit tests cover core state/banking, selected ARM ALU/flags/condition execution, rotated immediates, load/store, branch/link, block transfers, MRS/MSR, SVC and exception return, common Thumb arithmetic/stack/BL pair/IT-state behavior, IRQ/SPSR entry, strict alignment, data-abort routing, address-wrap rejection, and guest-memory permissions. This test set is a smoke/conformance starting point, not a full ARM architecture certification suite.
