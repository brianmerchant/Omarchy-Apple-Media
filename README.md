# Omarchy Apple Media

Experimental native Linux media acceleration for the Apple M1 family,
developed and tested on a 2021 MacBook Pro with M1 Max.
The goal is to expose the M1-family media hardware's capabilities under Linux,
using hardware-verified macOS behavior as a reference.

## Verified results

- H.264 10-bit 4:2:2 hardware decoding through VAAPI.
- HEVC 10-bit 4:2:2 hardware decoding through VAAPI.
- HEVC 8-bit 4:4:4 hardware decoding.
- Native P210 surfaces and DMA-BUF integration.
- Dual-engine ProRes and Motion JPEG encoding.
- Apple GPU and media-engine monitoring in btop.
- DDC/CI external monitor control.

## Measured performance

| Workload | Result |
|---|---:|
| 4K H.264 10-bit 4:2:2 hardware decode and download | 170.4 FPS |
| Decode CPU time reduction | 93.7% |
| Real-world 4K60 H.264 pixel validation | 480/480 bit-exact |
| 4K H.264 to hardware ProRes | 162.4 FPS |
| Dual-engine MJPEG encoding | 195.47 FPS |

## Development status

Experimental developer preview, not a production release.

M1 Max (T6001) is the primary development and validated test platform.
M1, M1 Pro and M1 Ultra are compatibility targets only; they require
independent hardware validation. M2 and newer are outside this project's
current development scope. Existing upstream support is not intentionally removed.

Kernel buffer-safety review, clean package reproduction,
broader codec compatibility and upstream integration remain open.

Experimental HEVC Main 4:2:2 10 encoding is hardware-validated on M1 Max
in [draft PR #1](https://github.com/brianmerchant/Omarchy-Apple-Media/pull/1),
not yet merged into main. Both physical encoders passed synthetic 4K tests
(824 full-pattern frames across the qualification suite; 62.16 FPS aggregate
for two independent 4K streams). FFmpeg integration and real-footage
qualification are pending. H.264 4:2:2 encoding capability is unconfirmed.

## Attribution

This project builds on Linux, Aurora, Asahi Linux, FFmpeg,
libva-v4l2_request, btop and their respective contributors.

Component patches retain their applicable upstream licenses.
This project uses AI-assisted development.

This is an independent project and is not an official
Omarchy, Aurora or Asahi Linux release.

## Validation

See [M1 Max benchmarks](benchmarks/M1-Max.md).

## Development documentation

- [Source provenance and limitations](docs/SOURCE-STATUS.md)
- [Development roadmap](ROADMAP.md)
- [M1 media capability audit](docs/M1-capability-audit.md)

This is an experimental source preview, not an
installation-ready production kernel release.
