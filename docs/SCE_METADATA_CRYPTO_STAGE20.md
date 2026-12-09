# Stage 20 — SCE metadata parser and crypto backend

## Stage 20 scope

This stage implements the SCE metadata boundary required by the Stage 19 PUP/SPKG installer. It does not replace the PUP inspector, image assembler, ARM CPU, ELF loader, kernel/HLE runtime or GXM foundation.

## Binary metadata model

The parser works on the metadata body after its encryption layer has been removed and reads explicit little-endian fields:

| Structure | Size | Contents |
|---|---:|---|
| MetadataInfo | 64 bytes | AES-128 segment key, reserved padding, IV, reserved padding |
| MetadataHeader | 32 bytes | signature length/type, section count, key count, optional-header size |
| MetadataSection | 48 bytes | segment offset/size, segment index, hash/encryption/compression types and key indexes |
| Key vault entry | 16 bytes | one segment key or IV |

The SCE metadata parser bounds the section table, key vault and optional-header spans before allocating vectors. Every section range is validated against the containing SPKG entry. Unknown algorithm identifiers and invalid key/IV indexes are rejected.

## Metadata decrypt sequence

1. Read only the SCE header and the bounded metadata region at metadata_offset + 0x30.
2. Resolve a 32-byte AES-256 metadata key and 16-byte IV from ISceMetadataKeyProvider, using the SCE type, key revision and SPKG update version.
3. Decrypt the 64-byte MetadataInfo with AES-256-CBC without PKCS padding.
4. Verify both 16-byte MetadataInfo reserved/padding regions are zero.
5. Use its embedded 16-byte key and IV to decrypt the remaining metadata body with AES-128-CBC without padding.
6. Parse MetadataHeader, MetadataSection entries, key-vault entries and optional headers.
7. For AES-128-CTR sections, validate and resolve the referenced 16-byte key and IV from the parsed vault.
8. Decrypt each segment in its declared segment-index order. DEFLATE segments use a bounded streaming inflater.

## Crypto provider design

ISceMetadataKeyProvider is the sole source of metadata AES-256 key material. It must return a key only for an exact supported firmware/SCE-key revision. The repository includes no Sony key material.

ISceCryptoBackend is the narrow algorithm boundary. OpenSslSceCryptoBackend is compiled only when CMake finds OpenSSL Crypto. The implementation provides no-padding AES-256-CBC, AES-128-CBC and chunked AES-128-CTR. Android toolchains must provide and link an OpenSSL-compatible Crypto build themselves. When OpenSSL is not available, a platform can supply a different implementation through the same interface.

## Integrity policy

Metadata hash identifiers and key indexes are parsed and validated. HMAC-protected sections are deliberately refused by the segment decoder because this stage does not yet implement a verified mapping from each section's metadata to its expected digest bytes. This avoids treating a section as authenticated when no digest check was performed. Signature verification is also not implemented here.

## Streaming and memory behavior

Metadata allocation is capped by SceSpkgDecodeLimits::maximum_metadata_size. Segment ciphertext and AES-CTR output are processed in 64 KiB chunks by the OpenSSL backend. DEFLATE input is first staged to a temporary file and inflated in bounded chunks. maximum_compressed_segment_size and maximum_decompressed_segment_size restrict per-segment resource usage; Stage 19 applies its own total partition output limit while writing the assembled image.

## Tests and remaining work

The native tests cover metadata table/key-vault bounds, invalid section ranges and key indexes, unsupported algorithms, key-provider failures, malformed MetadataInfo padding, AES-CTR segment flow, DEFLATE, changed SCE headers and AES known-answer vectors when OpenSSL is available.

Remaining work includes HMAC verification, SCE/SPKG signature authentication, a production authorized key provider for supported firmware revisions, multipart package final-size reconciliation, full FAT/exFAT extraction and verified firmware module/HLE registration. Synthetic decoder tests and NIST AES vectors do not prove retail firmware compatibility.


## Stage 21 follow-up

Stage 21 adds live SPKG-header revalidation, data-window bounds, strict multipart sequence/order and declared-size reconciliation, plus a fail-closed in-memory metadata key-table adapter. See [SPKG_INTEGRITY_KEY_PROVIDER_STAGE21.md](SPKG_INTEGRITY_KEY_PROVIDER_STAGE21.md). HMAC digest verification and full SCE/SPKG signatures remain intentionally unsupported until their byte-level validation rules are verified.
