# VITA BRU

Android-first PlayStation Vita emulator foundation using a native C++20 core. The repository currently contains an ARMv7 interpreter subset, software physical/virtual memory, a bounded ELF/SELF loader, SCE module metadata parsing, import linking, an explicit HLE dispatch registry, an early kernel runtime, and a first GXM guest front end/command-recording contract. It is not yet a complete or runnable PS Vita emulator: there is no real GPU backend, full firmware/HLE implementation, isolated process MMU, Android application, or APK.

## Stage 1 — ARMv7 CPU interpreter

- ARM architectural state, banked registers, CPSR/SPSR, A32 and initial Thumb interpreter subsets.
- Selected arithmetic, branch, load/store, status-register and exception instructions.
- IRQ/FIQ and basic exception paths.

Stage 1 is an instruction subset, not complete ARMv7-A / Thumb-2. VFP/NEON, CP15, many Cortex-A9 instructions, cycle accuracy, and full exception conformance remain future work.

## Stage 2 — Physical and virtual memory

- Explicit physical RAM/VRAM/scratch/device regions with read/write/execute permissions.
- Virtual address mappings, user/kernel access checks, mapping validation and memory fault reporting.
- Software mapping sizes: 4 KiB, 64 KiB, 1 MiB and 16 MiB.
- Virtual range allocator and CPU-to-VirtualMemory integration.

The public Vita memory reference lists physical VRAM at 0x20000000–0x27FFFFFF and shared DRAM beginning at 0x40200000, but its virtual mapping section is marked missing. The emulator therefore requires configurable memory profiles rather than guessing the entire Vita virtual address space.

## Stage 3 — ELF / SELF loader foundation

- Validated little-endian ARM ELF32 parsing.
- Vita SELF v3 metadata and embedded ELF parsing.
- PT_LOAD mapping into Stage 2 VirtualMemory with ELF read/write/execute permissions.
- BSS zero-fill and CPU entry-point handoff, including Thumb mode.
- Rollback on mapping failures and explicit error codes for unsupported input.

The Stage 3 loader accepted ET_EXEC / ET_SCE_EXEC and uncompressed, unencrypted FSELF. Stage 4 adds selected ET_SCE_RELEXEC relocation and zlib-compressed FSELF support as documented in docs/ELF_SELF_LOADER_STAGE4.md. Retail encrypted SELF decryption, dual-patch long relocations, branch interworking/veneers, imports/NIDs, TLS, dynamic linking and kernel/HLE services remain unsupported.

## Stage 4 — SCE relocations and compressed FSELF

- Parses Vita `PT_SCE_RELA` short (8-byte) and long (12-byte) relocation records for `ET_SCE_RELEXEC`.
- Rebases PT_LOAD segments, resolves `sce_module_info.module_start`, and supports selected ARM/Thumb relocations with bounds and instruction-opcode checks.
- Decompresses unencrypted FSELF zlib/DEFLATE payloads with exact output-size and alignment-padding validation.
- Uses transactional rollback for image mappings and the dedicated physical pool.
- Adds positive relocation and compressed-FSELF fixtures plus malformed-input and rollback tests.

Dual-patch long relocations, branch interworking/veneers, encrypted SELF, imports/NIDs and kernel/HLE services remain unsupported. See docs/ELF_SELF_LOADER_STAGE4.md for the supported relocation codes and exact limitations.

See docs/ELF_SELF_LOADER_STAGE3.md and docs/ELF_SELF_LOADER_STAGE4.md.

## Stage 5 — SCE module metadata and NID link planning

- Parses `sce_module_info`, export tables (`0x20`), legacy imports (`0x34`) and compact imports (`0x24`).
- Preserves original PT_LOAD segment ordinals so the top-two-bit/low-30-bit SCE offsets can be resolved after mapping.
- Builds read-only NID link plans for function stubs and imported variable slots, including weak-import reporting.
- Allows relocatable PRX libraries with `module_start == 0` to load without pretending they are executable processes.

