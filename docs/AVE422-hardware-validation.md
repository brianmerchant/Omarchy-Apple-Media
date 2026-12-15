# AVE Main 4:2:2 10 hardware validation

**Status: experimental, hardware-validated on one M1 Max system.** December 14, 2026 (local test date).

This is a follow-up to [patch 0004 and its host-only qualification record](AVE422-experimental.md). The earlier statement that no hardware run had been performed describes the pre-deployment stage, not the current status.

## Tested configuration

- Apple M1 Max (T6001), 2021 16-inch MacBook Pro (J316C), 64 GB unified memory.
- Native Omarchy Linux; experimental kernel release `7.3.0-11-1-ddc-media-ave422-exp-ARCH`.
- Patch series through `16eaa45e7e1724d2c6735ad24def0367dfcf5bf9`.
- AVE 6070.11.1 firmware, TEXT CRC `65d16c38`; experimental opt-in `apple_ave.experimental_hevc_422=1`.
- AVE0: `40d100000.video-codec`; AVE1: `507100000.video-codec`. Test-boot nodes were /dev/video14 and /dev/video20 respectively; enumerate again after reboot.
- P210 OUTPUT, HEVC CAPTURE, constant quality 80, zero B-frames, GOP 30; MMAP, eight OUTPUT buffers and two CAPTURE buffers.

## Correctness

The synthetic qualification uses alternating full-height U rows (256/768), neutral V (512), and a moving luma bar. The runner checks HEVC VPS/SPS Range Extensions profile and Main 4:2:2 10 constraints, chroma_format_idc=2 and both depth-minus-eight fields=2, then independently software-decodes the bitstream and verifies frame count, picture types, alternating U separation and luma bar position. This distinguishes genuine 4:2:2 encoding from merely signaling 4:2:2 in headers. Longer runs repeat the 12-frame fixture and allow subsequent I pictures at GOP boundaries.

| Resolution / workload | AVE0 | AVE1 | Frames validated |
| --- | --- | --- | ---: |
| 640x480, separate IDR + 12-frame runs | Pass | Pass | 26 |
| 1920x1080, separate IDR + 12-frame runs | Pass | Pass | 26 |
| 3840x2160, separate IDR + 12-frame runs | Pass | Pass | 26 |
| 3840x2160, parallel IDR + 12-frame runs | Pass | Pass | 26 |
| 3840x2160, looping 240 frames, nominal 30 fps | Pass | — | 240 |
| 3840x2160, looping 240 frames, nominal 60 fps | Pass | — | 240 |
| 3840x2160, concurrent 120 frames per engine, nominal 60 fps | Pass | Pass | 240 |
| **Total with full synthetic pattern validation** | | | **824** |

No firmware/DMA fault was reported by the qualification runners. The sustained 4K results showed alternating U separation of 511.4–512.1 code values (source separation 512), with correct luma bar positions. Both parallel runners exited 0. The fault checks are limited to logged events and do not prove universal DMA safety.

Additional diagnostics independently decoded 120 neutral-chroma P210 frames, 120 neutral-chroma P010 frames and 120 traced alternating-chroma P210 frames, with 120 packets per stream. These 360 frames are separate from the 824 full-pattern validations: they passed stream-format/packet-count and software-decode checks, not the complete per-frame pattern validator.

## Throughput

Elapsed time includes the V4L2 streaming command setup/teardown; excludes post-encode software decoding and pattern validation. These are short synthetic workloads, not a real-footage or thermal-endurance benchmark.

| 3840x2160 workload | Frames | Throughput (fps) | Elapsed (s) |
| --- | ---: | ---: | ---: |
| AVE0 P210 alternating chroma, nominal 30 fps | 240 | 31.64 | 7.586 |
| AVE0 P210 alternating chroma, nominal 60 fps | 240 | 31.74 | 7.560 |
| Parallel AVE0 + AVE1, alternating chroma | 240 total | 62.16 aggregate | 3.861 |
| AVE0 P010 neutral chroma | 120 | 42.14 | 2.848 |
| AVE0 P210 neutral chroma | 120 | 42.04 | 2.854 |
| AVE0 P210 alternating chroma, kprobe instrumentation | 120 | 30.84 | — |

The two parallel streams each achieved 31.08 fps, with starts approximately 0.17 ms apart. Aggregate throughput was 1.96x the 240-frame single-session baseline (97.9% of ideal two-engine scaling, an indicative comparison because session lengths differ). This is two independent streams, not a single stream distributed across two encoders.

