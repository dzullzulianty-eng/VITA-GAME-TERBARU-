# VITA BRU — Stage 3: Vita ELF / SELF executable loader

## Scope

Stage 3 adds a native executable parser and a first-stage process-image loader. It is intended to turn validated ELF32 or unencrypted, uncompressed Vita FSELF program segments into memory mappings that the Stage 1 ARM CPU can execute through the Stage 2 VirtualMemory interface.

This is not a complete Vita process loader and does not claim to boot commercial applications.

## Accepted input

### Plain ELF32

- ELF magic, ELFCLASS32, little-endian data, current ELF version.
- EM_ARM (32-bit ARM).
- Standard 52-byte ELF32 header and 32-byte program-header entries.
- ET_EXEC and ET_SCE_EXEC images without relocation requirements.
- PT_LOAD segments only are installed; non-load program headers are ignored by this stage.

### Vita SELF / FSELF

- Vita SCE header magic SCE\\0, header version 3 and header type SELF.
- User application SELF types NPDRM (8) and User (0xD).
- Embedded ELF32 header and program-header table are read from the offsets in the Vita SCE header.
- Each PT_LOAD payload is sourced from its corresponding 0x20-byte segment-info record.
- Segment-info compression mode 1 (uncompressed) and encryption mode 2 (plain) are accepted.

**Important build-profile note:** the official Vita CMake toolchain enables `vita-make-fself -c` unless its `UNCOMPRESSED` option is selected. Consequently, a default-built homebrew FSELF may use compression mode 2 and will be rejected by this stage. Build an uncompressed FSELF for this loader until decompression support is implemented. A FSELF generated from VELF can also contain ET_SCE_RELEXEC and will be rejected until relocation support exists.

The Vita toolchain describes ELF, VELF, SELF and FSELF as distinct file formats; vita-make-fself wraps a Sony ELF in the SELF format and can optionally compress it. See the public Vita toolchain documentation and src/self.h for the documented version-3 header and segment-info fields.

## Loading behavior

1. Validate file size, ELF identity, class, endianness, machine, type, header sizes and program-header table bounds.
2. For SELF, validate the SCE header, application type, embedded header offsets, segment-info table and every PT_LOAD payload offset/length/mode.
3. Validate each PT_LOAD: p_filesz <= p_memsz, memory range does not overflow 32 bits, page offsets are congruent, alignment is supported, access flags are valid and page-rounded ranges do not overlap.
4. Require the entry point to lie inside an executable PT_LOAD range. Bit 0 selects Thumb entry; otherwise the entry must be word-aligned.
5. Create one explicitly configured physical RAM pool, page-map each PT_LOAD into VirtualMemory with its ELF read/write/execute rights, copy p_filesz bytes, and leave the remaining p_memsz - p_filesz BSS bytes zero.
6. If any mapping or copy fails, remove mappings created by this load and release its physical pool.
7. initialize_cpu() resets the Stage 1 CPU at the loaded entry point, selects ARM/Thumb state and changes processor mode to User before guest execution.

## Physical pool configuration

The caller must supply a page-aligned, unbacked physical address range through ExecutableLoaderConfig::physical_pool_base and physical_pool_size. The loader creates and owns this single temporary RAM region for one loaded image. It does not guess a Vita physical DRAM address or allocate the full advertised VRAM/DRAM capacity. Only one image can be resident per loader instance; call unload() before loading another.

Defaults intentionally leave the physical pool unset. The platform memory profile must reserve a suitable physical range before this loader is used in an emulator session.

## Explicitly unsupported

- Retail encrypted SELF segments. The loader does not include Sony keys, decrypt SELF, bypass signatures, or alter licenses.
- Compressed SELF segment payloads. Compression mode 2 is reported as unsupported; no implicit decompression is attempted.
- ET_SCE_RELEXEC (0xFE04) and ET_DYN relocation processing. Vita SCE relocation tables and segment-index-relative entry semantics must be implemented before these modules can be executed.
- Dynamic import/NID resolution, module exports, process parameters, TLS, kernel services, thread creation, ASLR, and application memory-budget policy.
- Full PT_LOAD sharing of a page with different permission sets. Such page-rounded overlap is rejected instead of silently weakening page protections.
- CP15 MMU/TLB descriptors, cache attributes and DMA coherency. Stage 2 remains a software address-translation layer, not a hardware-accurate Vita MMU.

A normal FSELF emitted from VELF can still be relocatable; those images are parsed far enough to identify the type but return RelocationsUnsupported rather than being mapped incorrectly. The Vita toolchain documents vita-elf-create output as ET_SCE_RELEXEC and vita-make-fself as the tool that wraps the Sony ELF, which is why that case is deliberately not treated as a directly executable ET_EXEC.

## Validation target

native/tests/elf_loader_tests.cpp builds synthetic ELF and FSELF inputs in memory. It covers plain ELF loading, FSELF segment-info offsets, BSS zero-fill, CPU handoff, Thumb entry, unload, encrypted/compressed SELF rejection, relocatable ELF rejection, unsupported architecture, truncated/bad headers, invalid segment bounds, overlapping page ranges, entry-point permissions, pool collision and rollback.

Build the repository's native tests with CMake and CTest. Do not treat parser/loader smoke tests as evidence that a retail Vita game launches.


## Upstream format references

- Vita toolchain format overview and the distinction between ELF, VELF, SELF and FSELF: https://github.com/vitasdk/vita-toolchain
- Vita SELF v3 header, app-info and segment-info structure: https://github.com/vitasdk/vita-toolchain/blob/master/src/self.h
- FSELF header offsets, program-header copying and segment payload writing: https://github.com/vitasdk/vita-toolchain/blob/master/src/vita-make-fself/vita-make-fself.c
- Vita ELF toolchain output type (ET_SCE_RELEXEC): https://github.com/vitasdk/vita-toolchain/blob/master/README.md
