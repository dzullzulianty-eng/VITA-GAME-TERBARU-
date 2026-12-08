# VITA BRU — Stage 5: SCE module metadata and NID link planning

## Purpose

Stage 5 adds the next loader dependency needed by multi-module Vita applications:
parsing the module's SCE metadata and resolving imported function/variable NIDs
against exports supplied by already loaded modules.

The loader exposes the resolved `module_info_address` and stable PT_LOAD
`segment_index` values. For `ET_SCE_EXEC`, the toolchain records the module-info
byte offset in the first `PT_LOAD`'s `p_paddr`; the runtime address is therefore
`p_vaddr + p_paddr`. For `ET_SCE_RELEXEC`, the encoded `e_entry` identifies it. A relocatable PRX with `module_start == 0` can now be
loaded as a library provider; it is not treated as an executable process image,
and `initialize_cpu()` rejects attempts to start it as one.

## Parsed metadata

`SceModuleLinker::parse()` reads the 0x5C-byte `sce_module_info` and its export
and import ranges from guest `VirtualMemory`. Segment-offset fields are decoded
using the top two bits as the original PT_LOAD ordinal and the low 30 bits as
the offset inside that segment.

The parser currently supports:

- Export records with size `0x20`.
- Legacy import records with size `0x34`, including functions and variables.
- Compact import records with size `0x24`, including function imports.
- Function and variable NID arrays, target entry addresses, library NIDs and
  optional library names.
- Weak imports marked by flag `0x0008`.
- Bounded table sizes, library counts, symbol counts and string lengths.
- Strict range, pointer, segment, record-size and reserved-field validation.

All entries in one import table must use the same supported record size.
Unknown/TLS symbol classes and unsupported record layouts fail closed rather
than being silently interpreted as ordinary function imports.

## NID resolution

`SceModuleLinker::resolve_imports()` matches imports to importable exports by
library NID, then by symbol NID and symbol kind. It produces a `ModuleResolveResult`
containing:

- Resolved function imports: guest stub address and provider function address.
- Resolved variable imports: guest pointer-slot address and provider variable address.
- Unresolved symbols with enough metadata to diagnose the missing library/NID.
- Weak unresolved imports, which are reported but do not make the link plan incomplete.

Duplicate provider libraries and duplicate matching NIDs are reported as errors.
No fake provider is fabricated for an unresolved import.

## Important current boundary

This stage deliberately creates a **read-only link plan**. It does not yet patch
function stubs, write imported variable slots, execute module start/stop
callbacks, register kernel syscalls or provide any firmware HLE implementation.
The plan can be tested and reviewed without modifying guest executable memory.

Therefore this stage is not yet sufficient to boot a commercial game. The next
required work is Stage 6: apply validated link plans, register firmware/HLE
providers, implement module load/start/stop lifecycle, and provide the first
kernel and libc services actually requested by the title.

## Tests

`native/tests/module_linker_tests.cpp` provides synthetic guest-memory fixtures
for both import record sizes and checks:

- Module metadata, export and import table parsing.
- Successful function and variable NID matching.
- Strong unresolved imports are reported rather than fabricated.
- Weak unresolved imports are reported but do not block the link plan.
- Compact `0x24` import parsing.
- Mixed import sizes, invalid module-info ranges, unsupported export fields and
  duplicate provider library IDs are rejected.

The existing ELF loader suite also checks that a relocatable PRX with no
`module_start` can be loaded as a library but cannot be initialized as a process.

## Native build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DVITABRU_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

These tests validate the metadata parser and NID link-plan logic only. They do
not establish import patching, system-module availability, title boot or game
compatibility.
