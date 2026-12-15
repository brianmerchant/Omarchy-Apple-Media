#!/usr/bin/env bash
set -Eeuo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
work="$HOME/Projects/aurora-prores/avd422/userspace"
va="$HOME/Projects/avd-hevc444/third_party/libva-v4l2_request"
test "$(uname -r)" = 7.3.0-11-1-ddc-media-avd422-ARCH
cd "$work"

echo "=== Verify exact source revision ==="
(cd "$va" && sha256sum -c "$here/libva-source.sha256")
localbuild=$(mktemp -d "$work/vaapi-stage1.XXXXXX")
echo "Local build: $localbuild"
cp -a "$va/src" "$localbuild/"
cd "$localbuild"
patch --batch --fuzz=0 -p1 < "$here/0001-vaapi-avd422.patch"

echo "=== Build isolated driver ==="
mkdir -p build
probe() {
    if printf '#include <linux/videodev2.h>\n%s\n' "$1" |
        cc -x c -c -o /dev/null - 2>/dev/null; then
        echo 1
    else
        echo 0
    fi
}
{
    echo '#pragma once'
    echo '#define V4L2R_VERSION "1.3.r11-avd422-exp1"'
    for c in H264:V4L2_CID_STATELESS_H264_DECODE_MODE HEVC:V4L2_CID_STATELESS_HEVC_SPS \
        MPEG2:V4L2_CID_STATELESS_MPEG2_SEQUENCE VP8:V4L2_CID_STATELESS_VP8_FRAME \
        VP9:V4L2_CID_STATELESS_VP9_FRAME AV1:V4L2_CID_STATELESS_AV1_SEQUENCE; do
        echo "#define HAVE_V4L2_CTRL_${c%%:*} $(probe "int i = ${c#*:};")"
    done
    echo '#define HAVE_V4L2R_CODECS 1'
    echo "#define HAVE_V4L2_M2M_HOLD_CAPTURE_BUF $(probe 'int h = V4L2_BUF_FLAG_M2M_HOLD_CAPTURE_BUF; int c = V4L2_BUF_CAP_SUPPORTS_M2M_HOLD_CAPTURE_BUF;')"
    echo "#define HAVE_V4L2_PIX_FMT_P010 $(probe 'int i = V4L2_PIX_FMT_P010;')"
    echo "#define HAVE_HEVC_DECODE_PARAMS_NUM_DELTA_POCS $(probe 'struct v4l2_ctrl_hevc_decode_params p; int i = sizeof(p.num_delta_pocs_of_ref_rps_idx);')"
} > build/config.h

cat build/config.h
read -ra includes <<< "$(pkg-config --cflags libva libdrm)"
read -ra libs <<< "$(pkg-config --libs libva libdrm)"
objs=()
for f in driver diag api handles context convert decode surface buffer image \
    codec_mpeg2 codec_h264 codec_hevc hevc_trace codec_vp8 codec_vp9 codec_av1; do
    cc -std=gnu11 -O2 -g -fPIC -fvisibility=hidden -Wall -Wextra \
        -Wno-unused-parameter -Ibuild -Isrc "${includes[@]}" \
        -c "src/$f.c" -o "build/$f.o"
    objs+=("build/$f.o")
done
cc -shared -o build/v4l2_request_drv_video.so "${objs[@]}" "${libs[@]}" -lpthread
echo "=== Conversion unit test ==="
cc -O2 -Wall -Wextra -Werror "$here/test-p210-y210.c" -o build/test-p210-y210
build/test-p210-y210

export LIBVA_DRIVERS_PATH="$localbuild/build"
export LIBVA_DRIVER_NAME=v4l2_request
export LIBVA_V4L2_H264_HIGH10=ffmpeg

echo "=== Experimental profiles ==="
vainfo 2>&1 | tee build/vainfo.log
grep -q VAProfileHEVCMain422_10 build/vainfo.log
grep -q VAProfileH264High422 build/vainfo.log

sudo -v
start=$(date '+%F %T')
trap 'rc=$?; echo "=== Kernel messages ==="; sudo -n journalctl -k --since "$start" --no-pager || true; echo "Local build: $localbuild"; echo "Exit status: $rc"; exit "$rc"' EXIT

echo "=== Decode known Main10 control ==="
timeout --foreground -k 3s 30s ffmpeg -nostdin -v verbose -xerror -y \
    -hwaccel vaapi -hwaccel_output_format vaapi -i "$work/main10.hevc" \
    -vf 'hwdownload,format=p010le' -an -pix_fmt p010le -f rawvideo build/main10.hw.raw
ffmpeg -nostdin -v error -y -hwaccel none -i "$work/main10.hevc" \
    -an -pix_fmt p010le -f rawvideo build/main10.sw.raw
sha256sum build/main10.{hw,sw}.raw
cmp build/main10.{hw,sw}.raw
echo "=== Main10 PASS ==="

for label in main422 bframes422; do
    echo "=== HEVC 422 via VAAPI: $label ==="
    timeout --foreground -k 3s 30s ffmpeg -nostdin -v verbose -xerror -y \
        -hwaccel vaapi -hwaccel_output_format vaapi -i "$work/$label.hevc" \
        -vf 'hwdownload,format=y210le' -an -pix_fmt y210le \
        -f rawvideo "build/$label.hw.y210"
    ffmpeg -nostdin -v error -y -hwaccel none -i "$work/$label.hevc" \
        -an -pix_fmt p210le -f rawvideo "build/$label.sw.p210"

    if [[ "$label" == main422 ]]; then
        width=640; height=480; frames=4
    else
        width=1280; height=720; frames=12
    fi
    python3 - "$label" "$width" "$height" "$frames" <<'PY'
from array import array
from pathlib import Path
import hashlib, sys
label = sys.argv[1]
w, h, count = map(int, sys.argv[2:])
n = w * h
size = n * 4
hw = Path(f"build/{label}.hw.y210")
sw = Path(f"build/{label}.sw.p210")
assert hw.stat().st_size == sw.stat().st_size == size * count
assert sys.byteorder == "little"
with hw.open("rb") as a, sw.open("rb") as b:
    for i in range(count):
        actual = array("H")
        actual.frombytes(a.read(size))
        ref = array("H")
        ref.frombytes(b.read(size))
        # Y210 words are Y0 U0 Y1 V0; P210 has Y then interleaved UV.
        assert actual[0::4] == ref[:n:2], f"frame {i} even Y mismatch"
        assert actual[2::4] == ref[1:n:2], f"frame {i} odd Y mismatch"
        assert actual[1::4] == ref[n::2], f"frame {i} U mismatch"
        assert actual[3::4] == ref[n+1::2], f"frame {i} V mismatch"
        print(f"Frame {i}: Y/U/V bit-exact")
print(f"PASS {count}/{count} frames")
PY
done

echo "=== Regression: HEVC 444 ==="
sample="$HOME/Projects/avd-hevc444/streams/v2/g2160_444_b.hevc"
if [[ -s "$sample" ]]; then
    timeout --foreground -k 3s 30s ffmpeg -nostdin -v error -xerror \
        -hwaccel vaapi -hwaccel_output_format vaapi -i "$sample" \
        -frames:v 4 -vf 'hwdownload,format=yuv444p' -f hash -hash sha256 - \
        > build/444.hw.hash
    ffmpeg -nostdin -v error -hwaccel none -i "$sample" \
        -frames:v 4 -pix_fmt yuv444p -f hash -hash sha256 - > build/444.sw.hash
    cat build/444.{hw,sw}.hash
    cmp build/444.{hw,sw}.hash
else
    echo "444 fixture missing; regression not run"
fi
echo "=== VAAPI STAGE 1 COMPLETE ==="
