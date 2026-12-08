# VITA BRU — Stage 2: Physical and Virtual Memory

## Goal

Stage 2 extends the Stage 1 GuestMemory contract with separate physical backing and process virtual-address mappings. It is directly usable by Armv7Cpu while preserving the older flat AddressSpace test implementation.

## Implemented layers

### Physical memory

PhysicalMemory owns explicitly configured physical memory regions. Each region records its base, byte length, kind (main RAM, VRAM, scratch RAM, or device memory), access permissions, and optional name. Regions cannot overlap or exceed the 32-bit physical address space. Host backing bytes are allocated only when the caller explicitly adds a region; no guessed Vita RAM capacity is eagerly allocated.

### Virtual memory

VirtualMemory maps guest virtual ranges to backed physical ranges. A mapping validates alignment, 32-bit overflow, physical backing, physical access rights, and overlap before publishing any mapping entries. Map/unmap/protect updates use copy-then-swap to avoid partially changing the table if host allocation fails.

Software mapping granularities include 4 KiB, 64 KiB, 1 MiB, and 16 MiB. These match ARM short-descriptor size classes, but this stage does not emulate CP15 descriptor bits, hardware TLB behavior, page-table walks, cache attributes, domains, or ASIDs.

The translate operation reports the physical address, mapping base/size, physical memory kind, and permissions. The CPU's current ARM mode is forwarded as User or Kernel privilege so user-mode instructions cannot access privileged-only mappings.

### Permissions and fault behavior

- Read, write, and execute rights are checked independently at both virtual and physical layers.
- User mappings must explicitly set user_accessible; kernel-only mappings reject User-mode fetches and data accesses.
- Unmapped virtual addresses, virtual permission failures, user privilege failures, physical backing failures, physical permission failures, and 32-bit address overflow have distinct MemoryFaultReason values.
- 16-bit and 32-bit virtual accesses validate every byte before returning a value or writing any byte. A cross-page store cannot partially modify the first page when a later page rejects access.
- Partial unmap/protect operations that split a large mapping entry are rejected. The requested range must contain complete contiguous mapping entries.

### Virtual address allocator

VirtualAddressAllocator provides first-fit virtual-range reservations with power-of-two alignment, release, free-byte accounting, and adjacent-range coalescing. It only reserves virtual addresses; it does not allocate physical pages or install mappings. It is a foundation for future Vita kernel memory-block services, not those services themselves.

## Vita-specific reference data and limits

The public Vita Developer wiki lists physical VRAM at 0x20000000–0x27FFFFFF and shared DRAM beginning at 0x40200000 for retail firmware 3.52+. It also lists other physical windows. The repository records the VRAM base/size and shared-DRAM start as reference constants, but does not automatically allocate these ranges or assume their full capacity is available on every firmware/device.

The same public page explicitly marks its virtual mapping section as missing. For this reason, Stage 2 does not invent a complete Vita process virtual-address map or hard-code a retail/devkit RAM capacity. Future loader and kernel work must supply process-specific mappings and allocation policy using stronger evidence.

## CPU integration

Stage 1's CPU keeps its GuestMemory dependency. Stage 2 adds privilege-aware access overloads while preserving the original AddressSpace class for older tests. Armv7Cpu now passes its current privilege on instruction fetches, loads, and stores. The CPU-memory integration tests exercise a user-mode MOV/STR/LDR sequence, a privileged-only fetch fault, and a store to a read-only mapping.

## Not implemented yet

- CP15 system-control registers and exact Cortex-A9 MMU control behavior.
- Hardware page-table descriptor formats, TLB, ASID, domain/access-flag behavior, page-table walks and TLB invalidation.
- Firmware-accurate process virtual address partitions, secure-memory policy, and device MMIO handlers.
- CPU/GPU cache-coherency and cacheability attributes; GPU-visible shared-memory synchronization.
- Demand paging, swap, guard pages, kernel memory-block syscalls, and per-process memory accounting.
- Physical page allocator/free-list, DMA mapping and the real SGX543 memory interface.
- Internal locking for concurrent CPU/GPU access. PhysicalMemory and VirtualMemory are currently single-emulation-thread components; perform map/unmap/protect/remove operations while guest execution is paused until Stage 5 adds explicit shared-memory synchronization.

Do not interpret Stage 2 tests as evidence that commercial games boot. It supplies memory backing and mapping primitives required before loader, kernel/HLE, and GPU integration.

## Validation

Build with CMake 3.22+ and a C++20 compiler. Run CMake configure, build, then CTest to execute both the ARMv7 and memory targets.

The virtual-memory tests cover physical region bounds/overlap, permissions, 4/64 KiB and 1/16 MiB mappings, aliasing, virtual map overlap, range protection/unmap, cross-page access, atomic store validation, address overflow, and allocator fragmentation/coalescing. The integration tests run the Stage 1 ARM interpreter against VirtualMemory.


## Public reference

- Vita Developer wiki, Memory Mapping: https://www.psdevwiki.com/vita/Memory_Mapping (physical VRAM and shared-DRAM windows; the page marks the virtual mapping section as missing).
