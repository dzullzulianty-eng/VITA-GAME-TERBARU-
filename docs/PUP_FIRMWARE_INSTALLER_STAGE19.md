# Stage 19 — SCE/SPKG validation and firmware image installer

## Audit findings from Stage 18

The previous stage correctly separated os0/vs0, pd0 and sa0 by reading the SPKG package-type field at SCE header_length + 4. However, its record model called this value a metadata offset, it did not inspect the complete 128-byte SPKG header, and it treated the SCE bytes at offset 8 as an undifferentiated flags field. The package replacement path also deleted the old backup before final verification of the newly installed copy.

Stage 19 corrects these issues and extends the firmware pipeline without changing CPU, loader, HLE or GPU foundations.

## PUP, SCE and SPKG parsing

The inspector validates:
- PUP SCEUF signature, fixed header, entry count, complete table and every entry range.
- SCE magic/version, Vita platform identifier, SPKG SCE type, key revision, metadata offset, header length and data length.
- The full 0x80-byte SPKG header: partition package type, flags, update version, final size, decrypted size, multipart index and multipart count.
- Safe offsets and size bounds before a decoder receives any entry.

Recognized filesystem partitions are os0 (0x01), vs0 (0x0A), sa0 (0x17) and pd0 (0x18). Boot (0x09) and vs0_tar_patch (0x16) remain auxiliary components and are not appended to filesystem images.

## Decoder boundary

ISceSpkgDecoder is the explicit boundary between PUP orchestration and the SCE cryptography layer. For every validated SPKG entry, a production implementation must:
1. Read and validate the SCE metadata region.
2. Resolve the metadata key and IV through an authorized key provider using SCE type, key revision and firmware version.
3. Decrypt and validate the metadata information and section/key tables.
4. Decrypt the declared segment data using the algorithms indicated by the metadata.
5. Decompress DEFLATE segments and return the plaintext partition fragment in the correct PUP record order.
6. Reject unknown key revisions, invalid key/IV indices, unsupported algorithms and integrity failures.

The repository intentionally ships no Sony firmware keys. The native tests use a synthetic decoder to exercise the installer contract only.

## Image assembly and transaction

Decoded fragments for one filesystem partition are concatenated in PUP record-table order. The output size is checked before every write against FirmwareInstallConfig::maximum_partition_size.

Before installing, pd0 must pass structural exFAT boot-sector checks. os0, vs0 and sa0 must pass FAT boot-signature and BPB geometry checks. These are structural checks only; they are not a full FAT/exFAT consistency scan.

All output is prepared in a sibling staging directory. A firmware manifest is written before swapping. The old image directory is preserved until the staging directory has been renamed into place. Failed swaps attempt to restore the old directory, and rollback errors are surfaced.

## Remaining work

- Implement a real platform crypto backend and metadata/key-table parser for supported firmware revisions.
- Add robust signature/hash verification and correct behavior for all supported key revisions.
- Implement FAT16 and exFAT extraction into the emulator's Vita filesystem directories.
- Apply vs0_tar_patch and install boot components in their proper locations.
- Build a firmware module inventory and register verified exports with SceModuleManager and HLE providers.
- Connect Android Storage Access Framework selection and firmware status UI.
- Validate user-owned firmware packages from multiple firmware versions.

Passing synthetic-decoder tests verifies parsing bounds, image assembly order, basic boot-sector checks and transaction behavior. It does not prove that encrypted retail PUP packages can be decrypted, extracted or booted.
