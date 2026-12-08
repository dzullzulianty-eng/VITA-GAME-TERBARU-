# VITA BRU — Stage 6A: Transactional function import linking

## Audit findings carried forward

Stage 5 already decoded import record versions and flags, but its public
`SceLibraryImport` model discarded them. Its resolver therefore could select a
provider by NID alone without enforcing the import's library name or minimum
version. Stage 6A preserves these fields and applies the matching constraints.

The native ARM interpreter also implemented ARM `BX`, but not ARM-state
`MOVW`/`MOVT`. A resolved function stub that materialized a 32-bit target
with those instructions would therefore fault even after linking. Stage 6A
adds those two ARMv7 immediate instructions and exercises the generated stub
through the interpreter.

## Supported function linking

A resolved import is accepted only when the provider export matches:
- the library NID;
- the exact library name;
- the importable-export flag; and
- a library version greater than or equal to the import's minimum version.

If multiple providers match, the highest compatible version is selected.
Two providers at the same best version are treated as ambiguous and rejected.

Each resolved function import is patched to a 3-word ARM stub:
- `MOVW ip, #low16`;
- `MOVT ip, #high16`; and
- `BX ip`.

The target pointer's low bit is preserved, allowing `BX` to select ARM or
Thumb state. Both the target and all three stub words must be executable with
`MemoryPrivilege::User`, not merely from privileged kernel mode. The patcher
also verifies stub alignment, readability, duplicate stub addresses and
address overflow. This catches kernel-only code addresses that would otherwise
cause a user-process prefetch abort.

## Transaction and memory permissions

All imports are validated and original stub words are snapshotted before any
guest bytes are changed. The patcher temporarily grants write permission only
to mappings containing the selected stubs, then restores each mapping's
original permissions. If write enabling fails, earlier permission changes are
reverted. If a write or final permission restore fails, the patcher reopens the
affected mappings, restores all original stub words and restores original
permissions. A rollback failure is reported explicitly rather than hidden.

The caller must serialize patching against guest execution and other address
space mutations. The current VM does not provide concurrent map/protect/write
transactions. No instruction-cache invalidation is required for the current
interpreter because it fetches instructions directly from guest memory; a future
JIT must add explicit code-cache invalidation before this patcher can be used
with compiled blocks.

## Deliberate limits

- Variable imports are rejected. Their entry tables refer to relocation
  metadata/reference records; replacing a single word with an export address
  is not a correct implementation.
- TLS imports/exports remain unsupported.
- No unresolved strong function import is patched with a fabricated address.
  Unresolved strong imports abort the transaction. Unresolved weak function
  imports remain at their original module-provided stubs.
- No HLE NID provider, kernel service, module start/stop lifecycle, thread
  scheduler, process bootstrap, GXM command processor, shader translator,
  Vulkan/OpenGL ES renderer, audio/control backend or Android application layer
  is added in this substage.
- This stage does not promise that commercial games boot or render. It creates
  a safer function-linking prerequisite and adds execution-level tests.

## Tests

The new native suite checks ARM MOVW/MOVT/BX execution, a resolved ARM stub
branching to a Thumb target, weak/strong unresolved policy, variable-import
rejection, invalid target and stub rejection, kernel-only target/stub rejection,
duplicate stub detection, and restoration of earlier page permissions when a
later page cannot be made writable. The workflow runs all six CTest suites
both normally and under AddressSanitizer plus UndefinedBehaviorSanitizer. The
existing CPU, memory, loader and module-linker suites remain enabled as
regression coverage.