Stage 5 does not yet patch imports or implement firmware/HLE providers. See docs/SCE_MODULE_LINKER_STAGE5.md.

## Stage 6B — Variable imports and explicit HLE dispatch

- Parses SCE variable reference blocks and bounded format-1 / format-2 records.
- Applies the implemented ABS8, ABS32, REL32, TARGET1, TARGET2 and PREL31 data relocations transactionally.
- Adds an explicit, empty-by-default HLE registry and SVC dispatch path with CPU exception return.
- Rejects unsupported relocation codes and unresolved required imports instead of inventing NID addresses.

See docs/VARIABLE_IMPORT_AND_HLE_STAGE6B.md.

## Stage 6C — Kernel runtime foundation

- Adds caller-configured physical/virtual memory block allocation with rollback.
- Tracks process lifecycle records and per-thread ARM CPU contexts.
- Adds cooperative instruction scheduling and non-blocking mutex, semaphore and event-flag state machines.
- Adds a module manager that loads, parses, resolves, links, tracks module dependencies and guards provider unload.
- The legacy module manager still exposes an explicit entry callback for external callers; Stage 8B's boot pipeline invokes module_start through an actual temporary guest ARM CPU context and the registered HLE dispatcher.

See docs/KERNEL_RUNTIME_STAGE6C.md.

## Stage 7A — GXM guest front end and command processor contract

- Adds 32-bit Vita GXM ABI records and fixed-size checks for initialize/context/render-target/surface/notification structures.
- Adds a guest-memory-safe GXM runtime for context and render-target lifecycles, scene state, program/stream binding, and indexed draw command recording.
- Checks guest ranges with User permissions, snapshots bounded U16/U32 index data, and signals guest notifications only after backend submission succeeds.
- Introduces an injectable backend contract; no OpenGL ES/Vulkan backend or GXP/USSE shader translator is claimed in this stage.

See docs/GXM_STAGE7A.md for the implemented API subset, safety rules, tests, and remaining work.


## Stage 18 — PUP firmware recognition and safe package import

- Inspects the PUP `SCEUF` header and bounds-checks its 0x20-byte entry table before reading any entry.
- Identifies Vita SPKG partition type IDs from SCE metadata instead of relying on the download filename: `os0`, `boot`, `vs0` and `vs0_tar_patch` identify the main firmware family; `pd0` identifies the pre-installed package; and `sa0` identifies the font package.
- Correctly recognizes three separately downloaded files even when all are named `PSP2UPDAT.PUP`. A PUP containing more than one of these categories is labelled combined rather than silently assigned to one slot.
- Stages the original PUP into distinct canonical slots (`firmware_main.pup`, `firmware_preinst.pup`, `firmware_font.pup`) using a temporary copy, content reinspection and backup/rollback when replacing an existing slot.
- Includes synthetic tests for all three package kinds, same-name downloads, combined packages, invalid offsets, malformed metadata and safe replacement.

**Important:** Stage 18 is an importer/recognizer, not a firmware installer. It does not decrypt retail PUP/SPKG segments, verify Sony signatures, unpack FAT/exFAT partitions, or initialize the Vita firmware filesystem. Those services must be implemented and validated before the imported packages can provide runtime firmware/HLE modules.

## Current limitations

This is still not a complete PS Vita emulator and cannot yet promise commercial game compatibility or prevent all blank screens/crashes.

