# AVE422: reconstruction and command safety checkpoint

See the [6070 sizing and PTL follow-up](AVE422-6070-sizing.md) for patch 0003.

Baseline: Omarchy kernel `eca8056e8a78978193a197bb995d86b31b1ff362` plus
`0001-ave-prepare-linear-422-input.patch` (PR #1, commit `900e34e`).
Target firmware: M1 Max 6070.11.1, TEXT CRC `65d16c38`.

## Evidence

Reference research: [aquarat/apple-m-series-ave-driver at b564678](https://github.com/aquarat/apple-m-series-ave-driver/tree/b564678b2725d74472dd9bf0c3fefa90c04f452c).

- [Frame-size formulas](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/14-frame-size-formulas.md): linear 4:2:2 geometry is documented, but internal reconstruction allocation is a separate calculation.
- [Surface layout](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/15-surface-layout.md): compressed input surfaces are distinct from firmware-owned reconstruction surfaces; the 13.5 compressed input path is not fully decoded.
- [Encode surface set](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/16-encode-surface-set.md): the published 4:2:2 chroma bytes-per-macroblock formula describes an uncompressed reconstruction path, not the required compressed 6070 HEVC path.
- [13.5 frame/RC/surfaces](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/47-abi-13.5-frame-rc-surfaces.md): confirms separate reconstruction addresses, per-surface sizes and alignment requirements, but does not establish compressed 10-bit 4:2:2 tile geometry.

The macOS hardware encoding results establish the silicon's capability, not
qualification of the older Linux firmware ABI.

## Patch 0002

Reject `chroma_422` at session allocation and Start/Process command generation
until the firmware reconstruction mode is qualified. Check both logical size
and mapped allocation extent for every 6070 reconstruction buffer before
publishing reconstruction addresses. Leave the existing 4:2:0 layout formula
and advertised formats unchanged. No new firmware writes or UAPI modes.

Host-only targeted verification: compile the actual allocator and builders
using the existing fake DMA/IPC harness with AddressSanitizer and UBSan. The
new `--ave422-guard` case passes: unsupported sessions cause no allocation or
command writes; short logical or mapped reconstruction buffers are rejected;
a correctly sized existing 4:2:0 allocation passes Start validation. During
initial test development ASan identified that the existing harness's static
wire array is smaller than a 6070 HEVC Start image; the new case uses a separate
buffer sized from the actual ABI. No full regression matrix, kernel build,
firmware execution, or hardware test was performed.

## Next implementation gate

Recover the 6070 HEVC 10-bit 4:2:2 internal reconstruction size formula, the
four region offsets, and any chroma-dependent scratch sizes. Verify the exact
firmware identity and distinguish observed values from inferred calculations.
Review the HEVC Range Extensions VPS/SPS profile/compatibility and constraint
fields, depth and crop units. Record the relevant source functions and evidence
before changing the gate. Avoid using a newer-firmware offset or doubling the
4:2:0 chroma allocation without support. No live hardware probing is needed
for this stage.

AI-assisted development: ChatGPT (OpenAI).
