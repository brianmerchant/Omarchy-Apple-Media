# Development status and roadmap

The independent media stack is discontinued. Existing work is preserved.
Aurora is the foundation for any subsequent development. No further
broad capability audit, duplicate driver development or firmware migration
is planned.

## Confirmed gaps

Reviewed Aurora main at
[`c62639e13f035fa90041eb37a0fa08771db18385`](https://github.com/aurora-silicon/linux/commit/c62639e13f035fa90041eb37a0fa08771db18385)
on December 15, 2026.

- **HEVC Main 4:2:2 10 encoding:** [AVE format validation](https://github.com/aurora-silicon/linux/blob/c62639e13f035fa90041eb37a0fa08771db18385/drivers/media/platform/apple/ave/ave-v4l2.c#L56-L105)
  lists NV12/P010 and does not accept P210. Our opt-in 6070.11.1 implementation
  is preserved in [draft PR #1](https://github.com/brianmerchant/Omarchy-Apple-Media/pull/1).
  Both physical encoders passed full-pattern qualification through 4K
  (824 frames); FFmpeg integration and real-footage validation remain open.
- **HEVC 8-bit 4:4:4 decoding:** [AVD SPS validation](https://github.com/aurora-silicon/linux/blob/c62639e13f035fa90041eb37a0fa08771db18385/drivers/media/platform/apple/avd/avd-hevc.c#L1240-L1250)
  rejects chroma_format_idc > 2 and explains the reset hazard. Our
  historical experimental decoder path passed bit-exact tests through 4K
  on M1 Max. The kernel commits 56535e4, 6c59baa and 9cec3b8 in the historical
  media series and the VA-API HEVC444 patch preserve the implementation.
  Reassess DMA, scratch, timeout and recovery safety before attempting a
  forward port or upstream submission.

These findings are scoped to the reviewed upstream revision, not a claim of
worldwide novelty or permanent gaps.

## Existing upstream implementations: reuse, do not reimplement

| Capability | Merged Aurora work |
|---|---|
| DDC I2C adapter | [#3542](https://github.com/aurora-silicon/linux/pull/3542) |
| ProRes RAW / RAW HQ decode | [#3937](https://github.com/aurora-silicon/linux/pull/3937) |
| 6070 CBR/VBR | [#4353](https://github.com/aurora-silicon/linux/pull/4353) |
| 10-bit H.264/HEVC 4:2:2 decode | [#3152](https://github.com/aurora-silicon/linux/pull/3152) |
| 6070 HEVC Main 10 encode | [#3913](https://github.com/aurora-silicon/linux/pull/3913) |
| M1 Max 6070 encoder | [#5032](https://github.com/aurora-silicon/linux/pull/5032) |
| M1 Max 27.2 media bring-up | [#4304](https://github.com/aurora-silicon/linux/pull/4304) |
| M1 Pro 27.2 encoder | [#6035](https://github.com/aurora-silicon/linux/pull/6035) |
| Secondary encoder/scaler power | [#5376](https://github.com/aurora-silicon/linux/pull/5376) |
| 4K P010 queue budget | [#5374](https://github.com/aurora-silicon/linux/pull/5374) |
| ProRes buffer lifetime safety | [#5452](https://github.com/aurora-silicon/linux/pull/5452) |
| Portrait encoding | [#6397](https://github.com/aurora-silicon/linux/pull/6397) |

Merged support does not imply every mode is qualified on this machine.
For example, ProRes RAW hardware tests were on M2 and Neo, and the
27.2 M1 Max bring-up established device probing, not complete encode parity.
The historical packaging and userspace changes have not all been compared
line by line; they are retained, not asserted to be obsolete.

## If development resumes

1. Compare the intended feature against current upstream source and PRs
   before coding. Stop if the gap has been closed.
2. Preserve the tested firmware-specific HEVC422 branch and qualification
   evidence. Collect the exact local scripts without repeating completed
   tests unnecessarily.
3. Forward-port only the missing feature to a pinned current Aurora base.
   Keep default-off gates and DMA bounds. Validate the resulting code
   rather than assume historical validation transfers to a new base.
4. Complete HEVC422 userspace integration and a real-footage test if the
   feature is needed. Treat HEVC444 decode as a separate optional effort.

No active work on other codecs or SoCs. No release or upstream submission
is implied by this record.
