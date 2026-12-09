# VITA BRU — Stage 13: ZIP/VPK archive import and boot handoff

## Scope

Stage 13 provides a bounded archive-import path for already-readable Vita application directories stored in classic ZIP containers, including VPK files that use the ZIP container format. It connects archive import to the existing application discovery and game boot pipeline.

This is not a retail PKG installer, a SELF decryptor, a signature verifier, or a compatibility implementation for commercial titles.

## Import flow

1. Open a regular archive file and enforce the compressed archive size limit.
2. Locate and validate the classic ZIP end-of-central-directory record.
3. Parse the central directory and validate entry count, field ranges, flags, compression methods, sizes, paths, extra fields, file types and duplicate names.
4. Validate each local file header against the corresponding central-directory entry.
5. Reject overlapping local records and payload ranges that intrude into the central directory.
6. Stream stored or raw-DEFLATE content to a unique staging directory; calculate CRC-32 and verify the exact uncompressed size for each file.
7. Search for exactly one sce_sys/param.sfo candidate and validate the application through Stage 8A.
8. Atomically rename the staging directory to installation_root/TITLE_ID. Existing installations are not overwritten.
9. GameBootPipeline::boot_archive passes the installed application directory into the existing boot pipeline.

The extracted package remains installed if guest boot subsequently fails; users can inspect diagnostics and retry without needing to unpack the archive again.

## Security and resource limits

- Path validation rejects absolute paths, drive prefixes, backslashes, empty components, dot components, parent traversal, control characters and invalid UTF-8.
- Symlinks and non-regular Unix special files are rejected.
- Duplicate and ASCII case-colliding entry paths are rejected.
- Encrypted/masked entries and unsupported general-purpose flags are rejected.
- Only compression methods 0 (stored) and 8 (raw DEFLATE) are supported.
- CRC-32, declared compressed/uncompressed sizes, local header metadata and data descriptors are checked.
- Overlapping local ZIP records and payloads crossing into the central directory are rejected.
- Defaults cap the archive at 4 GiB, total extracted data at 8 GiB, each extracted file at 2 GiB, entry count at 100,000, path length at 1,024 bytes and compression ratio at 1,000:1.
- Extraction occurs in a unique staging directory. Any validation or write failure removes the staging directory. The final TITLE_ID destination is not replaced.

## Explicit format limitations

- ZIP64 is not implemented. This reader handles classic ZIP 32-bit size/offset fields only.
- Multi-disk archives, self-extracting ZIP prefixes, central-directory digital-signature records and compression methods other than stored/DEFLATE are not supported.
- The archive must contain exactly one already-readable application with sce_sys/param.sfo and a valid executable path.
- CRC-32 detects corruption but is not an authenticity/signature check.
- Retail PKG parsing, license/DRM handling, encrypted SELF decryption, package signatures and firmware package bootstrap are not implemented.
- A ZIP file may carry decrypted application files, but that does not make the guest executable, imports, kernel services, graphics or audio compatible.

## Boot pipeline limitations retained

The existing boot pipeline still requires an explicitly configured memory arena and caller-supplied system-module providers/HLE registrations. It only runs a bounded guest entry-to-return smoke test. It does not yet provide an indefinite interactive game loop, complete Vita process isolation, verified firmware NID coverage, a real GXM graphics backend, audio, input, Android/JNI integration or APK packaging.

Consequently, importing a ZIP/VPK and passing the synthetic boot test are not evidence that a retail commercial PS Vita title is playable. Compatibility must be measured with legally obtained, supported test images and per-title execution/rendering tests.

## Regression tests

The archive test target covers nested application discovery, stored and DEFLATE entries, VPK extension handling, no-overwrite behavior, traversal/absolute/drive/backslash path rejection, encrypted entries, unsupported compression, CRC mismatch, duplicate paths, symlinks, compression-ratio limits, ambiguous/missing applications, compressed/expanded size limits and staging cleanup after malformed input. Game boot integration separately verifies the archive-to-existing-boot-pipeline handoff.
