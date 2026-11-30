"""Prepare or apply the one-time USB migration from GameBox factory to signed A/B OTA."""
import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path
from ota_release import CHIP, DUAL, LEGACY, espsecure, image_version, manifest, partitions, release_build


def validate(build, release, public_key):
    unsigned = release_build(build).read_bytes()
    app = release / "firmware.bin"
    signed = app.read_bytes()
    meta = json.loads((release / "manifest.json").read_text(encoding="utf-8"))
    if meta != manifest(signed, meta["url"]) or not signed.startswith(unsigned):
        raise ValueError("release manifest or baseline app does not match this build")
    espsecure("verify_signature", public_key, app)
    boot = build / "bootloader/bootloader.bin"
    table = build / "partition_table/partition-table.bin"
    ota = build / "ota_data_initial.bin"
    if not 0 < boot.stat().st_size <= 0x8000 or ota.read_bytes() != b"\xff" * 0x2000:
        raise ValueError("invalid first-boot artifacts")
    return [(0, boot), (0x8000, table), (0x10000, app), (0x3F0000, ota)]


def read_backup(port, command, destination):
    if sys.platform != "win32":
        subprocess.run([*command, "--after", "no_reset", "read_flash", "0", "ALL", str(destination)], check=True)
        return destination.read_bytes()
    # Bound the stub's unacknowledged data below the Windows USB serial queue.
    # Read through the supported esptool v4 loader API and verify the complete
    # result against the device digest before allowing any migration writes.
    import esptool
    import serial
    with serial.serial_for_url(port, baudrate=115200, timeout=3) as channel:
        channel.set_buffer_size(rx_size=128 * 1024, tx_size=64 * 1024)
        rom = esptool.detect_chip(channel)
        if rom.CHIP_NAME != "ESP32-C3" or rom.secure_download_mode:
            raise ValueError("expected an ESP32-C3 with normal download mode")
        stub = rom if rom.IS_STUB else rom.run_stub()
        if esptool.detect_flash_size(stub) != "4MB":
            raise ValueError("expected a 4 MiB flash device")
        stub.change_baud(460800)
        flash = bytearray()
        for offset in range(0, 0x400000, 32768):
            flash.extend(stub.read_flash(offset, 32768))
        if hashlib.md5(flash).hexdigest() != stub.flash_md5sum(0, len(flash)):
            raise ValueError("complete backup differs from device digest")
    return bytes(flash)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--build", type=Path, help="local build matching --release")
    source.add_argument("--package", type=Path, help="portable signed USB ZIP")
    parser.add_argument("--release", type=Path)
    parser.add_argument("--public-key", type=Path, required=True, help="trusted release verification PEM")
    parser.add_argument("--port")
    parser.add_argument("--backup", type=Path, help="new file for a complete, private recovery image")
    parser.add_argument("--use-existing-backup", action="store_true",
                        help="verify all 4 MiB against this device using an existing backup before writing")
    parser.add_argument("--apply", action="store_true", help="connect to hardware, back up, migrate, verify, and reset")
    parser.add_argument("--recover", action="store_true", help="recover a known GameBox A/B layout into signed ota_0")
    args = parser.parse_args()
    if bool(args.build) != bool(args.release):
        parser.error("--build and --release are used together")
    if args.apply and (not args.port or not args.backup):
        parser.error("--apply requires --port and --backup")
    with tempfile.TemporaryDirectory() as tmp:
        if args.package:
            from ota_bundle import unpack
            images = unpack(args.package, args.public_key, Path(tmp))
        else:
            images = validate(args.build, args.release, args.public_key)
        migrate(args, images)


def migrate(args, images):
    for offset, path in images:
        print(f"{offset:#08x} {path.stat().st_size:8d} {path}")
    if not args.apply:
        print("Dry run. No serial connection was opened.")
        return
    args.backup.parent.mkdir(parents=True, exist_ok=True)
    command = [sys.executable, "-m", "esptool", "--chip", CHIP, "--port", args.port, "--baud", "460800"]
    with tempfile.TemporaryDirectory(dir=args.backup.parent) as temp:
        tmp = Path(temp)
        saved = tmp / "flash.bin"
        if args.use_existing_backup:
            blob = args.backup.read_bytes()
            if len(blob) != 0x400000:
                raise ValueError("expected a complete 4 MiB flash backup")
            subprocess.run([*command, "--after", "no_reset", "verify_flash", "0", str(args.backup)], check=True)
        else:
            if args.backup.exists():
                raise ValueError("backup path exists, choose a new path or verify it with --use-existing-backup")
            blob = read_backup(args.port, command, saved)
            if len(blob) != 0x400000:
                raise ValueError("expected a 4 MiB device, refusing to flash")
            with args.backup.open("xb") as output:
                output.write(blob)
        print(f"Backup SHA-256 {hashlib.sha256(blob).hexdigest()}")
        layout = partitions(blob[0x8000:0x9000])
        if args.recover:
            if layout != DUAL:
                raise ValueError("--recover requires the known GameBox A/B layout")
        else:
            if layout != LEGACY:
                raise ValueError("device is not on the expected legacy factory layout")
            image_version(blob[0x10000:])
        nvs = tmp / "nvs.bin"
        nvs.write_bytes(blob[0x9000:0xF000])
        items = [arg for addr, path in images for arg in (hex(addr), str(path))]
        subprocess.run([*command, "--after", "no_reset", "write_flash", *items], check=True)
        subprocess.run([*command, "--after", "hard_reset", "verify_flash", *items, "0x9000", str(nvs)], check=True)
    print("USB write and NVS verification passed. Check ota status on the booted device for ota_0 and its version.")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError, zipfile.BadZipFile, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
