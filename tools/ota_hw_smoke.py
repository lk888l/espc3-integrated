"""Read GameBox OTA status or explicitly exercise failure recovery on an isolated A/B test device."""
import argparse
import http.client
import json
import re
import tempfile
import time
from datetime import datetime, timezone
from pathlib import Path

from ota_release import SLOT_SIZE, manifest
from ota_upload import DeviceOta


def require(condition, message):
    if not condition:
        raise ValueError(message)


def details(status):
    return {key: status.get(key) for key in ("job", "state", "error", "running", "slot", "version", "received", "size")}


def test_image(directory):
    image = directory / "firmware.bin"
    require(8192 < image.stat().st_size <= SLOT_SIZE, "unexpected test image size")
    blob = image.read_bytes()
    meta = json.loads((directory / "manifest.json").read_text(encoding="utf-8"))
    require(meta.get("test_only") is True, "an isolated test_only release is required")
    require(meta == {**manifest(blob, meta["url"]), "test_only": True}, "test manifest does not match the image")
    require(len(blob) % 4096 == 0 and blob[-4096:-4094] == bytes([0xe7, 2]), "expected an RSA V2 signed test image")
    return blob, {name: meta[name] for name in ("version", "size", "sha256")}


def version_tuple(text):
    require(bool(re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", text)), "invalid device version")
    return tuple(map(int, text.split(".")))


def expect_http(action, code, reason):
    try:
        action()
    except ValueError as exc:
        require(str(exc) == f"HTTP {code}: {reason}", f"expected HTTP {code} {reason}, got {exc}")
        return {"http": code, "reason": reason}
    raise ValueError(f"unexpected acceptance, expected {reason}")


def wait_result(device, job, expected, seconds=110):
    until = time.monotonic() + seconds
    last = {}
    while time.monotonic() < until:
        try:
            last = device.request("status")
        except (OSError, ValueError, http.client.HTTPException):
            time.sleep(1)
            continue
        if last["job"] == job:
            if last["state"] == expected:
                return last
            if last["state"] in {"failed", "confirmed", "rolled_back", "canceled"}:
                raise ValueError(f"job ended in an unexpected state: {details(last)}")
        time.sleep(1)
    raise TimeoutError(f"job {job} did not reach {expected}; last observation {details(last)}")


def exercise(device, uart, baseline, blob, meta, evidence):
    base_version, base_slot = baseline["running"], baseline["slot"]
    require(not baseline["busy"] and base_slot in {"ota_0", "ota_1"}, "device must be idle on its A/B baseline")
    require(version_tuple(meta["version"]) > version_tuple(base_version), "test version must exceed the installed version")
    settings_keys = ("brightness", "motion", "header")
    before = uart.status()
    evidence["display_before"] = {name: before[name] for name in settings_keys}

    def step(name, result):
        evidence["checks"].append({"case": name, **result})
        print(name, json.dumps(result, ensure_ascii=False), flush=True)

    def assert_baseline(status):
        require((status["running"], status["slot"]) == (base_version, base_slot), "device did not return to the original slot/version")

    def code():
        text = uart.command("ota open")
        match = re.search(r"OTA CODE:\s*([0-9]{6})\b", text)
        require(match is not None, "device did not open a maintenance window")
        return match.group(1)

    def post_begin(metadata):
        return device.request("begin", "POST", metadata)

    step("unauthorized_begin", expect_http(lambda: post_begin(meta), 401, "ota_session_required"))
    pin = code()
    token = device.request("session", "POST", {"code": pin})["token"]
    step("one_time_code", expect_http(lambda: device.request("session", "POST", {"code": pin}), 401, "invalid_code"))
    device.token = token
    versions = [base_version]
    if version_tuple(base_version) != (0, 0, 0):
        versions.append("0.0.0")
    for value in versions:
        step("same_version" if value == base_version else "downgrade",
             expect_http(lambda: post_begin({**meta, "version": value}), 409, "invalid_version"))
    step("oversized", expect_http(lambda: post_begin({**meta, "size": SLOT_SIZE + 1}), 400, "invalid_manifest"))
    device.token = device.request("session", "POST", {"code": code()})["token"]
    job = post_begin(meta)["job"]
    try:
        # Bind the USB reset to the actual receiving device, even on a bench with multiple boards.
        serial_state = uart.command("ota status")
        require(re.search(rf"\bstate=receiving job={job}\b", serial_state), "USB port and HTTP target disagree on the active job")
        step("wrong_offset", expect_http(lambda: device.request(f"chunk?job={job}&offset=5", "POST", blob[:2048]),
                                         409, "wrong_offset"))
        received = device.request(f"chunk?job={job}&offset=0", "POST", blob[:8192])["received"]
        require(received == 8192, "partial upload acknowledgement mismatch")
        step("incomplete_finish", expect_http(lambda: device.request(f"finish?job={job}", "POST"), 409, "job_conflict"))
        uart.reset()
    except (Exception, KeyboardInterrupt):
        try:
            device.request(f"cancel?job={job}", "POST")
        except (OSError, ValueError, http.client.HTTPException):
            pass
        raise
    after_reset = wait_result(device, job, "failed")
    assert_baseline(after_reset)
    require(after_reset["error"] == "interrupted", "missing interrupted-write result")
    step("reset_during_write", details(after_reset))
    tampered = bytearray(blob)
    tampered[-4096 + 850] ^= 1
    rejection = expect_http(lambda: device.upload(bytes(tampered), code()), 409, "image_verification")
    status = device.request("status")
    require(status["job"] != job and status["state"] == "failed" and status["error"] == "image_verification"
            and status["version"] == meta["version"] and status["received"] == len(blob), "missing rejected image result")
    assert_baseline(status)
    step("damaged_signature", {**rejection, **details(status)})
    job = device.upload(blob, code())
    step("trial_committed", {"job": job, "version": meta["version"]})
    rollback = wait_result(device, job, "rolled_back")
    assert_baseline(rollback)
    require(rollback["version"] == meta["version"] and rollback["error"] == "boot_validation", "unexpected rollback reason")
    step("trial_rollback", details(rollback))
    after = uart.status()
    evidence["display_after"] = {name: after[name] for name in settings_keys}
    require(evidence["display_after"] == evidence["display_before"], "saved display settings changed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", required=True, help="device IPv4 address")
    parser.add_argument("--out", required=True, type=Path, help="new JSON evidence file")
    parser.add_argument("--exercise-faults", action="store_true", help="write the inactive slot, reset, and test rollback")
    parser.add_argument("--port", help="USB serial console on this same test device")
    parser.add_argument("--test-release", type=Path, help="release directory produced using --test-only")
    args = parser.parse_args()
    if args.exercise_faults and (not args.port or not args.test_release):
        parser.error("--exercise-faults requires --port and --test-release")
    evidence = {"started": datetime.now(timezone.utc).isoformat(), "host": args.host,
                "mode": "faults" if args.exercise_faults else "status", "checks": [], "passed": False}
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with args.out.open("x", encoding="utf-8") as report:
        try:
            device = DeviceOta(args.host)
            baseline = device.request("status")
            evidence["before"] = details(baseline)
            if args.exercise_faults:
                blob, meta = test_image(args.test_release)
                evidence["test_image"] = meta
                from serial_smoke import Device
                with tempfile.TemporaryDirectory(prefix="gamebox-ota-smoke-") as temp:
                    uart = Device(args.port, Path(temp) / "serial.log")
                    try:
                        exercise(device, uart, baseline, blob, meta, evidence)
                    finally:
                        uart.close()
                evidence["after"] = details(device.request("status"))
            evidence["passed"] = True
        except (Exception, KeyboardInterrupt) as exc:
            # A serial-console assertion can carry raw console output, including a live maintenance code.
            evidence["error"] = type(exc).__name__ if isinstance(exc, AssertionError) else str(exc).partition("\n")[0][:400] or type(exc).__name__
            raise SystemExit(evidence["error"]) from None
        finally:
            evidence["finished"] = datetime.now(timezone.utc).isoformat()
            json.dump(evidence, report, ensure_ascii=False, indent=2)
            report.write("\n")
    print(json.dumps(evidence.get("after", evidence["before"]), ensure_ascii=False))


if __name__ == "__main__":
    main()