- CPU: ARMv7/Thumb remains a subset; VFP/NEON, CP15, real MMU/TLB behavior, cycle accuracy and many exception semantics are missing.
- Kernel/runtime: process records share one VirtualMemory; process address-space isolation, preemption, blocking wait queues, timeouts, priority inheritance, TLS, full syscall/HLE coverage and verified firmware NID databases remain missing.
- Firmware/filesystem: PUP SCEUF/SPKG identification, safe three-slot PUP storage and a transactional FAT/exFAT image assembly pipeline are present. Real retail SPKG decryption still requires a platform crypto/key provider; filesystem unpacking into Vita directories, patch application, verified firmware module discovery and firmware-backed NID/HLE providers remain incomplete. VPK/PKG game installation is also incomplete.
- Graphics: Stage 7A now has a validated GXM guest front end and backend contract, but still has no OpenGL ES/Vulkan renderer, GXP/USSE shader translation, vertex attribute fetch validation, texture/surface decoding, synchronization/display queue or framebuffer presentation. Stage 7A does not yet fix GPU black screens.
- Platform: no Android UI/JNI integration, audio/input backend or APK packaging is present.
- Loader: only documented ELF/SELF profiles and selected relocation codes are supported; encrypted retail SELF, unsupported relocation variants, branch veneers/interworking and TLS remain unsupported.

Passing native tests verifies only the synthetic code paths covered by those tests. It does not establish that a real commercial title boots or renders.

## Build and run native tests

Requirements: CMake 3.22+, a C++20 compiler and zlib development headers/library.

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure

The native core links zlib through `ZLIB::ZLIB`. An Android NDK can build the native static library once its toolchain file and an available zlib package/library are supplied. APK/JNI integration is planned for a later stage.

## Repository layout

    .
    ├── CMakeLists.txt
    ├── README.md
    ├── docs/
    │   ├── ARM_CPU_STAGE1.md
    │   ├── VIRTUAL_MEMORY_STAGE2.md
    │   ├── ELF_SELF_LOADER_STAGE3.md
    │   ├── ELF_SELF_LOADER_STAGE4.md
    │   └── SCE_MODULE_LINKER_STAGE5.md
    └── native/
        ├── CMakeLists.txt
        ├── include/vitabru/armv7/
        │   ├── cpu.hpp
        │   ├── elf_loader.hpp
        │   ├── module_linker.hpp
        │   ├── import_patcher.hpp
        │   ├── hle_registry.hpp
        │   └── kernel_runtime.hpp
        │   ├── memory.hpp
        │   ├── types.hpp
        │   └── virtual_memory.hpp
        ├── src/armv7/
        │   ├── arm.cpp
        │   ├── cpu.cpp
        │   ├── elf_loader.cpp
        │   ├── module_linker.cpp
        │   ├── import_patcher.cpp
        │   ├── hle_registry.cpp
        │   └── kernel_runtime.cpp
        │   ├── memory.cpp
        │   ├── thumb.cpp
        │   └── virtual_memory.cpp
        └── tests/
            ├── armv7_cpu_tests.cpp
            ├── elf_loader_tests.cpp
            ├── module_linker_tests.cpp
            ├── import_patcher_tests.cpp
            └── kernel_runtime_tests.cpp
            ├── memory_cpu_integration_tests.cpp
            └── virtual_memory_tests.cpp

Extend this project in small testable increments. Do not claim console/game compatibility from subsystem smoke tests alone.


## Stage 6A — Safe function import linking

- Preserves import-library version and flags from SCE metadata.
- Resolves an import only when library NID, exact library name, importable export flag, and minimum library version match. A higher compatible provider version wins; an ambiguous best-version provider is rejected.
- Adds a transactional ARM function-stub patcher. Each supported stub is written as ARMv7 MOVW/MOVT/BX with target-state exchange, after checking the complete stub and executable target.
- Temporarily enables write access only on affected guest mappings, restores their original page permissions, and restores original stub words if a write or permission-restore step fails.
- Extends the ARM interpreter with MOVW/MOVT, which are required by the generated import veneer.

This is not yet a game-ready kernel. Variable imports (which use separate relocation-reference records), TLS, HLE NID implementations, module lifecycle, thread/process services, GXM GPU rendering, audio/input and Android integration remain unsupported. Unresolved strong imports stop linking; unresolved weak function imports are left at their original module stubs. The import patcher never fabricates HLE addresses.

