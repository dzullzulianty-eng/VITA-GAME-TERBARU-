# Stage 8A — Vita application discovery and PARAM.SFO metadata

This stage adds bounded discovery for an already-extracted Vita application directory. It does not unpack VPK/PKG archives.

- Reads the Vita PARAM.SFO/PSF header and 16-byte index records.
- Validates PSF version, index/key/value ranges, entry count, key termination and string encoding.
- Reads TITLE, TITLE_ID, CATEGORY, APP_VER and optional BOOT_FILE.
- Validates TITLE_ID as four ASCII alphanumeric characters followed by five digits.
- Uses eboot.bin only when BOOT_FILE is absent; a declared path is never silently replaced.
- Canonicalizes application root and candidate paths to reject traversal and symlink escapes.
- Checks metadata and executable file sizes before returning the descriptor.

Unknown PSF keys are skipped after record bounds are validated. Unknown formats for required string fields are rejected.

VPK/PKG extraction, SELF decryption, package signature verification, system-module bootstrap, process isolation and guest boot orchestration remain outside this stage.

Tests cover valid metadata, BOOT_FILE, malformed tables, duplicate keys, invalid title ID, path traversal and extracted-directory discovery.
