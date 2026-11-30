"""Install a signed GameBox release on a local device and verify the first boot."""
import argparse
import getpass
import hashlib
import http.client
import ipaddress
import json
import sys
import time
from pathlib import Path

from ota_release import SLOT_SIZE, image_version


class DeviceOta:
    def __init__(self, host):
        self.host = str(ipaddress.IPv4Address(host))
        self.token = None

    def request(self, path, method="GET", data=None):
        connection = http.client.HTTPConnection(self.host, timeout=35)
        headers = {"Authorization": "Bearer " + self.token} if self.token else {}
        if isinstance(data, bytes):
            headers["Content-Type"] = "application/octet-stream"
        elif data is not None:
            headers["Content-Type"] = "application/json"
            data = json.dumps(data).encode("ascii")
        try:
            connection.request(method, "/api/v1/ota/" + path, data, headers)
            response = connection.getresponse()
            body = json.loads(response.read(2048))
            if response.status // 100 != 2:
                raise ValueError(f"HTTP {response.status}: {body.get('error','unknown')}")
            return body
        finally:
            connection.close()

    def upload(self, image, code, progress=None):
        version = image_version(image)
        if len(image) > SLOT_SIZE:
            raise ValueError("image exceeds the OTA slot")
        self.token = self.request("session", "POST", {"code": code})["token"]
        metadata = {"version": version, "size": len(image), "sha256": hashlib.sha256(image).hexdigest()}
        job = self.request("begin", "POST", metadata)["job"]
        try:
            for offset in range(0, len(image), 16384):
                block = image[offset:offset + 16384]
                ack = self.request(f"chunk?job={job}&offset={offset}", "POST", block)
                if ack["received"] != offset + len(block):
                    raise ValueError("device offset disagrees with sender")
                if progress:
                    progress(ack["received"], len(image))
        except (Exception, KeyboardInterrupt):
            try:
                self.request(f"cancel?job={job}", "POST")
            except (ValueError, OSError, http.client.HTTPException):
                pass
            raise
        try:
            self.request(f"finish?job={job}", "POST")
        except (OSError, http.client.HTTPException):
            pass  # The device can reboot before the HTTP reply arrives. Read back the result.
        self.token = None
        return job

    def wait_boot(self, job, version, seconds=100):
        until = time.monotonic() + seconds
        while time.monotonic() < until:
            time.sleep(1)
            try:
                result = self.request("status")
            except (ValueError, OSError, http.client.HTTPException):
                continue
            if result["job"] != job:
                continue
            if result["state"] == "confirmed" and result["running"] == version:
                return result
            if result["state"] in {"failed", "rolled_back", "canceled"}:
                raise ValueError(f"{result['state']}: {result['error']}; running {result['running']} in {result['slot']}")
        raise TimeoutError("first boot has not been confirmed. Reconnect to the device and query status")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="192.168.4.1", help="device IPv4 address")
    parser.add_argument("firmware", type=Path, nargs="?", help="signed application .bin; omit to query status")
    args = parser.parse_args()
    device = DeviceOta(args.host)
    print(json.dumps(device.request("status"), ensure_ascii=False))
    if args.firmware:
        if args.firmware.stat().st_size > SLOT_SIZE:
            raise ValueError("image exceeds the OTA slot")
        image = args.firmware.read_bytes()
        version = image_version(image)
        print(f"Install {version} ({len(image)} bytes) on {args.host}")
        code = getpass.getpass("Enter the six-digit firmware update code on the device: ")
        job = device.upload(image, code, lambda n, total: print(f"\r{100*n//total}%", end="", flush=True))
        print(f"\nWaiting for job {job} to boot")
        print(json.dumps(device.wait_boot(job, version), ensure_ascii=False))


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, http.client.HTTPException) as error:
        sys.exit(str(error))
