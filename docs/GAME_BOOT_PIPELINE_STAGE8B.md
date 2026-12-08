# Stage 8B — Game boot state machine and guest execution

## Implemented flow

The pipeline connects extracted application discovery, executable loading, process bookkeeping, stack allocation, optional SCE module metadata/import resolution, main-thread creation, optional guest module_start, guest entry execution and process exit.

The supported happy path in the synthetic integration fixture is:

1. Parse sce_sys/param.sfo and select eboot.bin.
2. Load a plain ARM ELF32 ET_EXEC with checked PT_LOAD mapping and BSS.
3. Create a process record and a User RW main stack.
4. Register a synthetic test HLE service before boot.
5. Execute guest ARM code, call the registered SVC handler and return through a guest LR sentinel.
6. Capture guest R0 as process exit code and release stack/image mappings.

SCE module_start, when present in parsed module metadata, is invoked through a temporary Armv7Cpu running guest instructions with the same memory, HLE registry, thread/process identity and stack. It is not replaced by a host callback.

## Important boundaries

- VirtualMemory remains global and shared. The pipeline is single-process-at-a-time and records address_space_isolated=false.
- No automatic firmware/system-module discovery or load order exists yet. Caller-provided providers must already be loaded/mapped. Strong missing imports stop boot and report library and symbol NIDs. Pre-registered verified HLE functions may satisfy function imports.
- The minimal module_start invocation currently passes zero for both argument registers; no Vita process argument/environment block has been implemented.
- Thumb instructions can execute if supported by the existing interpreter, but the current HLE dispatcher only handles ARM SVC stubs. Thumb SVC-to-HLE mapping is not claimed.
- Encrypted retail SELF content is rejected as unsupported encrypted content. No decryption is attempted.
- The raw ELF integration test uses synthetic ARM instructions and a synthetic HLE registration; it is not a retail firmware or commercial game test.
- No GXM renderer, visual output, audio or Android frontend work is included.

## Additional execution boundaries

- The guest runner is deliberately bounded by an instruction budget and a return sentinel. It proves finite guest startup/exit for test homebrew; it is not yet a perpetual frame/game scheduler for commercial titles.
- The process record keeps a historical main-thread ID after the actual thread context has been destroyed during successful cleanup.
- The returned boot result reports the guest main-thread identity separately from the cleaned-up thread handle.
- The integration fixture uses ARM A32 instructions and a synthetic registered HLE service. It does not validate real retail firmware import tables.

## Diagnostics and rollback

Every boot stage is recorded. Failures include stage/error/message and optional module, library/NID and guest address. The loader now exposes checked cleanup; a failed unmap or physical-pool release remains owned and is reported rather than being marked clean. Boot rollback releases thread, stack and image resources and records completion state.
