"""Sign and publish a versioned GameBox release using the ESP-IDF Python environment."""
import argparse
import hashlib
import json
import re
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from urllib.parse import urlsplit


PRODUCT = "espc3_integrated"
CHIP = "esp32c3"
SLOT_SIZE = 0x1F0000
LEGACY = [(1, 2, 0x9000, 0x6000, "nvs"), (1, 1, 0xF000, 0x1000, "phy_init"),
          (0, 0, 0x10000, 0x300000, "factory")]
DUAL = LEGACY[:2] + [(0, 16, 0x10000, SLOT_SIZE, "ota_0"), (0, 17, 0x200000, SLOT_SIZE, "ota_1"),
                     (1, 0, 0x3F0000, 0x2000, "otadata")]


def partitions(blob):
    entries = []
    for offset in range(0, len(blob) - 31, 32):
        row = blob[offset:offset + 32]
        if row[:2] == b"\xeb\xeb" and row[16:] == hashlib.md5(blob[:offset]).digest():
            return entries
        magic, kind, subtype, addr, size, name, flags = struct.unpack("<2sBBII16sI", row)
        if magic != b"\xaa\x50" or flags:
            break
        entries.append((kind, subtype, addr, size, name.split(b"\0")[0].decode("ascii")))
    raise ValueError("invalid partition table or MD5")


def image_version(image):
    if len(image) < 288 or image[0] != 0xE9 or struct.unpack_from("<H", image, 12)[0] != 5:
        raise ValueError("expected an ESP32-C3 application image")
    if struct.unpack_from("<I", image, 32)[0] != 0xABCD5432:
        raise ValueError("missing IDF app description")
    name = image[80:112].split(b"\0", 1)[0].decode("ascii")
    version = image[48:80].split(b"\0", 1)[0].decode("ascii")
    if name != PRODUCT or len(version) > 31 or not re.fullmatch(r"(?:0|[1-9][0-9]*)(?:\.(?:0|[1-9][0-9]*)){2}", version):
        raise ValueError("wrong product or invalid major.minor.patch image version")
    if any(int(part) > 0xFFFFFFFF for part in version.split(".")):
        raise ValueError("version exceeds device field range")
    return version


def release_build(path, allow_test=False):
    desc = json.loads((path / "project_description.json").read_text(encoding="utf-8"))
    cfg = json.loads((path / "config/sdkconfig.json").read_text(encoding="utf-8"))
    if cfg.get("C3_OTA_TEST_FAIL_SELFTEST") and not allow_test:
        raise ValueError("self-test failure injection is enabled; exclude this build from production releases")
    required = ("SECURE_SIGNED_APPS_NO_SECURE_BOOT", "SECURE_SIGNED_APPS_RSA_SCHEME",
                "SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT", "BOOTLOADER_APP_ROLLBACK_ENABLE")
    if not all(cfg.get(k) for k in required) or any(cfg.get(k) for k in (
        "SECURE_BOOT", "SECURE_FLASH_ENC_ENABLED", "BOOTLOADER_APP_ANTI_ROLLBACK", "SECURE_BOOT_BUILD_SIGNED_BINARIES"
    )):
        raise ValueError("build must use the GameBox OTA defaults and external image signing")
    if desc["project_name"] != PRODUCT or desc["target"] != CHIP or cfg["ESPTOOLPY_FLASHSIZE"] != "4MB":
        raise ValueError("wrong build target, project, or flash size")
    if partitions((path / "partition_table/partition-table.bin").read_bytes()) != DUAL:
        raise ValueError("unexpected A/B partition layout")
    image = path / desc["app_bin"]
    if image_version(image.read_bytes()) != desc["project_version"]:
        raise ValueError("build metadata does not match the app version")
    return image


def espsecure(command, key, image, output=None):
    args = [sys.executable, "-m", "espsecure", command, "--version", "2", "--keyfile", str(key)]
    if output:
        args.extend(["--output", str(output)])
    subprocess.run([*args, str(image)], check=True)


