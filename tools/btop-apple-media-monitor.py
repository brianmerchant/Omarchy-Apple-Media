#!/usr/bin/env python3

import os
import re
import time
import signal
import argparse
import itertools
import tempfile
import select
from pathlib import Path
from collections import Counter

parser = argparse.ArgumentParser()
parser.add_argument("--seconds", type=int, default=45)
parser.add_argument("--publish", action="store_true")
args = parser.parse_args()

drivers = {
    "apple-ave": "AVE",
    "apple-prores": "ProRes",
    "apple-jpeg": "JPEG",
    "avd": "AVD",
    "apple-scaler": "Scaler",
    "apple-isp": "ISP",
}

devices = {}
counts = Counter()
minor_map = {}

for node in Path("/sys/class/video4linux").glob("video*"):
    dev = (node / "device").resolve()
    driver = (dev / "driver").resolve().name

    if driver not in drivers:
        continue

    minor = int((node / "dev").read_text().split(":")[1])

    if dev not in devices:
        devices[dev] = {
            "kind": drivers[driver],
            "minors": []
        }

    devices[dev]["minors"].append(minor)

engines = {}

for dev, info in sorted(devices.items()):
    kind = info["kind"]
    name = f"{kind}{counts[kind]}"
    counts[kind] += 1

    engines[name] = dev / "power"

    for minor in info["minors"]:
        minor_map[minor] = name

    print(name, dev.name, info["minors"])

if not engines:
    raise SystemExit("No Apple media engines detected")

instance = (
    Path("/sys/kernel/tracing/instances") /
    f"apple-media-monitor-{os.getpid()}"
)

instance.mkdir()

event = instance / "events/v4l2/v4l2_dqbuf"

def write(path, value):
    path.write_text(str(value) + "\n")

def terminate(signum, frame):
    raise KeyboardInterrupt

signal.signal(signal.SIGTERM, terminate)


def publish(rows):
    directory = Path("/run/btop-apple-media")

    lost = 0
    found = False

    for path in instance.glob("per_cpu/cpu*/stats"):
        for line in path.read_text().splitlines():
            match = re.match(
                r"\s*(?:overrun|commit overrun|dropped events):\s*(\d+)",
                line
            )

            if match:
                lost += int(match[1])
                found = True

    if not found:
        lost = -1

    with tempfile.NamedTemporaryFile(
        mode="w", dir=directory, delete=False
    ) as f:
        temporary = Path(f.name)
        f.write(f"v1 {time.monotonic_ns()} {lost}\n")
        f.write("\n".join(rows) + "\n")
        os.fchmod(f.fileno(), 0o644)

    os.replace(temporary, directory / "telemetry")

fd = None
enabled = False
pending = b""
totals = Counter()
last = Counter()
errors = Counter()

def drain():
    global pending

    for _ in range(16):
        try:
            data = os.read(fd, 65536)
        except BlockingIOError:
            break

        if not data:
            break

        pending += data
        lines = pending.split(b"\n")
        pending = lines.pop()

        for raw in lines:
            line = raw.decode(errors="replace")

            match = re.search(
                r"v4l2_dqbuf:.*?minor\s*=\s*(\d+)",
                line
            )

            if not match:
                continue

            name = minor_map.get(int(match[1]))

            if name is None:
                continue

            if "ERROR" in line:
                errors[name] += 1
                continue

            totals[name] += 1

            if "LAST" in line:
                last[name] += 1

try:
    write(instance / "tracing_on", 0)
    write(instance / "buffer_size_kb", 1024)

    minors = " || ".join(
        f"minor == {n}" for n in sorted(minor_map)
    )

    write(event / "filter",
          f"({minors}) && (type == 1 || type == 9)")

    write(instance / "trace", "")
    write(event / "enable", 1)
    enabled = True

    fd = os.open(
        instance / "trace_pipe",
        os.O_RDONLY | os.O_NONBLOCK
    )

    write(instance / "tracing_on", 1)

    active_before = {
        name: int((path / "runtime_active_time").read_text())
        for name, path in engines.items()
    }

    previous = Counter()
    previous_last = Counter()
    previous_errors = Counter()
    before = time.monotonic()

    print("\n=== Live Apple media telemetry ===")
    print("Backend: trace_pipe")

    for _ in (itertools.count() if args.seconds == 0 else range(args.seconds)):
        deadline = before + 1

        while time.monotonic() < deadline:
            remaining = max(0, deadline - time.monotonic())

            if select.select([fd], [], [], remaining)[0]:
                drain()

        drain()

        now = time.monotonic()
        elapsed = now - before

        rows = []
        print("\n--- Sample ---")

        for name, path in engines.items():
            status = (path / "runtime_status").read_text().strip()
            active = int((path / "runtime_active_time").read_text())

            residency = max(0, min(
                100,
                (active - active_before[name]) / (elapsed * 10)
            ))

            rate = (totals[name] - previous[name]) / elapsed

            print(
                f"{name:8s} "
                f"{rate:7.1f} buf/s "
                f"{residency:5.1f}% active "
                f"{status:10s} "
                f"LAST={last[name] - previous_last[name]} "
                f"ERR={errors[name] - previous_errors[name]}"
            )

            rows.append(
                f"{name} {rate:.2f} {residency:.2f} {status} "
                f"{last[name] - previous_last[name]} "
                f"{errors[name] - previous_errors[name]}"
            )

            active_before[name] = active

        if args.publish:
            publish(rows)

        previous = totals.copy()
        previous_last = last.copy()
        previous_errors = errors.copy()
        before = now

    print("\n=== Total capture buffers ===")

    for name in engines:
        print(name, totals[name])

    print("\n=== Trace buffer loss statistics ===")

    for path in sorted(instance.glob("per_cpu/cpu*/stats")):
        for line in path.read_text().splitlines():
            if "overrun" in line or "dropped events" in line:
                print(path.parent.name, line)

except KeyboardInterrupt:
    pass

finally:
    write(instance / "tracing_on", 0)

    if fd is not None:
        os.close(fd)

    if enabled:
        write(event / "enable", 0)

    instance.rmdir()
    print("Tracing instance removed")
