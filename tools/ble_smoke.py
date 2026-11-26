#!/usr/bin/env python3
"""Exercise the GameBox v1 service on an OS-paired board. Requires bleak."""
import argparse
import asyncio
import json

from bleak import BleakClient, BleakScanner


SERVICE = "7f510001-1b15-4c63-9e37-7bd1c340c300"
WRITE = "7f510002-1b15-4c63-9e37-7bd1c340c300"
NOTIFY = "7f510003-1b15-4c63-9e37-7bd1c340c300"


class Commands:
    def __init__(self, client):
        self.client = client
        self.frames = asyncio.Queue()
        self.request_id = 0

    def notify(self, _, value):
        self.frames.put_nowait(bytes(value))

    async def request(self, op, **fields):
        self.request_id = self.request_id % 255 + 1
        payload = json.dumps({"v": 1, "op": op, **fields}, separators=(",", ":")).encode()
        for seq, offset in enumerate(range(0, len(payload), 17)):
            chunk = payload[offset:offset + 17]
            flags = int(offset == 0) | (2 if offset + len(chunk) == len(payload) else 0)
            packet = bytes((flags, self.request_id, seq)) + chunk
            await self.client.write_gatt_char(WRITE, packet, response=True)

        data = bytearray()
        for seq in range(256):
            frame = await asyncio.wait_for(self.frames.get(), 20)
            if not 4 <= len(frame) <= 20:
                raise ValueError("Invalid notification length")
            flags, reply_id, sequence = frame[:3]
            if reply_id != self.request_id or sequence != seq or flags > 3 or bool(flags & 1) != (seq == 0):
                raise ValueError("Unexpected frame header")
            data.extend(frame[3:])
            if len(data) > 3072:
                raise ValueError("Response exceeds v1 limit")
            if flags & 2:
                reply = json.loads(data.decode("utf-8"))
                assert reply["v"] == 1
                return reply
        raise ValueError("Missing final fragment")

    async def read(self, op):
        reply = await self.request(op)
        if reply["ok"] is not True:
            raise RuntimeError(f"{op} returned {reply['error']}")
        return reply["data"]


async def check(name):
    target = await BleakScanner.find_device_by_filter(
        lambda dev, ad: (ad.local_name or dev.name) == name and SERVICE in ad.service_uuids,
        timeout=20,
    )
    if not target:
        raise RuntimeError(f"Did not discover {name} advertising the GameBox service")
    async with BleakClient(target, timeout=30) as client:
        assert client.services.get_service(SERVICE)
        cmd = Commands(client)
        await client.start_notify(NOTIFY, cmd.notify)
        settings = await cmd.read("settings.get")
        assert settings["brightness"] in range(4) and settings["motion"] in range(3)
        assert settings["header"] in range(4)
        status = await cmd.read("wifi.status")
        assert isinstance(status["station"]["connected"], bool)
        networks = (await cmd.read("wifi.scan"))["networks"]
        assert len(networks) <= 12
        assert all(a["rssi"] >= b["rssi"] for a, b in zip(networks, networks[1:]))
        assert all(ap["security"] in ("open", "psk", "unsupported") for ap in networks)
        assert (await cmd.request("settings.get", v=2))["error"] == "unsupported_version"
        print(f"{name}: settings, station status, scan ({len(networks)} networks), version handling passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--name", required=True, help="full advertised name, e.g. C3-GameBox-ABCD")
    asyncio.run(check(parser.parse_args().name))
