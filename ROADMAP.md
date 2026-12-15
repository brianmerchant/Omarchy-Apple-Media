# Development roadmap

## Scope

Apple M1 family only. M1 Max (T6001) is the primary test platform.
M1, M1 Pro and M1 Ultra are compatibility targets, not validated platforms.
M2 and newer are outside the current development scope. Preserve upstream
compatibility rather than removing unrelated upstream code.

## Completed and validated

- DDC/CI integration and Apple GPU/media-engine btop telemetry.
- Apple media engine integration and AVE1 shared performance-domain correction.
- Experimental HEVC 8-bit 4:4:4 and H.264/HEVC 10-bit 4:2:2 hardware decoding.
- Native FFmpeg dual-engine ProRes and MJPEG encoding.
- Experimental HEVC Main 4:2:2 10 encoding on both M1 Max encoders
  through 4K: 824 full-pattern validated frames, 62.16 FPS aggregate
  for two independent 4K streams. See draft PR #1; not merged into main.

## Next milestones

1. [M1 Max hardware capability audit](docs/M1-capability-audit.md):
   identify supported codecs, profiles, chroma sampling, bit depths,
   resolutions and operating modes using hardware-required macOS tests.
2. Finish HEVC422: exact qualification scripts, sanitized evidence,
   FFmpeg integration, real-world footage and reproducible packaging.
3. Investigate M1-specific newer firmware compatibility. Keep the
   working 6070.11.1 firmware path intact; do not enable unqualified
   throughput modes or replace firmware speculatively.
4. Close confirmed hardware capability gaps, including ProRes variants,
   remaining decoder profiles and supported encoder operating modes.
5. DMA/VB2 safety, end-to-end zero-copy transcoding, hardware scaling,
   and matched-workload performance/power comparison with macOS.

Community validation for other M1-family models is welcome. No claim of
complete macOS parity until the relevant modes have passed hardware tests.
