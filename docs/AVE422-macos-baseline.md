# AVE422: M1 Max hardware feasibility

## Verified hardware results

Apple M1 Max (T6001), macOS 27.2.1 (26B131), FFmpeg 9.1.
A hardware-required VideoToolbox HEVC Main42210 session initialized and
encoded four synthetic 640x480 x422 frames. Software decoding confirmed
10-bit 4:2:2 output and retained alternating chroma rows (U separation
508.49–512.34 on the 10-bit scale).

Real-world source: [TU Ilmenau Dancers sample](https://avtshare01.rz.tu-ilmenau.de/avt-vqdb-uhd-1/test_2/segments/Dancers_8s_59720kbps_2160p_60.0fps_h264.mp4).
macOS copy SHA256:
`b2c0483c85606d16ccfe14568873b9cb3608806d2dd0aa7de97a7078793cd084`.
3840x2160, 60 fps, H.264 High 4:2:2 10-bit, 480 frames, 99830603 bps.
Linux copy checksum comparison pending. Footage is not distributed here.

| Pipeline | Wall seconds | Aggregate CPU seconds | FPS |
|---|---:|---:|---:|
| Software decode + VT hardware encode | 6.296 | 33.143 | 76.24 |
| VT hardware decode + P210 download + VT hardware encode | 6.665 | 2.723 | 72.02 |
| Direct VT hardware frames + VT hardware encode | 6.613 | 0.808 | 72.58 |

All outputs reported HEVC RExt, yuv422p10le, 480 frames, 27105373 bps.
Compressed payload hashes differed. Encoding requested 50 Mbps, GOP 120,
no B-frames, no software encoder fallback. Direct hardware frames avoided
explicit hwdownload; internal copies and energy consumption were not measured.
These are single-run end-to-end transcode benchmarks, not standalone
encoder throughput or proof of Linux firmware support.

## 6070 firmware investigation

Reference: aquarat/apple-m-series-ave-driver,
revision b564678b2725d74472dd9bf0c3fefa90c04f452c.

- [14: frame sizing](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/14-frame-size-formulas.md)
- [47: 13.5 ABI comparison](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/47-abi-13.5-frame-rc-surfaces.md)
- [77: HEVC](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/77-hevc.md)
- [83: Main10](https://github.com/aquarat/apple-m-series-ave-driver/blob/b564678b2725d74472dd9bf0c3fefa90c04f452c/docs/83-main10.md)

The old host stack recognizes chroma-aware sizing and the HEVC firmware
uses SPS-derived chroma selection. These findings support the proposed
direction but do not validate Main422_10 encoding on Linux's 6070 firmware.
The current driver hardcodes 4:2:0 reconstruction and Main/Main10 profile
compatibility. Profile constraints, compressed reconstruction descriptors,
scratch and coded buffer sizing must be resolved before enabling P210.

## First implementation patch

`0001-ave-prepare-linear-422-input.patch` targets kernel commit
eca8056e8a78978193a197bb995d86b31b1ff362. Apply after the published DDC
and media series, not to an arbitrary kernel.

Centralizes linear semiplanar chroma-row and frame-byte calculations,
and extends the fake DMA input harness to exercise full-height chroma,
packed input, bounce copies and short-buffer rejection. Production
sessions retain 4:2:0; no new V4L2 format, firmware field, compressed
reconstruction behavior or hardware capability is enabled.

Patch applies cleanly to the supplied source archive. Host input tests
compiled and passed with UBSan. The sandbox could not reserve ASan shadow
memory; full ASan validation remains pending. No kernel build, module load,
firmware modification or hardware execution was performed.
