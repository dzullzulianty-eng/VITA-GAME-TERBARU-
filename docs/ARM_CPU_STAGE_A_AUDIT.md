# VITA BRU — CPU-A Foundation Audit and Corrections

**Audited baseline:** `stage8-game-boot-pipeline` at `155b4cea727c056a2966bdccd4b3c6ca10a4dfa0`  
**Implementation branch:** `stage9-cpu-a-foundation`  
**Scope:** ARMv7-A interpreter foundation, architectural state boundaries, exception entry, Thumb instruction framing, and baseline conformance tests.

## 1. Audit scope

The repository tree at the baseline contains 68 entries (56 tracked files). The audit traced the CPU implementation and its direct integration points:

- `cpu.hpp`, `types.hpp`, `memory.hpp`
- `cpu.cpp`, `arm.cpp`, `thumb.cpp`, `memory.cpp`
- `virtual_memory.hpp/.cpp` and the CPU-memory integration tests
- `kernel_runtime.hpp/.cpp` thread ownership and CPU stepping
- `game_boot.hpp/.cpp` guest-entry execution path
- CPU test target, CMake registration, CI workflow, and the prior CPU implementation notes

This was a CPU-focused source audit, not a claim that every unrelated ELF, GXM, metadata, and linker implementation was re-certified.

## 2. Corrections in CPU-A

### A. Thumb high-register destination decode

The high-register Thumb decoder extracted the destination high bit from opcode bit 10 instead of H1 (opcode bit 7). This forced destination registers into the high bank and could corrupt R8 instead of writing R0-R7 for valid ADD/CMP/MOV encodings.

**Correction:** destination register is now formed from H1 at bit 7 plus Rd[2:0]. Regression vectors cover `ADD r0,r1` and `MOV r0,PC`, including a check that R8 remains unchanged.

### B. IRQ/FIQ return address while in Thumb state

The interpreter stores PC as the address of the next instruction, not the pipelined architectural value. At an interrupt boundary, ARMv7-A saves the next-instruction address plus four in LR for both ARM and Thumb state. The previous Thumb path added only two bytes.

**Correction:** both IRQ and FIQ use `next_instruction_address + 4`. Regression tests cover IRQ and FIQ entry from Thumb and verify that SPSR preserves the interrupted Thumb state.

### C. Thumb-2 32-bit instruction framing

The stepper previously identified only the `11110` first-halfword prefix. Thumb-2 32-bit encodings also use the `11101` and `11111` prefix classes. When those encodings were encountered, the interpreter could treat the first halfword as a standalone 16-bit instruction and lose instruction-stream alignment.

**Correction:** all three 32-bit prefix classes are fetched as a two-halfword instruction. The existing BL/BLX pair decoder remains the only supported 32-bit execution path. Other 32-bit forms now raise Undefined Instruction after consuming the complete 32-bit encoding, rather than accidentally entering the 16-bit decoder.

## 3. Added architectural baseline tests

- Complete A32 condition-code truth table for conditions EQ through AL across all 16 NZCV combinations.
- ADD overflow, carry-out, zero, and SUB borrow boundary vectors.
- Thumb high-register destination and PC operand pipeline behavior.
- Thumb IRQ/FIQ exception-entry LR values and preserved SPSR.T.
- Thumb-2 32-bit prefix framing and explicit undefined-instruction behavior.
- A32/Thumb PC pipeline read values.

The tests are deterministic interpreter vectors. They are not a substitute for ARM Architecture Reference Manual pseudocode validation, hardware comparison, or an external instruction-conformance suite.

## 4. Existing implementation inventory

| Area | Current state after CPU-A |
|---|---|
| A32 data processing, shifts, condition execution | Partial implemented subset; foundational NZCV and condition tests expanded |
| A32 basic loads/stores, block transfer, branches, MUL/MLA | Partial implemented subset |
| Thumb-1 common 16-bit instructions and IT basics | Partial implemented subset; high-register destination decode corrected |
| Thumb-2 | BL/BLX pair only; unsupported 32-bit forms are now framed and trapped as Undefined |
| Banked GPR, CPSR/SPSR, basic exception modes | Partial implemented; not a complete architectural exception model |
| IRQ/FIQ input | Atomic pending flags and instruction-boundary delivery; no Vita interrupt controller |
| Guest memory | Permission-aware bytewise interface and emulator virtual mappings; not an ARM hardware MMU |
| Thread CPU ownership | One interpreter object per thread record; no VFP/NEON/CP15 context exists to preserve |

## 5. Explicit remaining work — not implemented by CPU-A

1. Full ARMv7-A A32/T32 instruction families, including long multiply, saturating/DSP, bitfield, exclusive accesses, barriers, and remaining Thumb-2 forms.
2. VFPv3-D16 register bank, FPSCR, arithmetic, conversions, comparisons, and memory transfers.
3. NEON register bank and SIMD execution.
4. CP15 register model and privilege/feature behavior.
5. Architectural ARM MMU translation tables, domains, permissions, ASID, TLB, and fault registers. Existing `VirtualMemory` is a host-side guest address mapping layer, not that MMU.
6. Full abort/fault status reporting, vector-base/control-register integration, and Vita interrupt-controller routing.
7. Complete per-thread extended CPU context and context-switch tests after VFP/NEON/CP15 state exists.
8. Differential tests against a trusted ARM implementation and real guest instruction workloads.

## 6. Validation status

CPU-A adds regression tests and code corrections. Build/test outcomes must be read from the CI run for this branch. Passing the native test suite only demonstrates the tested subset; it does not establish complete Cortex-A9 support or commercial PS Vita game compatibility.
