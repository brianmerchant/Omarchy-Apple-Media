import concurrent.futures
import json
import re
import shutil
import subprocess
import tempfile
import time

from pathlib import Path
from fractions import Fraction

SRC = Path.home() / "Projects/aurora-prores/test-media/benchmark-4k60.mp4"
WIDTH = 3840
HEIGHT = 2160
FPS = 60
TOTAL = 480
HALF = 240
FRAME_BYTES = WIDTH * HEIGHT * 3 // 2

OUT = Path(tempfile.mkdtemp(
    prefix="h264-segment-test.", dir=Path.cwd()))

FF = [
    "ffmpeg", "-nostdin", "-hide_banner",
    "-nostats", "-xerror", "-y"
]

def run(args, name):
    log = OUT / (name + ".log")
    try:
        with log.open("w") as f:
            subprocess.run(
                args, stdout=f, stderr=subprocess.STDOUT,
                check=True, timeout=180)
    finally:
        print(log.read_text(), flush=True)

def encode(raw, output, frames, name):
    run(FF + [
        "-f", "rawvideo",
        "-pixel_format", "nv12",
        "-video_size", "3840x2160",
        "-framerate", "60",
        "-i", str(raw),
        "-frames:v", str(frames),
        "-an", "-vf", "setsar=16/15",
        "-c:v", "h264_v4l2m2m",
        "-pix_fmt", "nv12",
        "-b:v", "30M",
        "-g", "120", "-bf", "0",
        "-fps_mode", "passthrough",
        "-video_track_timescale", "60000",
        str(output)
    ], name)

def probe(path):
    result = subprocess.check_output([
        "ffprobe", "-v", "error",
        "-select_streams", "v:0",
        "-show_streams", "-show_data_hash", "sha256",
        "-of", "json", str(path)
    ], text=True)

    return json.loads(result)["streams"][0]

def decoded_hashes(path, expected):
    result = subprocess.check_output(FF + [
        "-v", "error", "-copyts",
        "-hwaccel", "none", "-i", str(path),
        "-map", "0:v:0", "-an",
        "-fps_mode", "passthrough",
        "-c:v", "rawvideo",
        "-pix_fmt", "yuv420p",
        "-enc_time_base", "1:60",
        "-f", "framemd5", "-"
    ], text=True, timeout=180)

    tb = None
    rows = []

    for line in result.splitlines():
        if line.startswith("#tb 0:"):
            tb = Fraction(line.split(":")[1].strip())
        elif line and not line.startswith("#"):
            rows.append([x.strip() for x in line.split(",")])

    assert tb is not None
    assert len(rows) == expected, (path, len(rows))

    for i, row in enumerate(rows):
        assert int(row[2]) * tb == Fraction(i, FPS), (
            path, i, row)

    return [row[-1] for row in rows]

def first_idr(path):
    data = subprocess.check_output(FF + [
        "-v", "error", "-i", str(path),
        "-map", "0:v:0", "-frames:v", "1",
        "-c:v", "copy",
        "-bsf:v", "h264_mp4toannexb",
        "-f", "h264", "-"
    ], timeout=30)

    types = [
        nal[0] & 31
        for nal in re.split(rb"\x00\x00\x01", data)[1:]
        if nal
    ]

    assert 5 in types, (path, types)
    print("Segment begins with IDR: PASS", path.name)

def devices(name):
    return set(re.findall(
        r"Using device (/dev/video\d+)",
        (OUT / (name + ".log")).read_text()))

print("Output directory:", OUT, flush=True)

assert shutil.disk_usage("/dev/shm").free >= 14 * 1024**3

