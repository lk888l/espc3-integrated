"""Portable, authenticated GameBox USB images and their fixed flash offsets."""
import hashlib
import json
import tempfile
import zipfile
from pathlib import Path

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import padding, rsa
from ota_release import CHIP, DUAL, PRODUCT, SLOT_SIZE, espsecure, manifest, partitions


OFFSETS = {"bootloader.bin": 0, "partition-table.bin": 0x8000, "firmware.bin": 0x10000,
           "ota_data_initial.bin": 0x3F0000}
SCRIPTS = ("ota_migrate.py", "ota_release.py", "ota_bundle.py")
LIMITS = {"bootloader.bin": 0x8000, "partition-table.bin": 4096, "firmware.bin": SLOT_SIZE,
          "ota_data_initial.bin": 8192, "manifest.json": 2048, "provenance.json": 4096, "README.txt": 16384,
          **{name: 65536 for name in SCRIPTS}}
PSS = padding.PSS(mgf=padding.MGF1(hashes.SHA256()), salt_length=32)
GUIDE = """ESP32-C3 GameBox / USB installation and recovery

Use Python with esptool 4.x, espsecure (included with esptool), cryptography
and a release public key obtained from the device owner. Keep the ZIP intact.
The same application firmware.bin is used for USB and for Wi-Fi OTA.

Prefer an independently trusted copy of ota_migrate.py. To use the included
scripts, first extract the ZIP, verify migration.json with the trusted key:
  openssl dgst -sha256 -verify release-public.pem -signature migration.sig -sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:32 migration.json
Then compare SHA-256 of all three *.py scripts with their signed entries
under files in migration.json before running them. No signing key is needed.

Host-only check (no connection):
  python ota_migrate.py --package gamebox-usb.zip --public-key release-public.pem
Migrate the original GameBox factory layout:
  python ota_migrate.py --package gamebox-usb.zip --public-key release-public.pem --port COM14 --backup before.bin --apply
Use the actual port and a new backup path. Store the backup privately.
To reset an already migrated device to signed ota_0, additionally pass
--recover. Both flows preserve and verify NVS and leave PHY data intact.
An interrupted USB write can be recovered over USB. Keep the verified
pre-write backup and use a stable power supply. After reset, check the
application status for the expected version in ota_0 and saved settings.
Only the signed application image is used for subsequent Wi-Fi updates.
"""


def make_bundle(output, build, release, key, version):
    files = {"bootloader.bin": (build / "bootloader/bootloader.bin").read_bytes(),
             "partition-table.bin": (build / "partition_table/partition-table.bin").read_bytes(),
             "ota_data_initial.bin": (build / "ota_data_initial.bin").read_bytes(),
             "firmware.bin": (release / "firmware.bin").read_bytes(),
             "manifest.json": (release / "manifest.json").read_bytes(),
             "provenance.json": (release / "provenance.json").read_bytes(),
             "README.txt": GUIDE.encode("utf-8")}
    for name in SCRIPTS:
        files[name] = Path(__file__).with_name(name).read_bytes()
    if any(len(data) > LIMITS[name] or not data for name, data in files.items()):
        raise ValueError("unexpected USB artifact size")
    if files["ota_data_initial.bin"] != b"\xff" * 8192 or partitions(files["partition-table.bin"]) != DUAL:
        raise ValueError("invalid first-boot partition data")
    record = {"format": 1, "product": PRODUCT, "target": CHIP, "version": version,
              "offsets": OFFSETS, "files": {name: hashlib.sha256(data).hexdigest() for name, data in files.items()}}
    data = (json.dumps(record, indent=2, sort_keys=True) + "\n").encode()
    signature = key.sign(data, PSS, hashes.SHA256())
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage = Path(tmp) / "usb.zip"
        with zipfile.ZipFile(stage, "x", zipfile.ZIP_DEFLATED) as package:
            for name, content in files.items():
                package.writestr(name, content)
            package.writestr("migration.json", data)
            package.writestr("migration.sig", signature)
        if output.exists():
            raise ValueError(f"USB bundle already exists: {output}")
        stage.rename(output)


def unpack(package_path, public_key, output):
    key = serialization.load_pem_public_key(public_key.read_bytes())
    if not isinstance(key, rsa.RSAPublicKey) or key.key_size != 3072:
        raise ValueError("expected a trusted RSA-3072 public key")
    with zipfile.ZipFile(package_path) as package:
        limits = {**LIMITS, "migration.json": 4096, "migration.sig": 384}
        names = package.namelist()
        if set(names) != set(limits) or len(names) != len(limits):
            raise ValueError("unexpected, missing, or duplicate USB package members")
        if any(package.getinfo(n).file_size > size for n, size in limits.items()):
            raise ValueError("oversized USB package member")
        data = package.read("migration.json")
        try:
            key.verify(package.read("migration.sig"), data, PSS, hashes.SHA256())
        except InvalidSignature as exc:
            raise ValueError("invalid USB package signature") from exc
        meta = json.loads(data)
        if (meta["format"] != 1 or meta["product"] != PRODUCT or meta["target"] != CHIP or
                meta["offsets"] != OFFSETS or set(meta["files"]) != set(LIMITS)):
            raise ValueError("unsupported USB package metadata")
        for name, sha in meta["files"].items():
            content = package.read(name)
            if not content or hashlib.sha256(content).hexdigest() != sha:
                raise ValueError(f"USB package integrity failure: {name}")
            if name in OFFSETS:
                (output / name).write_bytes(content)
        wireless = json.loads(package.read("manifest.json"))
    image = output / "firmware.bin"
    if wireless != manifest(image.read_bytes(), wireless["url"]) or wireless["version"] != meta["version"]:
        raise ValueError("wireless and USB release metadata do not match")
    espsecure("verify_signature", public_key, image)
    if partitions((output / "partition-table.bin").read_bytes()) != DUAL or (output / "ota_data_initial.bin").read_bytes() != b"\xff" * 8192:
        raise ValueError("unexpected first-boot partition data")
    return [(addr, output / name) for name, addr in OFFSETS.items()]
