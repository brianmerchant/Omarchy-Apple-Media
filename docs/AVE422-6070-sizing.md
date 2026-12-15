# AVE422 on 6070.11.1

Patch 0003 follows patches 0001 and 0002 at publication checkpoint `5910e2f`.
At this checkpoint, the allocator, Start and Process rejected 4:2:2.
See [patch 0004 and the qualification procedure](AVE422-experimental.md) for
the experimental P210 path.

I retrieved two members from Apple's macOS 13.5 build 22G74 restore archive for
offline disassembly. The H13C IM4P and Mac13j kernelcache matched the hashes
published in reference 43. The decoded H13C firmware also matched SHA-256
`fd615e0ba05725c961a074bebf0a2b768c8ed300ff40a5d06e37bdddb18dc0b2`.
CRC-32 over its Mach-O `__TEXT` segment (file offset `0x4000`, length `0xec000`)
was `65d16c38`, matching the T6001 Linux driver constant. [Reference 43](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/43-macos-13.5-firmware.md)

## Compressed reconstruction

**Confirmed by disassembly.** HEVC with reconstruction compression and
DevType 12 reaches the compressed arm of `AVE_CalcBufSizeOfRecon`
(kext `0xfffffe0008ea509c`). The branch at `…ea52ac` halves height only
for `CHROMA_FORMAT == 1`. Chroma formats 1 and 2 both halve width before
forming the chroma pitch and metadata column count. The four outputs and
their summed allocation size are written at `…ea5480–ea54a8`;
`AVE_Client_CalcSurfaceInfo` passes the four output addresses at
`…ec6c0c–ec6c48`. These are the compressed tile data and metadata regions.
The uncompressed sizing in references 16 and 47 provides a separate control. [Reference 16](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/16-encode-surface-set.md) · [Reference 47](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/47-abi-13.5-frame-rc-surfaces.md) · [Reference 66](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/66-ratecontrol-sizing.md)

**Derived formula.** For the driver's macroblock-aligned coded width and height
`W, H`, set `c = ceil(W/32)`, `ry = ceil((H+4)/32)`,
`ruv = ceil((H+4)/16)`. Let `P` round up to a power of two and `A128`
round up to 128 bytes. The chroma pitch and chroma metadata column count
simplify because the coded width is a multiple of 16.

| Region | 10-bit 4:2:2 bytes | Offset from the single-buffer IOVA |
|---|---:|---:|
| Y metadata | `Ym = A128(32 * P(c) * P(ry))` | `0` |
| UV metadata | `UVm = A128(8 * P(c) * P(ruv))` | `Ym` |
| Y data | `Yd = 1280 * c * ry` | `Ym + UVm` |
| UV data | `UVd = A128(640 * c * ruv)` | `Ym + UVm + Yd` |

The offset order follows the single-buffer path of `AVE_CHM_GetFwDPBBuf`
(kext `…eae788–eae7b4`). The firmware's `H265VideoEncoderDPB` constructor
at `0x2e400` independently stores the same Y data and metadata sizes at
DPB offsets `+0x14/+0x18`. The firmware derives UV addresses by adding those
sizes to the corresponding Y bases (`0x2c314–0x2c33c`). The constructor
establishes the Y-to-UV deltas. The kext establishes the UV extents and
the spacing between the data and metadata banks. [Reference 77](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/77-hevc.md) · [Reference 83](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/83-main10.md)

| Visible frame | Y meta / UV meta / Y data / UV data offsets | Logical bytes |
|---|---|---:|
| 640×480 | 0 / 16,384 / 24,576 / 434,176 | 830,976 |
| 1920×1080 (coded 1920×1088) | 0 / 131,072 / 196,608 / 2,884,608 | 5,534,208 |

## Entropy, coded output and scratch