Changing nominal frame rate from 30 to 60 did not materially alter throughput. On matched neutral-chroma input, P010 and P210 were within 0.24% of one another. The neutral-chroma P210 result was about 32% faster than the earlier alternating-chroma baseline, so content matters. The earlier macOS VideoToolbox benchmark is not a controlled comparison: content, quality and physical engine selection have not been matched. Do not infer a fixed hardware ceiling or a measured macOS performance deficit from these runs.

## Driver investigation

Both physical encoders share the pmp-venc-sys domain, with separate motion-estimation, DMA and encoder pipeline power domains. During the matched-content single-engine tests, AVE0 domains were active and AVE1 was suspended. Active hardware clock frequencies were not obtained.

A temporary kprobe trace on ave_cmd_process entry/return and ave_sess_reply recorded 120 submissions and 120 replies, with zero outstanding at the end:

- Peak outstanding depth: 3.
- Depth after successful submission: one (6), two (33), three (81).
- Median host command submission: 3 microseconds.
- Median host-observed firmware reply interval: 31.974 ms; mean 31.031 ms; max 58.472 ms.

This shows asynchronous submission is working and the queue can reach capacity. It does not measure continuous pipeline occupancy or internal silicon execution time. Do not remove the first-frame barrier or DMA lifetime safeguards based on these data.

The existing driver rejects prioritize_speed on the 6070 layout. The 9003 quality/speed mode values 3/5 are documented by existing driver tests, but mode 5 is not qualified on this 6070 firmware. The candidate size_class field maps to 0x3760 on 6070 versus 0x320 on 9003. Firmware support and allocation/command implications need independent verification before any change.

## Reproduction notes

Follow [the existing qualification procedure](AVE422-experimental.md) for prerequisites, fixture construction, header constraints and expected DMA sizes. The tested runner accepts the numeric CQ readback with the optional label '(Constant Quality)' and explicitly requests the capture sizeimage before streaming. For 4K the minimum is 37421056 bytes (greater than 32 MiB); use 33177600 bytes per input frame and stride 7680. For 1080p pad after the visible UV rows to the negotiated 8355840-byte record. Check the final negotiated format after both queues have been configured.

Example of the streaming phase of the 4K benchmark, after verifying the intended device, firmware, opt-in, format and queue sizes:

```sh
v4l2-ctl -d "$dev" --set-output-parm=60 \
  --set-ctrl=video_bitrate_mode=2,constant_quality=80,video_b_frames=0,video_gop_size=30 \
  --set-fmt-video=width=3840,height=2160,pixelformat=HEVC,sizeimage=37421056 \
  --set-fmt-video-out=width=3840,height=2160,pixelformat=P210,bytesperline=7680 \
  --get-output-parm --get-fmt-video --get-fmt-video-out \
  --verbose --stream-loop --stream-mmap=2 --stream-out-mmap=8 \
  --stream-count=120 --stream-from=references.p210 --stream-to=references.hevc
```

Use distinct outputs for concurrent runs. Inspect firmware/kernel logs and independently decode each output. The full local runner, validator, fixture generator and sanitized evidence are not included in this documentation-only commit; the example is not a replacement for the qualification harness.

## Remaining work

- Collect the exact tested qualification scripts and sanitized logs for reproducibility.
- FFmpeg encoder integration and real-world footage validation.
- AVD-to-AVE DMA-BUF/zero-copy transcoding and imported-buffer lifetime tests.
- Longer workloads, matched-quality performance/power comparisons, more hardware and firmware versions.
- Newer M1 Max firmware research, including verifying the actual firmware ABI used by macOS 27.2.1; compatibility is not established.
- Keep 6070 high-throughput mode disabled until independently qualified; keep the P210 feature experimental and default-off.

## Evidence and attribution

Source logs retained by the operator include ave422-4k-dual-engine.log, ave422-4k-benchmark-engine0.log, ave422-4k-60fps-engine0.log, ave422-dual-performance.log, ave422-bottleneck.log, ave422-performance-floor.log, ave422-throughput-mode.log and ave422-ipc-timing.log. This record summarizes the supplied hardware results; raw logs and binary test media are not published here.

Brian Merchant performed the native hardware runs. OpenAI Codex contributed the firmware research, kernel implementation, safety audits and host qualification harnesses in the preceding patch series. OpenAI ChatGPT assisted with interactive hardware qualification, benchmark adjustments, tracing, analysis and this validation record. Existing Aurora Silicon and other upstream contributor attribution is retained; no ownership or upstream endorsement is implied.
