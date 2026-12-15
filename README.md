# Omarchy Apple Media

Experimental HEVC hardware acceleration research for the Apple M1 family,
tested on a 2021 MacBook Pro with M1 Max.

This repository preserves two experimental capabilities not exposed by the
reviewed Aurora driver as of December 15, 2026. It is not a separate Linux
media distribution or a replacement for Aurora.

## Research results

| Capability | M1 Max validation |
|---|---|
| HEVC Main 4:2:2 10 hardware encoding | Both encoders, through 4K; 824/824 synthetic pattern frames validated |
| HEVC 8-bit 4:4:4 hardware decoding | Bit-exact validation through 4K |

The encoder achieved 62.16 FPS aggregate on two independent 4K synthetic
streams. The encoder work is preserved in [draft PR #1](https://github.com/brianmerchant/Omarchy-Apple-Media/pull/1)
and its [hardware validation record](https://github.com/brianmerchant/Omarchy-Apple-Media/blob/73df924a9900d2df5d74806edb69dd0fb950d360/docs/AVE422-hardware-validation.md).
The decoder work is preserved in the historical kernel media series and
[VA-API patch](patches/libva/0001-hevc444.patch).
Neither is a production-ready feature.

## Project status

The independent media-stack development effort is discontinued.
Use the current [Aurora kernel](https://github.com/aurora-silicon/linux)
for its supported functionality. Existing patches, packages, experiments
and benchmarks are retained as historical development evidence, not current
installation instructions. No broad macOS capability audit is required.

Any further development is limited to confirmed upstream gaps, beginning
with HEVC422 integration if needed. M1 Max is the only locally validated
platform. Other M1-family models are not qualified.

- [Upstream comparison and focused roadmap](ROADMAP.md)
- [Historical benchmarks](benchmarks/M1-Max.md)
- [Source provenance](docs/SOURCE-STATUS.md)

## Attribution

This independent project builds on Linux, Aurora, Asahi Linux, FFmpeg,
libva-v4l2_request, btop and their respective contributors.
Original authorship and applicable component licenses are preserved.
This project uses AI-assisted development.
