# VITA BRU — Stage 6B: Variable imports and explicit HLE dispatch

## What is implemented

### Variable import metadata

The module parser now treats a variable import entry as a pointer to a SCE variable-reference block, not as a direct data pointer. It validates the 4-byte reference header, reserved bits, total byte size and containing PT_LOAD segment. The reference-block size includes its own header.

Only SCE format-1 (8-byte) and format-2 (12-byte) record layouts are accepted. For each record the parser validates the selected PT_LOAD ordinal, offset, patch width, alignment, 32-bit address bounds and user-readable target range. It stores the normalized guest patch address, relocation code and addend in the module image/link plan.

Implemented data relocation codes:
- R_ARM_NONE (0), R_ARM_V4BX (40), and SCE R_BASE marker (255): no data write.
- R_ARM_ABS8 (8): low byte of S + A.
- R_ARM_ABS32 (2) and R_ARM_TARGET1 (38): S + A.
- R_ARM_REL32 (3) and R_ARM_TARGET2 (41): S + A - P.
- R_ARM_PREL31 (42): preserve the existing top bit and write the relative 31-bit result.

Other codes, malformed headers, unknown record formats and out-of-range patch sites fail closed.

### Transactional function and variable import patching

The patcher preflights all sites, snapshots original bytes, rejects overlapping writes, and temporarily enables writes only on touched VM mappings. It restores original page permissions on success. If a write or permission restoration fails, it attempts to restore every original byte and permission and reports an incomplete rollback explicitly.

Function imports use either ARM MOVW ip / MOVT ip / BX ip for a known exported target, or ARM SVC #token / MOV PC, LR for an explicitly registered HLE callback.

Unresolved weak function imports without a registered HLE implementation remain untouched. Unresolved strong functions and unresolved variables are rejected. A weak variable import is not silently ignored because its references contain address-dependent values.

### Explicit HLE registry and SVC return

The HLE registry is empty by default. A host implementation must register a library NID, exact name, minimum version, symbol NID and callback. Variable exports are registered as explicit guest addresses. The registry never invents default addresses or pretends an unknown NID is implemented.

The ARM interpreter exposes an exception-return operation that restores the saved CPSR and banked LR after the host dispatches an SVC. A regression test enters SVC from User mode, executes a registered callback, restores User mode, returns to the following guest stub instruction and verifies the result in r0.

## Limits that remain

- No verified built-in Vita firmware NID catalog is bundled yet. A generic callback registry is not the same as a complete SceLibKernel/system-module provider.
- TLS imports and exports are not implemented.
- Variable relocation support is limited to the documented codes above; it is not the full set of ARM/Vita relocations.
- The host caller must serialize patching against guest execution and VM changes. There is no concurrent code-patch transaction or JIT invalidation layer.
- A complete kernel dispatcher, module lifecycle, process isolation, preemptive scheduling, blocking synchronization and GPU GXM renderer are not implemented by Stage 6B.

Passing native fixtures proves only these parser, relocation and dispatch paths. It does not prove commercial games boot or render.
