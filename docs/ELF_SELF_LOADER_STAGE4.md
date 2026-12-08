# VITA BRU — Stage 4: SCE relocations and FSELF decompression

## Scope

Stage 4 extends the Stage 3 ELF/SELF loader with a bounded loader path for Vita
`ET_SCE_RELEXEC` images and zlib decompression for unencrypted FSELF segments.
The previous ARMv7 interpreter, PhysicalMemory and VirtualMemory remain the
execution and mapping foundation.

This stage is still a loader foundation. It does not provide Vita kernel/HLE,
module import resolution, NID linking, thread management, a GPU/audio stack or
retail SELF decryption. It does not claim to launch commercial games.

## ET_SCE_RELEXEC parsing and mapping

- Accepts `ET_SCE_RELEXEC (0xFE04)`; generic `ET_DYN` remains unsupported.
- Validates the ELF32 ARM identity and program-header range before inspecting
  any program segment.
- Applies Vita's limits: no more than 8 program headers, 3 non-empty
  `PT_LOAD` segments and 3 `PT_SCE_RELA (0x60000000)` segments.
- Treats the PT_LOAD ordinal (in program-header order, excluding non-load
  headers) as the segment index used by `r_symseg`, `r_datseg`, module-info
  and `module_start`.
- Rebases each relocatable `p_vaddr` using the configured
  `ExecutableLoaderConfig::relocatable_base`. The default is
  `0x81000000`; callers may select another non-zero 4 KiB-aligned base.
- Resolves the module-info location from the top two bits and low 30 bits of
  `e_entry`, reads the 0x5C-byte `sce_module_info`, then resolves
  `module_start` using the same segment-index/offset encoding. The module-start
  segment index must match the segment containing the module-info structure.
- Checks all PT_LOAD file sizes, memory sizes, virtual ranges, alignment,
  page overlap, total memory budget and final executable entrypoint.

## SCE relocation records

`PT_SCE_RELA` is parsed as a packed sequence. The parser accepts mixed records:

- Short: 8 bytes, `r_format = 1`; combines the split 32-bit offset and 12-bit
  addend from the two words.
- Long: 12 bytes, `r_format = 0`; reads the 32-bit addend and offset.

The currently applied relocation codes are:

| Code | ARM relocation | Behavior |
|---:|---|---|
| 0 | R_ARM_NONE | No patch |
| 2 | R_ARM_ABS32 | S + A |
| 3 | R_ARM_REL32 | S + A - P |
| 10 | R_ARM_THM_CALL | Thumb-2 BL immediate |
| 28 | R_ARM_CALL | ARM B/BL immediate |
| 29 | R_ARM_JUMP24 | ARM B/BL immediate |
| 38 | R_ARM_TARGET1 | Same value as ABS32 |
| 40 | R_ARM_V4BX | No patch on this ARMv7 target |
| 41 | R_ARM_TARGET2 | Same value as REL32 |
| 42 | R_ARM_PREL31 | Signed 31-bit relative value |
| 43 | R_ARM_MOVW_ABS_NC | ARM MOVW immediate |
| 44 | R_ARM_MOVT_ABS | ARM MOVT immediate |
| 47 | R_ARM_THM_MOVW_ABS_NC | Thumb MOVW immediate |
| 48 | R_ARM_THM_MOVT_ABS | Thumb MOVT immediate |

Every relocation verifies both segment indices, destination offset and patch
width, addend bounds, address arithmetic and relocation-specific range. Branch
and MOVW/MOVT relocations also validate the destination instruction encoding
before patching it. ARM-to-Thumb and Thumb-to-ARM branch interworking is rejected
rather than silently producing a wrong branch. ARM CALL and JUMP24 also require
BL and B instruction forms respectively; BLX encodings are not accepted. Veneer generation is not
implemented.

A long record with non-zero `r_code2` or `r_dist2` contains a second patch.
That dual-patch form is explicitly rejected in this stage; the first relocation
is not applied alone. Symbol segment index `0xF` is not treated as a zero base.

## FSELF decompression

- Accepts SELF v3 segment-info compression mode 1 (uncompressed) and mode 2
  (zlib/DEFLATE), while continuing to require encryption mode 2 (plain).
- Checks payload offsets and stored lengths against the declared SELF file size.
- Requires zlib to reach `Z_STREAM_END` and emit exactly the PT_LOAD
  `p_filesz` or PT_SCE_RELA `p_filesz` bytes.
- Requires the stored segment length to be four-byte aligned and allows at most
  three trailing zero bytes for segment alignment. Non-zero padding, extra
  compressed input, malformed streams, truncated streams and output-size
  mismatches fail parsing.
- Never attempts to decrypt retail/encrypted SELF payloads or bypass signatures.

The native target links against zlib using CMake's `ZLIB::ZLIB` target.

## Transactional loading and rollback

Parsing, decompression and relocation occur before physical mappings are
published. The materialized PT_LOAD buffers include the zero-filled BSS tail.
After the physical pool is reserved, each mapping is recorded immediately.
If a later map or physical write fails, all mappings installed by this load are
removed in reverse order and the loader-owned physical pool is released.
Existing unrelated physical regions and virtual mappings are left untouched.
A parse, relocation or decompression error occurs before allocation and leaves
memory unchanged.

## Positive and negative fixtures

`native/tests/elf_loader_tests.cpp` constructs test inputs in memory. In
addition to prior Stage 3 validation it checks:

- Short ABS32 and long REL32 records modify the expected guest words.
- ARM branch and Thumb-2 BL relocation patch valid instructions.
- Invalid ARM/Thumb opcodes and out-of-range targets reject the image and roll
  back the pool and all mappings.
- A compressed FSELF segment decompresses to the exact expected bytes, with
  alignment padding present.
- Corrupt compressed data, incorrect output size and non-zero padding are
  rejected without retaining physical regions or virtual mappings.

## Build and test

Requirements: CMake 3.22+, a C++20 compiler and zlib development headers/library.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DVITABRU_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

A successful native test run verifies these loader fixtures and regression
tests only. It is not evidence of full Vita ELF compatibility or game support.

## References

- Vita Open SDK Specification 1.21, SCE ELF / relocation records / module-info:
  https://raw.githubusercontent.com/vitasdk/vita-toolchain/master/doc/specifications.pdf
- Vita SELF v3 segment-info definition and compression modes:
  https://github.com/vitasdk/vita-toolchain/blob/master/src/self.h
- Vita FSELF creation and segment packing:
  https://github.com/vitasdk/vita-toolchain/blob/master/src/vita-make-fself/vita-make-fself.c
