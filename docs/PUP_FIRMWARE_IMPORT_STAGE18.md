# Stage 18 — PUP firmware recognition and safe import

## Goal

Accept the three distinct Vita firmware PUP categories without trusting the download name. Some mirrors distribute every category under the same filename, such as \`PSP2UPDAT.PUP\`; the package contents are the authoritative discriminator.

## Categories

| Package slot | SPKG partition type | Stored slot |
|---|---:|---|
| Main firmware | \`os0\` (0x01), \`boot\` (0x09), \`vs0\` (0x0A), \`vs0_tar_patch\` (0x16) | \`firmware_main.pup\` |
| Pre-installed package | \`pd0\` (0x18) | \`firmware_preinst.pup\` |
| Font package | \`sa0\` (0x17) | \`firmware_font.pup\` |

A package containing partitions from multiple categories is reported as \`CombinedFirmware\`. It is not silently stored in one of the three single-purpose slots.

## Inspection pipeline

1. Require a readable file of at least 0x80 bytes and validate the five-byte \`SCEUF\` signature.
2. Read PUP version, firmware version, build number and entry count using explicit little-endian loads.
3. Bound entry count to 4096 and validate that the full 0x20-byte record table fits in the PUP.
4. Validate each record's 64-bit offset and size without overflowing and require its payload to begin after the table.
5. Skip known non-partition record IDs such as version/license text and updater SELF records.
6. For SCE records, validate SCE magic, version 3, Vita flags \`0x00030040\`, and a bounded SCE metadata/header offset.
7. Read the partition type byte at SCE header length + 4, and classify by actual partition ID.
8. Reject files without one of the three recognized package categories.

The parser reads only the fixed header/table and small SCE metadata locations; it does not allocate a buffer proportional to the PUP file size.

## Import behavior

\`FirmwarePackageStore::import_file\` verifies the source before copying. It copies into a uniquely named staging file, re-runs inspection on that staged copy, then replaces only the canonical slot matching the detected kind. If replacement fails after the previous slot was moved aside, it attempts to restore the previous file.

Callers may provide an expected kind. A mismatch is rejected before any destination file is written. The stored path is returned to the UI/controller so it can display exactly which package was accepted.

Example:

\`\`\`cpp
using namespace vitabru::firmware;

FirmwarePackageStore store(app_data_dir / "firmware" / "packages");
const PupImportResult imported = store.import_file(selected_path);
if (!imported) {
    // Show imported.message and pup_error_name(imported.error).
    return;
}

// imported.inspection.kind tells the UI which slot was detected.
// imported.stored_path is the canonical copy to pass to the installer stage.
\`\`\`

## Deliberate limitations

This stage only recognizes and stores original PUP files. It does **not**:
- decrypt encrypted retail SELF/SPKG segments;
- supply, derive or bypass Sony firmware decryption keys;
- verify Sony signatures or claim package authenticity;
- decompress all package segments;
- rebuild \`os0\`, \`vs0\`, \`pd0\` or \`sa0\` filesystem images;
- unpack FAT/exFAT partitions into the emulator's Vita filesystem;
- register firmware exports or automatically populate the kernel HLE registry.

An imported PUP is therefore *recognized and staged*, not yet installed or active as runtime firmware.

## Test coverage

The native test target covers:
- main, pre-installed and font PUP detection from partition IDs;
- same-named PUP files being stored separately;
- combined-package detection;
- malformed magic, entry table, entry range and metadata offset;
- expected-slot mismatch;
- safe replacement within the same package category.

Tests use synthetic, structurally valid fixtures. They do not prove compatibility with every retail firmware revision or encrypted package variant.