- **Entropy confirmed.** The HEVC arm at `…ea5c0c–ea5c70` indexes
  `0xfffffe000722f204` by `chroma_format - 1`. The table is
  2,304 / 3,072 / 4,608 for 4:2:0 / 4:2:2 / 4:4:4. Ten-bit doubles the
  coefficient. The kext multiplies by `ceil(W/32)` and either four or
  `ceil(H/64)` rows. Patch 0003 takes the larger row count for each 6070
  HEVC channel. At 640×480 this is 983,040 bytes per 10-bit 4:2:2 channel.
  [Reference 83](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/83-main10.md)
- **Coded-data base confirmed.** `…ea4d58` aligns HEVC width to 32 and uses
  visible height. It starts from the 8-bit 4:2:0 frame bytes, applies
  5/4 for 10-bit, then multiplies by 1.5 through 921,600 visible pixels
  or 1.2 above that threshold (`…ea4dec–ea4e34`). The default-path kext
  clamps to the 460,800-byte floor subject to its twice-base ceiling,
  then rounds to 4 KiB. There are separate RC, HEIF and override paths.
  The patch implements the base with integer arithmetic and retains the
  driver's capacity policy. TranscodedData follows the coded capacity
  at half size rounded to 4 KiB. [Reference 18](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/18-coded-data-sizing.md) · [Reference 47](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/47-abi-13.5-frame-rc-surfaces.md)
- **Scratch sizing confirmed at the kext boundary.** Colocated, LowResResult,
  SrcNeighborInfo/Pixel/Data/FwData, MBInputCtrl and SliceHeader have
  no chroma or bit-depth parameter. LowResRef does take a chroma argument
  (`…ea560c`), but the DevType 12 calculation has no chroma-dependent
  size branch. The HEVC SrcNeighborPixel arm computes
  `max(16384, 768 * ceil(W/32) * (ceil(H/64) - 1))` before DMA rounding.
  Firmware access extents for a running 4:2:2 session remain unverified.
  [Reference 77](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/77-hevc.md) · [Reference 83](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/83-main10.md)

## VPS and SPS

For Main 4:2:2 10 with inter permitted, the patch stages profile IDC 4 in
both PTLs and sets only compatibility flag 4. Table A.2 gives the nine
constraint bits in order: `1 1 0 1 0 0 0 0 1` (maximum 12-, 10-, 8-bit,
4:2:2, 4:2:0, monochrome, intra, one picture, lower bit rate).
SPS chroma IDC is 2, both bit depths minus 8 are 2, and the conformance
window units are two horizontal samples and one vertical sample.
[ITU-T H.265, Annex A and SPS semantics](https://www.itu.int/rec/dologin_pub.asp?id=T-REC-H.265-202108-S%21%21PDF-E&lang=e&type=items)

**Confirmed on the target firmware.** `HEVC_PTL::ptl_parameters` at
`0x1a870` enters the RExt branch on profile 4 or compatibility flag 4.
It writes one bit each from PTL offsets `+0x30..+0x38`, then 35 zero bits
(`0x1aba4–0x1ac74`). The corresponding Start byte ranges are
`0x105f8..0x10600` in VPS and `0x246d4..0x246dc` in SPS. Main and Main10
continue to use their existing compatibility settings. [Reference 77](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/77-hevc.md)

## Qualification and attribution

Patch 0003 applied cleanly to a fresh copy of the supplied post-0002
source. The host harness passed `--ave422-layout`, `--ave422-entropy`
and `--ave422-guard` under ASan and UBSan. These exercise four plane sizes
and offsets, address stores, coded and entropy budgets, VPS/SPS fields,
and rejection before allocation or command writes. Input interpretation,
firmware-emitted NALs and active 4:2:2 DMA behavior remain unverified.

OpenAI Codex recovered and verified the archive members, traced the 13.5
kext and firmware, derived the sizing and PTL fields, and authored patch
0003, its targeted host tests and these notes. The prior reverse engineering
is credited to aquarat/apple-m-series-ave-driver at `b564678`. Brian Merchant
maintains the publication repository and performed the earlier macOS
hardware validation. The earlier patch and research credits are recorded
in their respective checkpoints.
