# Stage 22 — Raw PUP entry extraction and integrity boundaries

## Raw SCEUF entry inventory

PupPackageInspector now preserves a record for every 0x20-byte PUP table entry, including auxiliary records that are not SCE/SPKG partitions. This makes the original update contents inspectable instead of silently discarding them after partition classification.

Every entry is checked against the end of the PUP header/table and the source file size. The complete set of entry byte ranges is sorted and checked for overlap; duplicate, nested or partially intersecting ranges are rejected before they can be exported.

## Transactional raw entry export

PupEntryExtractor exports the exact byte range of each validated entry to a generated name containing only the table index and numeric entry ID. It never uses untrusted PUP data as a filesystem path. Export has per-entry and total-size limits, verifies that the table record has not changed since inspection, streams data in 64 KiB chunks, and compares a staged-file CRC32 with the CRC32 computed while reading the source.

All files and a manifest are written to a sibling staging directory. The previous destination is preserved until every entry has been copied, flushed and checked; the final directory is swapped with rollback on failure. A destination that contains or would replace the source PUP is rejected.

CRC32 here is a copy-integrity check only. It detects many accidental copy/write corruptions but is not cryptographic authentication and does not establish Sony provenance or authenticity. Raw export does not decrypt SCE/SPKG content.

## SCE signature algorithm classification

The metadata parser now recognizes only the published SCE signature type identifiers ECDSA160 (1) and RSA2048 (5), as used by the SCE metadata structure definitions. Unknown values are rejected instead of being passed through as untyped integers.

This is algorithm classification, not signature verification. The exact signed-byte construction, signature storage location and firmware trust anchors required for retail SPKG authentication are not yet implemented in this repository. The decoder therefore does not claim that a decrypted metadata block or raw PUP entry is Sony-authenticated. HMAC-protected segment sections continue to fail closed because their expected-digest mapping and authenticated byte range are not established here.

## Test coverage

Tests cover full raw-entry inventory, overlapping range rejection, deterministic safe names, byte-for-byte raw export, manifest content, configured size limits, destination/source conflict rejection and known/unknown signature algorithm identifiers. The native and sanitizer CI suites also continue to cover all Stage 19–21 installer, metadata and crypto tests.

Synthetic PUP fixtures demonstrate the implemented extraction and parser behavior only. No retail PUP, production firmware key set, signature trust anchor, Android APK or commercial game has been validated by this stage.
