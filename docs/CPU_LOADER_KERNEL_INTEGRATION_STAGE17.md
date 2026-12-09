# Stage 17 — CPU, loader and kernel integration

## Integration base

This branch is based on `stage12-cpu-d-neon`, not on the small CPU-only branch. This choice preserves the larger, already-tested runtime and avoids replacing the VFPv3/NEON implementation with the smaller A32/Thumb-only CPU snapshot.

## CPU execution path

- `Armv7Cpu` retains the Stage 12 register banks, exception state, per-thread vector register backing, FPSCR/FPEXC state and configuration gates.
- `execute_arm` retains the existing A32 core plus VFP and NEON dispatch. The additional A32 decoder is called as a bounded extension and returns no match for instructions it does not own.
- `execute_vfp` remains implemented in `vfp.cpp`; `execute_neon` remains implemented in `neon.cpp`. The D0-D15 VFP view aliases the low half of the shared D0-D31 NEON register file.
- Thumb-2 decoding is separated into `thumb2.cpp`; the pre-existing Thumb-1 decoder remains in `thumb.cpp`. The existing Thumb-2 CLZ T1 case is preserved in the new wide-instruction decoder.
- Unsupported encodings continue through the Undefined Instruction path. They are not converted to NOPs.

## ELF/SELF and dependency boot path

```text
VitaApplicationDiscovery
  -> read eboot.bin
  -> VitaExecutableLoader
       -> ELF32 / Vita SELF container handling
       -> PT_LOAD segment mapping
       -> PT_SCE_RELA relocation application
  -> KernelProcessTable
  -> KernelMemoryManager (main thread stack)
  -> SceModuleLinker::parse (sce_module_info)
  -> SceModuleLinker::resolve_imports
       -> caller-provided module exports
       -> registered HLE registry entries
  -> SceImportPatcher::apply
  -> KernelThreadManager::create
  -> module_start guest invocation
  -> guest entry execution and process exit
  -> transactional resource cleanup
```

The integration is implemented by `GameBootPipeline::boot`. Import resolution and patching are not a separate disconnected demo: they occur between loading the executable and creating/executing the main guest thread.

## NID and HLE resolution boundaries

- Module imports are parsed from the loaded SCE module metadata.
- Function and variable exports from explicitly supplied provider modules can be resolved by NID/library identity.
- Registered HLE handlers can satisfy supported imports and are dispatched through the guest SVC trampoline.
- The verified system-module catalog is deliberately limited. This is not a complete Vita firmware NID database.
- Provider modules are currently caller-supplied and caller-owned in the boot configuration. Automatic firmware extraction/bootstrap and complete dependency discovery are not implemented.

## Process and thread boundaries

- The boot pipeline creates and configures a process record, allocates a main stack, creates a guest thread, dispatches supported HLE calls, records exit/fault state, and rolls resources back on failure.
- CPU architectural state is owned by each `KernelThreadManager` thread record, including VFP/NEON state.
- Process address-space isolation is not yet complete: the current process records and runtime still share the supplied `VirtualMemory` object.
- The scheduler is cooperative. Blocking wait queues, timeouts, priority inheritance, full TLS and the Vita interrupt controller are still incomplete.

## Validation in this branch

The CMake test targets cover CPU, NEON, virtual memory, ELF loader, module linker, import patcher, kernel runtime, system module provider, application discovery, game boot and the new A32/Thumb-2 extension tests. GitHub Actions runs the native CTest suite and a separate ASan/UBSan configuration.

Passing these tests demonstrates only the tested native code paths. It does not establish retail SELF decryption support, complete firmware compatibility, full instruction-set conformance, Android runtime readiness, or commercial-game compatibility.

## Remaining work

1. Add cross-module tests that load two guest modules, resolve their function and variable imports, execute module start/stop in dependency order, and roll back partial failures.
2. Connect `SceModuleManager` lifecycle to the game boot pipeline instead of relying only on the main executable plus caller-preloaded providers.
3. Add a firmware-backed NID catalog with provenance and ABI metadata; do not register guessed NIDs.
4. Implement per-process address spaces and map each process/thread to the correct memory context.
5. Expand A32/Thumb-2/VFPv3/NEON conformance tests using independently verified instruction encodings and reference results.
6. Only after native integration is stable, connect JNI, Android surface lifecycle, GPU presentation and APK packaging.
