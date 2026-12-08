# VITA BRU — Stage 6C: Kernel runtime foundation

## Implemented

### Memory blocks

KernelMemoryManager allocates from caller-supplied physical and virtual arenas. It reserves both ranges, creates a physical region and installs a small-page mapping. Failure rolls back reservations and mappings. Freeing a block removes the mapping and physical region, then returns both ranges to their allocators.

This is an emulator-owned allocator, not yet a complete Vita memory-block ABI or firmware memory map. The caller must provide valid arena ranges and permissions.

### Process records

KernelProcessTable tracks process IDs, names, main module IDs and Created/Running/Exited/Faulted state. It is bookkeeping only: processes still share the same VirtualMemory object. Per-process page tables, address-space isolation, credentials, process parameters and firmware startup context are not implemented.

### Guest thread contexts

KernelThreadManager owns one ARMv7 CPU context per guest thread, verifies the entry instruction and stack bounds using User permissions, and provides create/suspend/resume/terminate and instruction stepping. The first scheduler is cooperative and prioritizes lower numeric priority values before round-robin selection within a priority.

Supervisor calls are offered to the explicit HLE registry. An unregistered SVC or other guest exception marks the thread Faulted. There is no preemption, time slicing by cycles, asynchronous interrupt delivery, blocking wait queue, thread-local storage or context-switch assembly.

### Synchronization state machines

The runtime provides non-blocking mutex, semaphore and event-flag state transitions. A contended wait returns WouldBlock; it does not park a guest thread. Timeouts, callback waits, priority inheritance, wake-up queues and cancellation are deferred until the scheduler supports blocked threads.

### Module manager

SceModuleManager coordinates the current executable loader, SCE metadata parser, loaded-provider resolver and transactional import patcher. It retains provider dependencies and refuses to unload a provider still referenced by another loaded module. Library images with no module_start can remain loaded as providers.

Module start/stop is delegated to a caller-supplied guest entry invoker. That callback is an integration seam, not an implementation of Vita module-entry execution. File-system mounting, VPK/PKG installation, SELF decryption, firmware module discovery, module arguments and process creation from an application package remain out of scope.

## Required next work

1. Add per-process virtual address spaces and user/kernel permission isolation.
2. Connect the scheduler to blocking mutex/semaphore/event-flag waits, timeouts, callbacks and interrupts.
3. Implement verified kernel HLE services with documented NIDs and exact ARM ABI behavior.
4. Integrate a guest-call trampoline for module_start/module_stop and process entry.
5. Add system-module loading order, firmware module exports, module refcounts and unload rollback tests.
6. Only after kernel/process startup is reliable, implement the Vita GXM command processor, render targets, shaders, textures and Android GPU backend.

Stage 6C does not contain a GXM renderer. It cannot solve a black screen caused by missing GPU command processing, shader translation or framebuffer presentation.
