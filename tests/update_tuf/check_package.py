"""Offline acceptance for an extracted Classic GUI package or Windows ZIP."""
import argparse
import hashlib
import json
from datetime import datetime, timezone
from pathlib import Path
import stat
import zipfile

ROOT = "trust/triangles_v5-update-root.json"
# Independently pin the reviewed bytes, never derive this from the build input.
SHA256 = "9772bc1b19da3edad328839d6ecd185e4d225b2750087dd50c899c4b9c0349f1"
WALLETS = {"windows": "triangles-qt.exe", "linux": "triangles-qt", "macos": "Triangles-Qt"}


def verify_root(data):
    if hashlib.sha256(data).hexdigest() != SHA256:
        raise ValueError(f"unexpected production root SHA256 in {ROOT}")
    expires = json.loads(data)["signed"]["expires"]
    if datetime.fromisoformat(expires.replace("Z", "+00:00")) <= datetime.now(timezone.utc):
        raise ValueError("production root expired")


def check(platform, path, inventory=None):
    required = [WALLETS[platform], "tri-update-verifier"]
    if platform == "windows":
        required[1] += ".exe"
        required.append("tri-update-coordinator.exe")
    if platform == "windows" and path.is_file():
        with zipfile.ZipFile(path) as archive:
            for name in required + [ROOT]:
                matches = [i for i in archive.infolist()
                           if i.filename.replace("\\", "/").casefold() == name.casefold()]
                if len(matches) != 1 or matches[0].filename.replace("\\", "/") != name:
                    raise ValueError(f"missing or ambiguous ZIP entry {name}")
                entry = matches[0]
                if not entry.file_size or stat.S_ISLNK(entry.external_attr >> 16):
                    raise ValueError(f"invalid ZIP entry {name}")
                if name == ROOT:
                    verify_root(archive.read(entry))
        return

    if (path / "trust").is_symlink():
        raise ValueError("linked trust directory")
    for name in required + [ROOT]:
        item = path / name
        if item.is_symlink() or not item.is_file() or not item.stat().st_size:
            raise ValueError(f"missing or invalid {item}")
    data = (path / ROOT).read_bytes()
    verify_root(data)
    if inventory is not None:
        files = json.loads(inventory.read_bytes())["files"]
        entries = [f for f in files if f["path"].casefold() == ROOT.casefold()]
        if entries != [{"path": ROOT, "length": len(data), "sha256": SHA256}]:
            raise ValueError("managed inventory lacks the exact production root")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=WALLETS)
    parser.add_argument("path", type=Path, help="wallet executable directory or Windows ZIP")
    parser.add_argument("--inventory", type=Path, help="NSIS stage-only inventory")
    args = parser.parse_args()
    if args.inventory and (args.platform != "windows" or not args.path.is_dir()):
        parser.error("--inventory requires an extracted Windows stage")
    check(args.platform, args.path, args.inventory)
