#!/usr/bin/env python3
"""Read-only fixture assertions for the isolated classic address-index upgrade.
Use only with a disposable daemon bound to loopback. The expected JSON is
independent fixture data, NOT a snapshot of the possibly defective index.
"""
import argparse
import json
import pathlib
import subprocess


def canonical_utxos(rows):
    return sorted((r["txid"], r["outputIndex"], r["satoshis"], r["height"])
                  for r in rows)


def require(actual, expected, label):
    if actual != expected:
        raise AssertionError(f"{label}: expected {expected!r}, got {actual!r}")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--cli", required=True, type=pathlib.Path)
    p.add_argument("--datadir", required=True, type=pathlib.Path)
    p.add_argument("--rpcport", required=True, type=int)
    p.add_argument("--expected", required=True, type=pathlib.Path)
    args = p.parse_args()
    if not args.cli.is_absolute() or not args.datadir.is_absolute():
        p.error("explicit absolute fixture paths required")
    if not args.datadir.is_dir() or not (args.datadir / "triangles.conf").is_file():
        p.error("fixture datadir/config missing")
    expected = json.loads(args.expected.read_text())

    def rpc(method, *params):
        out = subprocess.check_output([
            str(args.cli), f"-datadir={args.datadir}", "-rpcconnect=127.0.0.1",
            f"-rpcport={args.rpcport}", method, *params], text=True, timeout=30)
        try:
            return json.loads(out)
        except json.JSONDecodeError:
            return out.strip()

    require(rpc("getconnectioncount"), 0, "isolated peers")
    require(rpc("getblockcount"), expected["height"], "tip height")
    require(rpc("getbestblockhash"), expected["tip"], "tip hash")
    if not expected["addresses"]:
        raise ValueError("nonempty independently generated address fixtures required")
    for fixture in expected["addresses"]:
        address = fixture["address"]
        query = {"addresses": [address]}
        wanted = canonical_utxos(fixture["utxos"])
        rows = rpc("getaddressutxos", json.dumps(query))
        require(canonical_utxos(rows), wanted, address + " UTXOs")
        require(rpc("getaddressbalance", json.dumps(query))["balance"],
                sum(row[2] for row in wanted), address + " balance")
        got = rpc("getaddresstxids", json.dumps(query))
        require(sorted(got), sorted(fixture["txids"]), address + " history")
        for bounds in fixture.get("ranges", []):
            q = {**query, "start": bounds["start"], "end": bounds["end"]}
            require(sorted(rpc("getaddresstxids", json.dumps(q))),
                    sorted(bounds["txids"]), address + " range")
        if fixture.get("wallet_owned"):
            require(rpc("validateaddress", address)["ismine"], True,
                    address + " wallet ownership")
    query = {"addresses": [f["address"] for f in expected["addresses"]]}
    wanted = sorted({txid for f in expected["addresses"] for txid in f["txids"]})
    require(sorted(rpc("getaddresstxids", json.dumps(query))), wanted,
            "multi-address deduplicated history")
    print("PASS: offline fixture tip, address histories, UTXOs, balances, ownership")


if __name__ == "__main__":
    main()