with tempfile.TemporaryDirectory(
        prefix="h264-segments.", dir="/dev/shm") as tmp:

    ram = Path(tmp)
    raw = ram / "source.raw"

    print("=== Decode source once ===", flush=True)

    run(FF + [
        "-hwaccel", "none", "-i", str(SRC),
        "-map", "0:v:0", "-frames:v", str(TOTAL),
        "-an", "-pix_fmt", "nv12",
        "-c:v", "rawvideo", "-f", "rawvideo",
        str(raw)
    ], "prepare")

    assert raw.stat().st_size == TOTAL * FRAME_BYTES

    parts = [ram / "part0.raw", ram / "part1.raw"]

    for n, part in enumerate(parts):
        subprocess.run([
            "dd", "if=" + str(raw), "of=" + str(part),
            "bs=" + str(FRAME_BYTES),
            "skip=" + str(n * HALF),
            "count=" + str(HALF),
            "iflag=fullblock", "status=none"
        ], check=True)

        assert part.stat().st_size == HALF * FRAME_BYTES

    print("=== Continuous single-engine baseline ===", flush=True)

    start = time.monotonic()

    encode(raw, ram / "single.mp4", TOTAL, "single")

    single_time = time.monotonic() - start

    print("=== Sequential segment baseline ===", flush=True)

    start = time.monotonic()

    for n in range(2):
        encode(parts[n], ram / f"seq{n}.mp4",
               HALF, f"seq{n}")

    sequential_time = time.monotonic() - start

    print("=== Concurrent dual-engine segments ===", flush=True)

    start = time.monotonic()

    with concurrent.futures.ThreadPoolExecutor(
            max_workers=2) as pool:

        jobs = [
            pool.submit(
                encode, parts[n], ram / f"seg{n}.mp4",
                HALF, f"seg{n}")
            for n in range(2)
        ]

        for job in jobs:
            job.result()

    dual_time = time.monotonic() - start

    a = devices("seg0")
    b = devices("seg1")

    assert len(a) == len(b) == 1
    assert a.isdisjoint(b), (a, b)

    print("Segment 0 engine:", a)
    print("Segment 1 engine:", b)

    print("=== Verify independently decodable segments ===")

    for n in range(2):
        first_idr(ram / f"seg{n}.mp4")

    a = probe(ram / "seg0.mp4")
    b = probe(ram / "seg1.mp4")

    for key in [
        "codec_name", "profile", "width", "height",
        "pix_fmt", "level", "sample_aspect_ratio",
        "extradata_hash"
    ]:
        assert key in a and key in b, key
        assert a[key] == b[key], (key, a[key], b[key])

    print("Matching codec configuration: PASS")

    playlist = ram / "segments.ffconcat"
    playlist.write_text(
        "ffconcat version 1.0\n"
        "file seg0.mp4\n"
        "duration 4.0\n"
        "file seg1.mp4\n")

    print("=== Join compressed segments without re-encoding ===")

    start = time.monotonic()

    run(FF + [
        "-f", "concat", "-safe", "0",
        "-i", str(playlist),
        "-map", "0:v:0", "-c:v", "copy",
        "-video_track_timescale", "60000",
        str(ram / "dual.mp4")
    ], "merge")

    merge_time = time.monotonic() - start

    print("=== Verify frame order and timestamps ===")

    first = decoded_hashes(ram / "seg0.mp4", HALF)
    second = decoded_hashes(ram / "seg1.mp4", HALF)
    merged = decoded_hashes(ram / "dual.mp4", TOTAL)

    assert merged == first + second
    decoded_hashes(ram / "single.mp4", TOTAL)

    print("Independent segment decoding: PASS")
    print("Merged decoded frame integrity: PASS")
    print("Continuous 60 FPS timestamps: PASS")
    print("480 output frames: PASS")

    print("=== Performance results ===")

    print(f"Continuous single engine: {TOTAL/single_time:.2f} FPS")
    print(f"Sequential segments:      {TOTAL/sequential_time:.2f} FPS")
    print(f"Parallel segments:        {TOTAL/dual_time:.2f} FPS")
    print(f"Parallel including merge: {TOTAL/(dual_time+merge_time):.2f} FPS")
    print(f"Single engine time:       {single_time:.3f} seconds")
    print(f"Sequential segment time:  {sequential_time:.3f} seconds")
    print(f"Parallel segment time:    {dual_time:.3f} seconds")
    print(f"Merge time:               {merge_time:.3f} seconds")
    print(f"Parallel scaling:         {sequential_time/dual_time:.3f}x")
    print(f"Total export speedup:     {single_time/(dual_time+merge_time):.3f}x")

    shutil.copy2(ram / "dual.mp4", OUT / "dual.mp4")
    shutil.copy2(ram / "single.mp4", OUT / "single.mp4")

    print("Final video:", OUT / "dual.mp4")
    print("=== H.264 SEGMENT DISPATCH: PASS ===")
