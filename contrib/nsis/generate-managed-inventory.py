#!/usr/bin/env python3
"""Generate the Classic managed-file inventory from an exact NSIS extraction.

Run on the disposable Windows packaging runner after stage-only extraction
of the final installer. The output is a separate TUF target, signed by the
normal release publisher; this script never accesses any signing keys.
"""
import argparse
import hashlib
import json
import os
import pathlib
import re
import stat

MAX_FILE = 512 * 1024 * 1024
MAX_TOTAL = 2 * 1024 * 1024 * 1024


def hash_file(path):
    size = 0
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            size += len(block)
            if size > MAX_FILE:
                raise ValueError(f"file exceeds size bound: {path}")
            digest.update(block)
    return digest.hexdigest(), size


def reject_link(path):
    info = path.lstat()
    if stat.S_ISLNK(info.st_mode) or (
        getattr(info, "st_file_attributes", 0) & getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
    ):
        raise ValueError(f"link/reparse point is not managed content: {path}")
    if stat.S_ISREG(info.st_mode) and info.st_nlink != 1:
        raise ValueError(f"hardlink is not managed content: {path}")
    return info


def build_inventory(installer, stage):
    matched = re.fullmatch(
        r"Cryptographic-Triangles-((?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){3})-win-x64-setup\.exe",
        installer.name,
    )
    if not matched:
        raise ValueError("installer filename must be the canonical Classic Windows target")
    if not stat.S_ISREG(reject_link(installer).st_mode) or not stat.S_ISDIR(reject_link(stage).st_mode):
        raise ValueError("installer and stage must be a regular file and ordinary directory")
    installer_hash, installer_length = hash_file(installer)
    if not installer_length:
        raise ValueError("empty installer")
    files, seen = [], set()
    total = 0
    for root, dirs, names in os.walk(stage, followlinks=False):
        for item in dirs:
            if not stat.S_ISDIR(reject_link(pathlib.Path(root) / item).st_mode):
                raise ValueError("non-directory stage entry")
        for name in sorted(names):
            item = pathlib.Path(root) / name
            info = reject_link(item)
            if not stat.S_ISREG(info.st_mode):
                raise ValueError("nonregular stage entry")
            relative = item.relative_to(stage).as_posix()
            if not relative.isascii() or len(relative) > 240 or any(
                not part or part in (".", "..") or part.endswith((".", " ")) or
                any(ord(c) < 32 or c in '\\:*?"<>|' for c in part)
                for part in relative.split("/")
            ):
                raise ValueError(f"unsupported stage path: {relative}")
            folded = relative.lower()
            if folded in seen:
                raise ValueError(f"duplicate case-insensitive path: {relative}")
            seen.add(folded)
            digest, length = hash_file(item)
            if info.st_size != length:
                raise ValueError(f"stage content changed while hashing: {relative}")
            total += length
            if total > MAX_TOTAL or len(files) >= 4096:
                raise ValueError("inventory exceeds bounds")
            files.append({"path": relative, "sha256": digest, "length": length})
    if not {"triangles-qt.exe", "uninstall.exe"}.issubset(seen):
        raise ValueError("stage lacks wallet or uninstaller")
    return {
        "schema": 1, "product": "triangles_v5", "channel": "stable",
        "platform": "windows-x64", "package": "nsis", "version": matched.group(1),
        "installer": installer.name, "installer_sha256": installer_hash,
        "installer_length": installer_length, "files": sorted(files, key=lambda x: x["path"]),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--installer", type=pathlib.Path, required=True)
    parser.add_argument("--stage", type=pathlib.Path, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    if args.output.name != args.installer.name + ".managed.json":
        parser.error("output must use the canonical inventory target name")
    stage = args.stage.absolute()
    output = args.output.absolute()
    if stage == output or stage in output.parents:
        parser.error("inventory must not be written inside the managed stage")
    data = json.dumps(build_inventory(args.installer, args.stage), sort_keys=True, separators=(",", ":")).encode("utf-8")
    if len(data) > 1024 * 1024:
        raise ValueError("inventory manifest exceeds bound")
    with args.output.open("xb") as stream:
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())


if __name__ == "__main__":
    main()
