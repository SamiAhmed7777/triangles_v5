#!/usr/bin/env python3
"""CI-only synthetic TUF signing of real disposable NSIS fixture packages.
Uses only existing public test seed 41; never production keys or endpoints.
"""
import argparse
import hashlib
import json
import pathlib
import shutil
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey


def canonical(data):
    return json.dumps(data, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode()


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base",type=pathlib.Path,required=True)
    parser.add_argument("--old",type=pathlib.Path,required=True)
    parser.add_argument("--new",type=pathlib.Path,required=True)
    parser.add_argument("--out",type=pathlib.Path,required=True)
    a=parser.parse_args()
    a.out.mkdir()
    shutil.copy(a.base/"root.json",a.out/"root.json")
    shutil.copytree(a.base/"metadata",a.out/"metadata")
    (a.out/"targets").mkdir()
    root=json.loads((a.base/"root.json").read_text())
    metadata=json.loads((a.base/"metadata/targets.json").read_text())
    signature=metadata["signatures"][0]
    key_id=signature["keyid"]
    assert key_id in root["signed"]["roles"]["targets"]["keyids"]
    trusted=Ed25519PublicKey.from_public_bytes(bytes.fromhex(root["signed"]["keys"][key_id]["keyval"]["public"]))
    trusted.verify(bytes.fromhex(signature["sig"]),canonical(metadata["signed"]))
    key=Ed25519PrivateKey.from_private_bytes(bytes([41])*32)
    entries={}
    for version,package in (("6.2.6.8",a.old),("6.2.6.9",a.new)):
        assert package.name==f"Cryptographic-Triangles-{version}-win-x64-setup.exe"
        manifest=package.with_name(package.name+".managed.json")
        info=json.loads(manifest.read_text())
        payload=package.read_bytes()
        assert info["installer_sha256"]==hashlib.sha256(payload).hexdigest()
        assert info["installer_length"]==len(payload)
        for target,kind in ((package,"nsis"),(manifest,"nsis-inventory")):
            data=target.read_bytes()
            entries[target.name]={"length":len(data),"hashes":{"sha256":hashlib.sha256(data).hexdigest()},
                "custom":{"schema":1,"product":"triangles_v5","channel":"stable","platform":"windows-x64",
                          "package":kind,"version":version}}
            if package==a.new or target==manifest:
                shutil.copy(target,a.out/"targets"/target.name)
    metadata["signed"]["targets"]=entries
    signature["sig"]=key.sign(canonical(metadata["signed"])).hex()
    trusted.verify(bytes.fromhex(signature["sig"]),canonical(metadata["signed"]))
    (a.out/"metadata/targets.json").write_text(json.dumps(metadata),encoding="utf-8")


if __name__=="__main__":
    main()