## Stage 8A — Application discovery and metadata validation

- Discovers already-extracted Vita application directories containing sce_sys/param.sfo.
- Parses bounded Vita PARAM.SFO/PSF metadata and validates TITLE, TITLE_ID, CATEGORY, optional APP_VER and BOOT_FILE.
- Uses eboot.bin only when BOOT_FILE is absent; validates canonical paths, rejects traversal/symlink escapes, and checks metadata/executable file limits.
- Does not unpack VPK/PKG archives or infer missing metadata.

See docs/APPLICATION_DISCOVERY_STAGE8A.md.

## Stage 8B — Bounded homebrew game boot pipeline

- Adds a validated boot state machine from application discovery through ELF loading, process bookkeeping, stack allocation, dependency resolution, main-thread creation, optional guest module_start, guest entry execution, exit and checked cleanup.
- Supports a plain ARM ELF32 standalone process image when sce_module_info is absent.
- When SCE module metadata exists, parses imports and resolves them against caller-supplied, already-loaded providers and the verified HLE registry. Missing strong imports stop boot with library/symbol NIDs.
- Runs module initialization and the finite homebrew smoke-test entry using guest ARM CPU instructions, real User memory permissions and registered SVC/HLE dispatch. An instruction budget prevents unbounded test runs.
- Records boot stage, structured error, application identity, module/library/NID context, guest address and rollback status.

See docs/GAME_BOOT_PIPELINE_STAGE8B.md.

The Stage 8B pipeline currently targets a finite homebrew smoke test rather than an indefinite interactive game loop. It supports one active process at a time because all processes still share the existing VirtualMemory; address_space_isolated remains false. System-module bootstrap is not automatic: providers must already be loaded/mapped and supplied by the caller. Module startup arguments/environment, Thumb SVC-to-HLE dispatch, and encrypted retail SELF decryption are not implemented.



## Stage 19 — SCE/SPKG validation and firmware image installer

- Re-audits PUP records and parses the Vita SCE header fields separately: platform, SCE type, key revision, metadata offset, header length and data length.
- Validates the full 0x80-byte SPKG header, including partition type, flags, update version, final/decrypted sizes and multipart fields.
- Adds an injected ISceSpkgDecoder interface. A platform decoder must authenticate/decrypt the SCE metadata and segments, decompress them and return each plaintext partition fragment. No proprietary firmware keys are embedded in the native core.
- Adds a bounded, transactional image assembler for os0, vs0, sa0 and pd0. Fragments are joined in PUP table order, FAT/exFAT boot-sector structures are validated, and the image directory is atomically swapped with rollback.
- Keeps boot and vs0 patch components visible as skipped auxiliary components rather than appending them to a filesystem image.
- Strengthens package replacement by comparing complete source/staged/final inspection summaries and preserving the old copy until final verification passes.
- Adds tests for SCE/SPKG structure, three firmware categories, image assembly, malformed metadata, output size limits and failure preservation.

**Important:** Installer orchestration and FAT/exFAT image validation are tested with a synthetic decoder. A production ISceSpkgDecoder remains necessary for retail firmware: it must implement supported SCE metadata/key-table parsing, AES-CBC/AES-CTR, integrity validation and DEFLATE handling using an authorized key provider. This stage does not claim encrypted retail PUPs are decrypted or usable as live firmware.



## Stage 20 — SCE metadata parser and crypto backend

