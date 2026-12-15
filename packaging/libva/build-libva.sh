#!/bin/bash
# Build the libva v4l2_request backend from third_party/libva-v4l2_request into
# build/libva/ without meson (not installed here). Mirrors src/meson.build:
# same sources, -fvisibility=hidden, gnu11, -O2 -g. Nothing is installed; use
#   LIBVA_DRIVERS_PATH=$PWD/build/libva LIBVA_DRIVER_NAME=v4l2_request
set -euo pipefail
cd "$(dirname "$0")/.."
SRC=third_party/libva-v4l2_request
OUT=build/libva
BASE=c653eaa6234a02b5f31f77a8aa23f7a744650e87
PATCH=patches/libva-v4l2_request/0001-hevc-main444-nv24.patch
if [ ! -d "$SRC/.git" ]; then
	git clone https://github.com/omacom/libva-v4l2_request "$SRC"
	git -C "$SRC" checkout -q "$BASE"
	git -C "$SRC" apply "$PWD/$PATCH"
fi
if [ "$(git -C "$SRC" rev-parse HEAD)" != "$BASE" ] || \
   ! git -C "$SRC" apply --reverse --check "$PWD/$PATCH" 2>/dev/null; then
	echo "$SRC is not $BASE with $PATCH applied (and nothing else)" >&2
	exit 1
fi
mkdir -p "$OUT"
probe() { printf '#include <linux/videodev2.h>\n%s\n' "$1" | cc -x c -c -o /dev/null - 2>/dev/null && echo 1 || echo 0; }
{
	echo '#pragma once'
	echo '#define V4L2R_VERSION "1.3.r11-avd444"'
	for c in H264:V4L2_CID_STATELESS_H264_DECODE_MODE HEVC:V4L2_CID_STATELESS_HEVC_SPS \
		 MPEG2:V4L2_CID_STATELESS_MPEG2_SEQUENCE VP8:V4L2_CID_STATELESS_VP8_FRAME \
		 VP9:V4L2_CID_STATELESS_VP9_FRAME AV1:V4L2_CID_STATELESS_AV1_SEQUENCE; do
		echo "#define HAVE_V4L2_CTRL_${c%%:*} $(probe "int i = ${c#*:};")"
	done
	echo "#define HAVE_V4L2R_CODECS 1"
	echo "#define HAVE_V4L2_M2M_HOLD_CAPTURE_BUF $(probe 'int h = V4L2_BUF_FLAG_M2M_HOLD_CAPTURE_BUF; int c = V4L2_BUF_CAP_SUPPORTS_M2M_HOLD_CAPTURE_BUF;')"
	echo "#define HAVE_V4L2_PIX_FMT_P010 $(probe 'int i = V4L2_PIX_FMT_P010;')"
	echo "#define HAVE_HEVC_DECODE_PARAMS_NUM_DELTA_POCS $(probe 'struct v4l2_ctrl_hevc_decode_params p; int i = sizeof(p.num_delta_pocs_of_ref_rps_idx);')"
} > "$OUT/config.h"
CFLAGS="-std=gnu11 -O2 -g -fPIC -fvisibility=hidden -Wall -Wextra -Wno-unused-parameter -I$OUT -I$SRC/src $(pkg-config --cflags libva libdrm)"
LIBS="$(pkg-config --libs libva libdrm) -lpthread"
objs=()
for f in driver diag api handles context convert decode surface buffer image \
	 codec_mpeg2 codec_h264 codec_hevc hevc_trace codec_vp8 codec_vp9 codec_av1; do
	cc $CFLAGS -c "$SRC/src/$f.c" -o "$OUT/$f.o"
	objs+=("$OUT/$f.o")
done
cc -shared -o "$OUT/v4l2_request_drv_video.so" "${objs[@]}" $LIBS
echo "built $OUT/v4l2_request_drv_video.so"
