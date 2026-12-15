# M1 media capability audit (historical)

**Deferred:** This is a historical candidate inventory, not an active task.
See [the focused roadmap](../ROADMAP.md) for the upstream comparison.
No comprehensive macOS test run is requested.

Status: planning and existing evidence inventory, not a completed hardware
capability report. Primary hardware: M1 Max (T6001). Other M1-family SoCs
require independent qualification. Do not extrapolate to newer generations.

## Evidence already available

See [benchmarks](../benchmarks/M1-Max.md) for H.264 10-bit 4:2:2 decoding,
HEVC 8-bit 4:4:4 decoding, HEVC 10-bit 4:2:2 decoding, ProRes transcoding and
MJPEG encoding. [Draft PR #1](https://github.com/brianmerchant/Omarchy-Apple-Media/pull/1)
records experimental HEVC Main 4:2:2 10 encoding on both AVE engines.
The existing 6070 path is CQ-only; experimental P210 uses IDR/low-delay P.
The newer M1 firmware ABI and additional profiles are not yet qualified.

## Audit candidates

| Codec | Candidate profiles / formats |
| --- | --- |
| H.264 | Baseline/Main/High, High 10, High 4:2:2, High 4:4:4; encode/decode independently |
| HEVC | Main, Main 10, Range Extensions (4:2:2, 4:4:4, 12-bit), alpha where exposed |
| VP9 | Profiles 0–3; decode; do not assume hardware encode |
| ProRes | Proxy, LT, 422, HQ, 4444, XQ; encode/decode independently |
| ProRes RAW | RAW and RAW HQ decode; investigate encode only if there is positive evidence |
| JPEG/MJPEG | Encode/decode, sampling and resolution limits |
| AV1 | No established dedicated M1 support; negative-control candidate |

Candidates are questions, not claims of silicon support. Some formats may
be unavailable through public macOS APIs even if firmware has related
functionality. Do not treat software fallback or API enumeration as
hardware proof.

## Qualification method

- Record machine, OS build, firmware where identifiable, tool versions,
  hardware-required session creation status, and selected codec/profile.
- For VideoToolbox compression, require hardware, prepare the session,
  encode real frames, obtain the UsingHardwareAcceleratedVideoEncoder
  property, and verify output syntax and software decode. Session creation
  alone is insufficient.
- For decompression, require hardware, use a known-good stream for each
  profile, obtain UsingHardwareAcceleratedVideoDecoder, and verify decoded
  dimensions, sample format and pixels against an independent reference.
- Use native ProRes RAW/media APIs where VideoToolbox cannot expose the
  mode. Distinguish API unavailability from hardware rejection.
- Test CQ/CBR/VBR, speed-quality preference, B-frames/reordering, all-intra,
  latency, HDR metadata, alpha, interlacing and resolution limits only
  after establishing baseline profile support.
- Record API unavailable, rejected, session accepted, hardware-confirmed
  output, or inconclusive separately; compare equivalent Linux workloads.
- Do not publish proprietary firmware, personal footage or unredacted
  machine-identifying logs.

First pass: inventory public VideoToolbox capabilities, then run targeted
hardware-required frame tests. Keep working Linux firmware and kernel
unchanged during macOS reference testing.
