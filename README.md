# Omarchy Apple Media

Experimental native Linux media acceleration for Apple Silicon,
developed and tested on a 2021 MacBook Pro with M1 Max.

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

Hardware validation currently targets M1 Max.
Other Apple Silicon models have not been verified.

Kernel buffer-safety review, clean package reproduction,
broader codec compatibility and upstream integration remain open.

H.264 and HEVC 4:2:2 hardware encoding is not yet implemented.
Experimental multi-engine AVE work remains in development.

## Attribution

This project builds on Linux, Aurora, Asahi Linux, FFmpeg,
libva-v4l2_request, btop and their respective contributors.

Component patches retain their applicable upstream licenses.
Development includes AI-assisted implementation and testing.

This is an independent project and is not an official
Omarchy, Aurora or Asahi Linux release.

## Contributors

See [Contributors](CONTRIBUTORS.md).

## Validation

See [M1 Max benchmarks](benchmarks/M1-Max.md).

## Development documentation

- [Source provenance and limitations](docs/SOURCE-STATUS.md)
- [Development roadmap](ROADMAP.md)

This is an experimental source preview, not an
installation-ready production kernel release.
