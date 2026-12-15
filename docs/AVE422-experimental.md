# Experimental AVE Main 4:2:2 10

Apply `0004-ave-enable-experimental-p210.patch` after patches 0001–0003.
The `apple_ave.experimental_hevc_422` parameter defaults to off and is read-only
after load. The driver requires the T6001 machine compatible, the 6070.11.1
layout and verified TEXT CRC `65d16c38`. The same gate covers format
negotiation, session allocation, Start and Process. Experimental P210 accepts
IDR and low-delay P pictures. Set the V4L2 B-frame control to zero before
selecting P210. The driver rejects B-frame requests during P210 negotiation,
control setting, session allocation and command construction. [T6001 device-tree compatible](https://lkml.iu.edu/2209.1/02448.html)

P210 OUTPUT with HEVC CAPTURE selects Main 4:2:2 10. On this kernel the standard
HEVC profile menu has no RExt entry. The driver marks that control inactive for
P210 and signals RExt in VPS/SPS. NV12 and P010 keep their Main and Main 10
negotiation. The existing 6070 constant-quality-only restriction applies.
P210 requires a negotiated, 64-byte-aligned line stride and a 16 KiB-aligned
effective DMA address. Its full-height UV starts immediately after the visible
Y rows. Both an adequate payload and backing space for coded-height reads
are required.

Start and Process validate the four contiguous reconstruction regions, both
published HEVC entropy banks, the coded, metadata and slice-header buffers,
and the transcode buffers. Process also checks the input DMA range validated
for that slot before submission. P210 DMA addresses and extents must fit in
the 32-bit IOVA space. CAPTURE reserves the CQ coded budget plus
64 KiB for headers. For 3840×2160 this requires 37,421,056 bytes per CAPTURE
buffer, which exceeds the previous 32 MiB limit. The host source format
dispatch in H13C maps chroma IDC 2 with input and SPS depth both 10 to internal
source code 19 (firmware `0x83df0` dispatch and `0x83f70–0x83fac`).
This is static evidence for selecting the format. The [sizing audit](AVE422-6070-sizing.md)
records the disassembly and the remaining runtime questions.

## DMA budget and kernel API review

T6001 exposes two encoder instances with separate DART pairs. Each 6070
instance admits one active encode session. The T6000-compatible DART has
32 input address bits and a 42-bit physical address width. The driver uses
the forced domain aperture, which can be narrowed by the device tree. With
the supplied board configuration, the address ceiling is `0xffffffff`
per engine, with live handoff reservations reducing available space.
The AVE driver-wide 42-bit DMA mask does not enlarge that aperture.
[Board DTS](https://github.com/aurora-silicon/linux/blob/main/arch/arm64/boot/dts/apple/t6001-peripherals.dtsi) · [Aurora Apple DART](https://github.com/aurora-silicon/linux/blob/main/drivers/iommu/apple-dart.c)

The table uses low-delay P (two references, three firmware slots), 16 KiB
pages, minimum negotiated stride and CAPTURE size, and maximum queue counts
at those sizes. Session bytes come from the production allocation requests
in the host harness. The total includes the two queues plus 9.141 MiB per
engine for mapped TEXT/DATA, the 7 MiB IPC allocation (including smalloc),
and the 16 KiB MMIO mapping. The IOVA envelope adds up the next
power-of-two size of each dynamic mapping, which is conservative for large
non-cacheable mappings. It includes the fixed firmware reservation and
charges 8 MiB for the aligned IPC window. Page totals include the mapped
firmware and MMIO, so they also bound newly allocated DMA RAM.
[Aurora DMA-IOMMU allocator](https://github.com/aurora-silicon/linux/blob/main/drivers/iommu/dma-iommu.c) · [Aurora IOVA allocator](https://github.com/aurora-silicon/linux/blob/main/drivers/iommu/iova.c)

| Visible size | OUTPUT / CAPTURE buffers | Session pages MiB | Queue pages MiB | One engine pages / IOVA MiB | Two engines pages / IOVA MiB |
|---|---:|---:|---:|---:|---:|
| 640×480 | 16 / 16 | 27.578 | 46.250 | 82.969 / 105.750 | 165.938 / 211.500 |
| 1920×1080 | 16 / 8 | 150.484 | 199.250 | 358.875 / 485.906 | 717.750 / 971.813 |
| 3840×2160 | 16 / 2 | 590.141 | 577.625 | 1176.906 / 1513.281 | 2353.813 / 3026.563 |

With the largest allowed strides and CAPTURE buffers, the aligned envelope
is 425.750 / 869.906 / 1513.281 MiB per engine (851.500 / 1739.813 / 3026.563
MiB across both). The worst 4K case is about 37% of each independent 4096 MiB
aperture. A 4K coded slot requires a contiguous 37,355,520-byte IOVA at
64 MiB alignment. The allocator can still fail if physical memory is scarce
or IOVA space is fragmented. These budgets cover the driver's MMAP queues.
Imported DMA-BUFs may map larger attachments, and neither live reservations
nor simultaneous hardware operation were measured.

P210 limits stride so eight OUTPUT buffers fit the 512 MiB queue budget.
For P210, CREATE_BUFS cannot use a larger aligned IOVA class than the
negotiated queue budget assumes. Entering or leaving P210 requires both
queues to be free of allocated buffers. CAPTURE HEVC dimensions follow
the P210 OUTPUT dimensions. The profile menu remains inactive for P210
under the V4L2 control-handler lock, and is reactivated when leaving P210.
The callbacks and signatures were checked against the supplied post-0003
driver, its UAPI headers and published Aurora kernel sources. The pinned
downstream full tree was unavailable for a build.
[Aurora V4L2 control API](https://github.com/aurora-silicon/linux/blob/main/include/media/v4l2-ctrls.h) · [Aurora vb2 queue API](https://github.com/aurora-silicon/linux/blob/main/include/media/videobuf2-core.h)

## Host verification

ASan/UBSan passed at 640×480, 1920×1080 and 3840×2160. Coverage included
busy queues, P210 profile activation, B-frame refusal, short or out-of-range
DMA buffers, Start and IDR/P Process. The input harness used alternating
chroma rows and checked visible payload, mapped extent and alignment.

Against patch 0003, 72 existing 6070 sessions produced byte-identical
Start and Process images (288 commands, 15,966,336 bytes). The matrix
covered H.264 NV12, HEVC NV12 and HEVC P010 at all three sizes, both
reordering modes and four min/max QP fixtures. It included 0/51, min above
max and CQ clipping. Main 10 still applies the signed depth offset after
validating the nonnegative QP controls, including QP 0 becoming −12. The
combined image SHA-256 was
`ac5685450d0e5b16f353c608fbd1b2a912b629a4fd7eefb90dddf2bdced29e42`.
The existing 288-session J700 matrix (43,808,832 bytes) was also
byte-identical. No kernel build or hardware run was performed.

## Hardware qualification procedure

Use a T6001 already running the intended kernel and firmware. Verify the
driver boot log identifies TEXT CRC `65d16c38` and the 6070.11.1 layout.
In a separate opt-in run, load the encoder with
`experimental_hevc_422=1` (module option, or
`apple_ave.experimental_hevc_422=1` for a built-in driver). Confirm P210
appears on OUTPUT while HEVC is selected on CAPTURE. With the default
parameter, P210 should be absent.

1. Generate one 640×480 P210 frame for the IDR check and 12 frames for the
   reference check. This pattern uses neutral V, alternating U values
   256/768 and a moving luma bar. It assumes a negotiated 1280-byte stride.

   ```sh
   python3 - <<'PY'
   from struct import pack

   w, h = 640, 480
   uv = b''.join(pack('<HH', u << 6, 512 << 6) * (w // 2)
                 for row in range(h) for u in [768 if row & 1 else 256])
   with open('references.p210', 'wb') as stream:
       for frame in range(12):
           left = 16 + 12 * frame
           row = (pack('<H', 256 << 6) * left + pack('<H', 768 << 6) * 96 +
                  pack('<H', 256 << 6) * (w - left - 96))
           picture = row * h + uv
           stream.write(picture)
           if frame == 0:
               with open('idr.p210', 'wb') as first:
                   first.write(picture)
   PY
   ```

2. Set `dev` to the AVE node. Run the command below with no stream arguments
   first. Bitrate mode `2` is V4L2 CQ. Verify it reads back as `2`, quality is
   `80`, and B-frames are `0`. Check the returned formats and sizes against
   this table before streaming. Each queue uses exactly one memory plane.

   | Visible size | OUTPUT stride (bytes) | OUTPUT minimum sizeimage (bytes) | CAPTURE minimum sizeimage (bytes) |
   |---|---:|---:|---:|
   | 640×480 | 1280 | 1,228,800 | 1,802,240 |
   | 1920×1080 | 3840 | 8,355,840 | 9,404,416 |
   | 3840×2160 | 7680 | 33,177,600 | 37,421,056 |

   Use the verified settings for the IDR and reference runs. In an ioctl
   harness, issue REQBUFS and QUERYBUF and check plane lengths against the
   verified `sizeimage` on both queues before STREAMON.
   [v4l2-ctl streaming options](https://man.archlinux.org/man/extra/v4l-utils/v4l2-ctl.1.en)

   ```sh
   ave422_ctl() {
     v4l2-ctl -d "$dev" \
       --set-ctrl=video_bitrate_mode=2,constant_quality=80,video_b_frames=0,video_gop_size=30 \
       --set-fmt-video=width=640,height=480,pixelformat=HEVC \
       --set-fmt-video-out=width=640,height=480,pixelformat=P210,bytesperline=1280 \
       --get-ctrl=video_bitrate_mode,constant_quality,video_b_frames \
       --get-fmt-video --get-fmt-video-out "$@"
   }

   ave422_ctl
   # Proceed after the readback confirms CQ, P210 OUTPUT and HEVC CAPTURE.
   ave422_ctl --stream-mmap=2 --stream-out-mmap=8 --stream-count=1 \
     --stream-from=idr.p210 --stream-to=idr.hevc
   ```

3. Inspect the first stream's VPS and SPS with an HEVC header parser. Require
   profile IDC 4, the Main 4:2:2 10 constraint bits from patch 0003,
   `chroma_format_idc=2` and both depth-minus-eight fields equal to 2.
   Software-decode to planar `yuv422p10le`. Require one decoded 640×480
   frame and verify the sign and magnitude of the U separation using the
   central chroma columns. Odd rows should exceed even rows by at least
   256 code values, half the source separation.
4. After the IDR passes, repeat the streaming command with
   `--stream-count=12 --stream-from=references.p210 --stream-to=references.hevc`.
   Require 12 decoded frames, an initial IDR and subsequent P pictures.
   Check the alternating U separation and advancing luma bar on every
   frame. Stop qualification on a firmware timeout, DMA fault, decode
   error or chroma failure. After both checks pass at 640×480, repeat at
   1920×1080 and 3840×2160. Use the negotiated stride and pad each input
   record to OUTPUT `sizeimage` after the last visible UV row.

OpenAI Codex implemented and corrected patch 0004, extended the sanitizer
harnesses, audited the DMA budget and V4L2 interfaces, and prepared this
qualification procedure. Patch 0003 and its audit record the underlying
firmware research and prior contributors.
