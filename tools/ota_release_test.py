"""Offline release and USB integrity checks using a disposable key and a completed OTA build."""
import argparse
import hashlib
import json
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric import rsa


def invoke(tool, *args, error=None):
    result = subprocess.run([sys.executable, str(Path(__file__).with_name(tool)), *map(str, args)],
                            capture_output=True, text=True)
    if (error is None and result.returncode) or (error and (not result.returncode or error not in result.stderr)):
        raise AssertionError(f"{tool} unexpectedly returned {result.returncode}\n{result.stdout}\n{result.stderr}")


def check(build, temp):
    key = rsa.generate_private_key(public_exponent=65537, key_size=3072)
    private, public = temp / "test.pem", temp / "public.pem"
    private.write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                          serialization.NoEncryption()))
    public.write_bytes(key.public_key().public_bytes(serialization.Encoding.PEM,
                                                     serialization.PublicFormat.SubjectPublicKeyInfo))
    package, release = temp / "usb.zip", temp / "release"
    args = ("--build", build, "--key", private, "--out", release, "--usb-out", package)
    invoke("ota_release.py", *args)
    invoke("ota_release.py", *args, error="already exists")
    invoke("ota_migrate.py", "--package", package, "--public-key", public)
    invoke("ota_migrate.py", "--build", build, "--release", release, "--public-key", public)
    with zipfile.ZipFile(package) as archive:
        files = {name: archive.read(name) for name in archive.namelist()}
    boot = bytearray(files["bootloader.bin"])
    boot[200] ^= 1
    files["bootloader.bin"] = boot
    for change_hash, error in ((False, "integrity failure"), (True, "invalid USB package signature")):
        if change_hash:
            record = json.loads(files["migration.json"])
            record["files"]["bootloader.bin"] = hashlib.sha256(boot).hexdigest()
            files["migration.json"] = json.dumps(record).encode()
        tampered = temp / "tampered.zip"
        with zipfile.ZipFile(tampered, "w") as archive:
            for name, data in files.items():
                archive.writestr(name, data)
        invoke("ota_migrate.py", "--package", tampered, "--public-key", public, error=error)
    app = release / "firmware.bin"
    signed = bytearray(app.read_bytes())
    signed[-4096 + 812] ^= 1  # Modify an RSA signature byte; preserve signed code and image headers.
    app.write_bytes(signed)
    meta = json.loads((release / "manifest.json").read_text())
    meta["sha256"] = hashlib.sha256(signed).hexdigest()
    (release / "manifest.json").write_text(json.dumps(meta))
    invoke("ota_migrate.py", "--build", build, "--release", release, "--public-key", public, error="non-zero exit")
    print("Verified release creation, immutable output, USB preflight, signed USB metadata and image-signature rejection.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    with tempfile.TemporaryDirectory(prefix="gamebox-ota-test-") as directory:
        check(parser.parse_args().build, Path(directory))
