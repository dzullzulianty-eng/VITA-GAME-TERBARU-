# Stage 6E — Kernel/HLE integration and verified system services

## Implemented in this increment

- Integrates the Stage 6D HLE call context on top of Stage 7A while retaining stricter guest-stack validation, module-entry checks, priority scheduling, and fail-closed callback handling.
- Passes the current guest thread ID and process ID into HLE callbacks.
- Exposes the banked User/System register view needed to read stack arguments after ARM SVC entry.
- Stages 32-bit and 64-bit return values. CPU registers are updated only after a callback completes successfully.
- Adds a firmware-scoped system-module provider with explicit function/variable symbol-kind metadata.
- Requires importable library flags before installing an HLE provider, matching the import resolver's rule.
- Exposes a borrowed parsed module image while the module remains loaded.
- Adds regression tests for firmware/module identity, importable export gating, thread/process context, User-SP stack arguments, and callback failure atomicity.

## Verified catalogue status

The catalogue remains limited to one previously verified firmware 3.60 entry:

- Module: SceLibKernel, module NID 0xF9C9C52F
- Library: SceLibKernel, library NID 0xCAE9ACE6
- Function: sceKernelGetThreadId, NID 0x0FB972F9
- Implemented ABI subset: no arguments, signed 32-bit result in R0

The provider compares this record with the parsed export table of the loaded system module. It does not synthesize a guest address. No other firmware profile or NID is claimed verified.

## Remaining work — not implemented here

1. Firmware discovery/bootstrap and automatic loading of required system modules in dependency order.
2. Registry scoping by firmware/module identity, transactional batch registration, unregister, reference counting, and provider cleanup on module unload.
3. Full AAPCS32 support including Thumb SVC mapping, VFP/hard-float, 64-bit argument alignment, aggregate arguments, callbacks, and unwind semantics.
4. Real HLE implementations for thread, process, mutex, semaphore, event, memory-block, module-lifecycle, time, sleep, and yield services.
5. Process-owned virtual address spaces backed by shared physical memory, MMU/TLB behavior, and shared mappings.
6. Thread Blocked/Waiting states, wait queues, timeout, wakeup, sleep/yield, timer preemption, and priority inheritance.
7. Process/thread resource ownership and cleanup for memory blocks, synchronization objects, and modules.
8. Firmware NID catalogue expansion only after each module, library, version, symbol kind, NID, ABI, and source has been independently verified.
9. Retail firmware and guest executable integration testing.

## Validation boundary

Tests use synthetic module metadata and mapped guest memory. They verify the host-side integration paths only; they do not prove that retail firmware loads or commercial games boot.