- Adds bounded parsing for the decrypted SCE metadata structures: 64-byte MetadataInfo handling, 32-byte MetadataHeader, 48-byte MetadataSection records, 16-byte key-vault entries and optional headers.
- Validates section/key counts, arithmetic and ranges, segment indexes, hash/encryption/compression identifiers and key/IV indexes before the decoder accesses any segment.
- Resolves metadata AES-256 key material through an injected ISceMetadataKeyProvider keyed by SCE type, key revision and package firmware version. No firmware key is embedded in this repository.
- Decrypts MetadataInfo with AES-256-CBC and the metadata body with AES-128-CBC (both no-padding), checks MetadataInfo zero-padding, then handles AES-128-CTR segment payloads.
- Adds bounded streaming DEFLATE extraction. Compressed intermediate data is staged to a temporary file; large decoded segments are not accumulated in memory.
- Adds an optional OpenSSL crypto adapter. Host builds use it when OpenSSL Crypto is found; Android builds must explicitly supply an OpenSSL-compatible Crypto library to enable it. The core still builds with a custom injected crypto backend when OpenSSL is absent.
- Explicitly rejects HMAC-protected sections pending a fully verified digest layout/validation implementation, instead of silently accepting data without integrity verification.
- Adds metadata parser, key-provider, segment decoder, DEFLATE and OpenSSL AES known-answer tests.

**Important:** The parser and crypto/segment pipeline are implemented, but no Sony firmware keys are distributed. A user-provided/authorized key provider is still required for retail firmware. HMAC-protected sections, full signature authentication, all firmware key revisions, complete SPKG multipart semantics, filesystem extraction and firmware module registration remain future stages.


## Stage 21 — SPKG integrity boundaries, multipart assembly and authorized key table

- Re-reads and compares every field in the full 0x80-byte SPKG header when decoding, rejecting a stale or changed SPKG header as well as a changed SCE header.
- Validates the SPKG package-data window and requires every decrypted metadata segment to remain inside it rather than anywhere in the containing PUP entry.
- Groups filesystem partitions and verifies multipart count, common version/final size, contiguous zero-based part indexes, and overflow-safe decrypted-size totals before staging.
- Sorts multipart fragments by their declared SPKG part index and verifies the fully assembled/decompressed image size against final_size before installation. It keeps decrypted_size distinct from final_size because they describe different processing stages.
- Strengthens import/source verification by comparing all SCE and SPKG fields rather than only a small subset.
- Adds SceMetadataKeyTableProvider, a fail-closed in-memory adapter for user-authorized key material with exact SCE type/revision/version matching, overlapping-record rejection and secret-buffer clearing on destruction.
- Adds synthetic tests for multipart ordering and failures, live SPKG-header comparison, package-data bounds and metadata key-table rules.

**Important:** The key-table adapter contains no Sony keys and does not implement Android Keystore or a key-import screen. HMAC-protected sections and full SCE/SPKG signature verification remain unsupported; they are not silently accepted. Multipart size/ordering rules are tested with synthetic fixtures and still require validation against actual authorized retail multipart PUP samples. Passing CI does not establish retail firmware bootability or game compatibility. See docs/SPKG_INTEGRITY_KEY_PROVIDER_STAGE21.md.


## Stage 22 — Raw PUP entry extraction and integrity boundaries

- Preserves every PUP table entry in the inspector result, including non-partition and auxiliary records.
- Rejects overlapping entry byte ranges before they can be inspected or exported.
- Adds a transactional raw-entry exporter with generated index/ID filenames, source/table rechecks, per-entry and aggregate limits, 64 KiB streaming copies, CRC32 copy verification and a manifest.
- Protects an existing export directory until all output files pass verification and rejects destinations that contain or would replace the source PUP.
- Classifies the two SCE metadata signature algorithm identifiers documented by the reference structures (ECDSA160 = 1 and RSA2048 = 5); unknown algorithms fail closed.

**Important:** CRC32 is not a cryptographic signature. This stage exports raw PUP entries only; it does not decrypt them, verify Sony signatures, authenticate HMAC-protected segments or extract the FAT/exFAT directory trees. Signature algorithm recognition is not signature verification. Retail firmware authentication remains incomplete pending a verified signed-byte layout, signature location and trusted key source. See [docs/PUP_ENTRY_EXTRACTION_STAGE22.md](docs/PUP_ENTRY_EXTRACTION_STAGE22.md).
