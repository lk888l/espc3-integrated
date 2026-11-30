"""Capture build-time source/configuration identities without publishing workstation paths."""
import hashlib
import json
import os
import subprocess
import sys
from pathlib import Path


def git(path, *args):
    return subprocess.check_output(["git", "-C", str(path), *args], stderr=subprocess.DEVNULL)


def checkout(path):
    try:
        commit = git(path, "rev-parse", "HEAD").decode("ascii").strip()
    except (OSError, subprocess.CalledProcessError):
        return {"commit": None, "dirty": None, "changes_sha256": None}
    digest = hashlib.sha256()
    changes = git(path, "diff", "--no-ext-diff", "--binary", "--submodule=diff", "HEAD", "--")
    digest.update(changes)
    untracked = git(path, "ls-files", "--others", "--exclude-standard", "-z").split(b"\0")
    for name in sorted(filter(None, untracked)):
        source = path / os.fsdecode(name)
        if source.is_file():
            digest.update(name + b"\0" + hashlib.sha256(source.read_bytes()).digest())
    return {"commit": commit, "dirty": bool(changes or any(untracked)), "changes_sha256": digest.hexdigest()}


def capture(build):
    desc = json.loads((build / "project_description.json").read_text(encoding="utf-8"))
    compiler = desc["c_compiler"]
    config = json.loads((build / "config/sdkconfig.json").read_text(encoding="utf-8"))
    config_bytes = json.dumps(config, separators=(",", ":"), sort_keys=True).encode()
    binaries = {"unsigned_app": desc["app_bin"], "bootloader": "bootloader/bootloader.bin",
                "partitions": "partition_table/partition-table.bin", "otadata": "ota_data_initial.bin"}
    hashes = {name: hashlib.sha256((build / path).read_bytes()).hexdigest() for name, path in binaries.items()}
    data = {"format": 1, "product": desc["project_name"], "target": desc["target"], "version": desc["project_version"],
            "source": checkout(Path(desc["project_path"])), "sdk": {"version": desc["git_revision"],
            **checkout(Path(desc["idf_path"]))}, "compiler": {
                "target": subprocess.check_output([compiler, "-dumpmachine"], text=True).strip(),
                "version": subprocess.check_output([compiler, "-dumpfullversion", "-dumpversion"], text=True).strip()},
            "sdkconfig_sha256": hashlib.sha256(config_bytes).hexdigest(), "build_sha256": hashes}
    output = build / "ota_provenance.json"
    tmp = output.with_suffix(".json.tmp")
    tmp.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")
    tmp.replace(output)


if __name__ == "__main__":
    capture(Path(sys.argv[1]))