def build_provenance(build, image):
    source = json.loads((build / "ota_provenance.json").read_text(encoding="utf-8"))
    files = {"unsigned_app": image, "bootloader": build / "bootloader/bootloader.bin",
             "partitions": build / "partition_table/partition-table.bin", "otadata": build / "ota_data_initial.bin"}
    hashes = {name: hashlib.sha256(path.read_bytes()).hexdigest() for name, path in files.items()}
    config = json.loads((build / "config/sdkconfig.json").read_text(encoding="utf-8"))
    config_sha = hashlib.sha256(json.dumps(config, separators=(",", ":"), sort_keys=True).encode()).hexdigest()
    if (source["format"] != 1 or source["product"] != PRODUCT or source["target"] != CHIP or
            source["build_sha256"] != hashes or source["sdkconfig_sha256"] != config_sha or
            source["version"] != image_version(image.read_bytes())):
        raise ValueError("build provenance does not match the completed build; rebuild before publishing")
    return source


def manifest(blob, url):
    if url != "firmware.bin":
        parsed = urlsplit(url)
        if (parsed.scheme != "https" or not parsed.hostname or parsed.username or parsed.password or parsed.fragment
                or not parsed.path.startswith("/") or len(url) >= 320
                or any(ord(c) < 33 or ord(c) > 126 or c in "\\@" for c in url)):
            raise ValueError("use firmware.bin or an absolute same-origin HTTPS artifact URL")
    if len(blob) > SLOT_SIZE:
        raise ValueError(f"signed image exceeds slot size {SLOT_SIZE}")
    return {"product": PRODUCT, "target": CHIP, "version": image_version(blob), "size": len(blob),
            "sha256": hashlib.sha256(blob).hexdigest(), "url": url}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--key", type=Path, required=True, help="release RSA-3072 private key outside the source tree")
    parser.add_argument("--out", type=Path, required=True, help="new immutable release directory")
    parser.add_argument("--url", default="firmware.bin")
    parser.add_argument("--test-only", action="store_true", help="package an isolated rollback-test image")
    parser.add_argument("--usb-out", type=Path, help="also create a signed portable first-install/recovery ZIP")
    args = parser.parse_args()
    from cryptography.hazmat.primitives.asymmetric import rsa
    from cryptography.hazmat.primitives.serialization import load_pem_private_key
    key = load_pem_private_key(args.key.read_bytes(), password=None)
    if not isinstance(key, rsa.RSAPrivateKey) or key.key_size != 3072:
        raise ValueError("GameBox OTA requires an RSA-3072 key")
    if args.out.exists():
        raise ValueError(f"release directory already exists: {args.out}")
    if args.usb_out and (args.test_only or args.usb_out.exists() or args.usb_out.resolve().is_relative_to(args.out.resolve())):
        raise ValueError("--usb-out requires a new archive path outside the wireless directory and a production build")
    image = release_build(args.build, allow_test=args.test_only)
    if args.test_only and not json.loads((args.build / "config/sdkconfig.json").read_text(encoding="utf-8")).get("C3_OTA_TEST_FAIL_SELFTEST"):
        raise ValueError("--test-only requires the dedicated first-boot failure injection build")
    provenance = build_provenance(args.build, image)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.out.parent) as temp:
        stage = Path(temp) / "release"
        stage.mkdir()
        output = stage / "firmware.bin"
        espsecure("sign_data", args.key, image, output)
        espsecure("verify_signature", args.key, output)
        metadata = manifest(output.read_bytes(), args.url)
        if args.test_only:
            metadata["test_only"] = True
        (stage / "manifest.json").write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
        provenance["signed_image_sha256"] = metadata["sha256"]
        (stage / "provenance.json").write_text(json.dumps(provenance, indent=2) + "\n", encoding="utf-8")
        if args.usb_out:
            from ota_bundle import make_bundle
            make_bundle(args.usb_out, args.build, stage, key, metadata["version"])
        stage.rename(args.out)
    print(f"Published {metadata['version']} ({metadata['size']} / {SLOT_SIZE} bytes) to {args.out}")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
