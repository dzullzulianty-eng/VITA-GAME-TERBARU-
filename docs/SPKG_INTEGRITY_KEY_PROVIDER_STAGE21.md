# Stage 21 — SPKG integrity boundaries, multipart reconciliation and key-table provider

## Scope

Stage 21 strengthens the Stage 19/20 firmware pipeline without replacing the PUP inspector, SCE metadata decoder, native emulator core or injected crypto boundary.

## SPKG revalidation and data geometry

The decoder re-reads the complete 0x80-byte SPKG header from the source PUP when a partition is decoded. The live values are compared with every SPKG field cached by PUP inspection: package type, flags, update version, final/decrypted sizes, package offset/size and multipart index/count. This complements the existing SCE-header stale-data check.

The inspector validates that the SPKG package-data window starts after the SCE header and SPKG header, has a non-zero size, and stays inside the containing PUP entry. After metadata decryption, each segment must lie wholly inside that declared package-data window. This prevents otherwise in-range metadata offsets from pointing into the SCE/SPKG headers or unrelated entry bytes.

## Multipart assembly

Filesystem partition parts are grouped by partition type and checked before staging output. The installer requires consistent update version, final size and part count; indexes must form the exact sequence from zero with no duplicates or gaps. A zero part count is treated as legacy single-part metadata only when there is exactly one part with index zero.

The parts are decoded in declared SPKG part-index order, not in PUP table order. The sum of decoded/decompressed fragments must equal final_size and remain within the configured partition limit. The installer deliberately does not compare an emitted decompressed fragment with decrypted_size: the reverse-engineered format notes distinguish final (decompressed) size from decrypted size, so those fields represent different processing stages. Any final-size mismatch aborts staging and preserves the previous installed image directory.

The multipart index/order checks are covered by synthetic fixtures. The final decompressed-size contract is not yet validated against a set of retail multipart firmware PUPs.

## Authorized in-memory metadata key table

SceMetadataKeyTableProvider is a concrete, fail-closed implementation of ISceMetadataKeyProvider. The application supplies records containing SCE type, key revision, inclusive system-version bounds and AES-256 key/IV material. Resolution requires exactly one matching record. Missing keys, malformed version ranges and overlapping matching records fail closed.

The table is in-memory only. It does not embed, distribute, download or persist Sony firmware keys. The application is responsible for obtaining key material through a source the user is authorized to use and for protecting its lifetime. The provider zeroes its owned AES key/IV buffers when destroyed. Android Keystore integration and a secure import UX are not part of this stage.

## Integrity policy

HMAC-SHA1/HMAC-SHA256 sections continue to be rejected by the segment decoder. The metadata section format exposes a hash type and key index, but this implementation does not yet have a verified mapping from those fields to the expected digest bytes and exact authenticated input range for all supported SPKG forms. Guessing a digest location or accepting a section without checking it would create false integrity assurance.

Full SCE/SPKG signature authentication is also not implemented. AES decryption and structural consistency are not substitutes for authenticity verification.

## Tests

New tests cover in-memory key-table exact matching, inclusive version boundaries, missing revisions/versions, overlapping and invalid key ranges, stale SPKG header rejection, package-data segment bounds, multipart index ordering, duplicate/gap rejection, and decrypted-size/final-size reconciliation. The existing parser, crypto known-answer, DEFLATE, PUP transaction and sanitizer suites remain part of CI.

Format note: the [Vita Developer Wiki PUP format page](https://www.psdevwiki.com/vita/PUP) describes final_size as the final decompressed size and lists decrypted_size as a separate field. This implementation keeps those fields distinct and does not infer that their values must be equal.

Synthetic fixtures verify the stated contracts only. They do not prove retail PUP decryption, full firmware installation, bootability or commercial game compatibility.
