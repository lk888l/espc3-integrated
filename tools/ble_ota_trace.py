"""Record GameBox BLE OTA progress and internal heap over the USB console without resetting the board."""
import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import re
import time

import serial
from serial_smoke import MonitorSerial


def sample(port):
    port.reset_input_buffer()
    port.write(b"\x15ota status\r")
    until = time.monotonic() + 1.5
    payload = bytearray()
    while time.monotonic() < until and b" https_configured=" not in payload:
        payload.extend(port.read(2048))
    match = re.search(rb"state=(\w+) job=(\d+) received=(\d+) size=(\d+) running=([.\d]+) slot=(ota_[01]) version=([.\d]*) error=(\w*)", payload)
    if not match:
        return None
    state, job, received, size, running, slot, version, error = (s.decode() for s in match.groups())
    port.write(b"\x15status\r")
    until = time.monotonic() + 1.5
    stats = bytearray()
    while time.monotonic() < until and b"internal_min=" not in stats:
        stats.extend(port.read(2048))
    memory = re.search(rb"heap=(\d+) min=(\d+) wifi=(\d+)[^\r\n]* internal_min=(\d+)\r?\n", stats)
    if not memory:
        return None
    heap, minimum, wifi, internal = map(int, memory.groups())
    return dict(utc=datetime.now(timezone.utc).isoformat(), state=state, job=int(job), received=int(received),
                size=int(size), running=running, slot=slot, version=version, error=error,
                heap=heap, minimum_heap=minimum, minimum_internal_heap=internal, wifi=wifi)


def monitor(args):
    started = time.monotonic()
    attempts = {}
    link = MonitorSerial()
    link.port, link.baudrate, link.timeout = args.port, 115200, 0.1
    link.dtr = link.rts = False
    with args.out.open("x", encoding="utf-8", buffering=1) as output:
        try:
            while time.monotonic() - started < args.timeout:
                try:
                    if not link.is_open:
                        link.open()
                    record = sample(link)
                except (OSError, serial.SerialException):
                    link.close()  # Native USB may re-enumerate when the application restarts.
                    record = None
                if record:
                    print(json.dumps(record), file=output)
                    job = record["job"]
                    if record["version"] == args.target:
                        if record["state"] == "receiving":
                            attempts.setdefault(job, time.monotonic())
                        elif job in attempts and record["state"] in ("confirmed", "rolled_back", "failed"):
                            elapsed = time.monotonic() - attempts[job]
                            print(f'{record["state"]} job={job} running={record["running"]} slot={record["slot"]} observed={elapsed:.1f}s')
                            return record["state"] == args.expect
                time.sleep(1)
        finally:
            link.close()
    raise TimeoutError(f"No terminal result for {args.target}. Samples: {args.out}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--target", required=True, help="target image major.minor.patch")
    parser.add_argument("--expect", choices=("confirmed", "rolled_back"), default="confirmed")
    parser.add_argument("--out", required=True, type=Path, help="new JSON Lines file")
    parser.add_argument("--timeout", type=int, default=3600)
    raise SystemExit(0 if monitor(parser.parse_args()) else 1)
