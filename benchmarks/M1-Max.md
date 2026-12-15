# Apple M1 Max validation

Recorded December 14, 2026.

Platform: MacBook Pro 16-inch (2021), M1 Max,
64 GB RAM, native Omarchy Linux, Aurora 11 kernel base.

## Hardware decoding

| Workload | Result |
|---|---|
| HEVC 8-bit 4:4:4 | Bit-exact validation through 4K |
| HEVC 10-bit 4:2:2 | 20/20 exact direct API frames |
| H.264 High 4:2:2 10-bit | 480/480 exact real-world 4K60 frames |
| H.264 4K60 hardware decode | 170.4 FPS |
| Equivalent software decode | 114.1 FPS |
| Hardware aggregate CPU time | 1.986 seconds |
| Software aggregate CPU time | 31.614 seconds |

Hardware decoding reduced aggregate CPU time by 93.7%
for the measured H.264 workload.

## ProRes transcoding

| Pipeline | FPS |
|---|---:|
| Software decode + dual ProRes | 105.5 |
| Hardware decode + single ProRes | 162.4 |
| Hardware decode + dual ProRes | 158.3 |

Both hardware ProRes configurations produced 480 packets
with zero payload or metadata mismatches.

The pipeline includes CPU P210-to-P216 conversion.
It is not an end-to-end zero-copy pipeline.

## MJPEG encoding

| Configuration | FPS |
|---|---:|
| Single engine | 93.16 |
| Dual engine | 195.47 |

1440 frames, exact compressed packet hashes and audio.
Input consisted of 240 distinct frames repeated six times.

## Limitations

These results apply to the tested M1 Max configuration.
They do not establish compatibility with all Apple SoCs.

Experimental AVD buffer safety and complete HEVC RExt
support remain under investigation. No measured energy
savings are claimed.

The above results describe the main-branch baseline. A later experimental
HEVC Main 4:2:2 10 hardware-encoding qualification is documented in
[draft PR #1](https://github.com/brianmerchant/Omarchy-Apple-Media/pull/1).
H.264 4:2:2 encoding capability remains unconfirmed. The latest 4:2:2
userspace decoding validation used local patched FFmpeg and VA-API builds.
