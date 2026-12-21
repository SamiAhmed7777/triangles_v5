#!/usr/bin/env python3
"""Native acceptance: execute only in a loopback-only Linux namespace."""
import base64
import json
import os
from pathlib import Path
import secrets
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request


def require_isolation():
    interfaces = {line.split(":")[0].strip() for line in Path("/proc/net/dev").read_text().splitlines() if ":" in line}
    if interfaces != {"lo"}:
        raise RuntimeError(f"Loopback-only namespace required, found {interfaces}")


def run(binary):
    require_isolation()
    with tempfile.TemporaryDirectory(prefix="tri-native-") as root:
        root = Path(root)
        (root / ".tri-isolated-testnet").write_text("TRI_ISOLATED_TESTNET_V1\n")
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        password = secrets.token_hex(32)
        auth = base64.b64encode(f"fixture:{password}".encode()).decode()
        config = [str(binary), f"-datadir={root}", "-testnet=1", "-isolatedtestnet=1",
                  "-listen=0", "-snapshot=0", "-staking=0", "-addressindex=1",
                  "-server=1", "-rpcbind=127.0.0.1", f"-rpcport={port}", "-rpcuser=fixture",
                  f"-rpcpassword={password}", "-printtoconsole", "-nosmsg=1", "-rest=0"]
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

        def rpc(method, *params):
            request = urllib.request.Request(f"http://127.0.0.1:{port}/",
                json.dumps({"jsonrpc": "1.0", "id": "fixture", "method": method, "params": params}).encode(),
                {"Authorization": f"Basic {auth}", "Content-Type": "application/json"})
            try:
                response = opener.open(request, timeout=90)
            except urllib.error.HTTPError as error:
                response = error
            with response:
                payload = json.load(response)
            if payload.get("error") is not None:
                raise RuntimeError(f"{method}: {payload['error']}")
            return payload["result"]

        log = (root / "daemon.log").open("w+")
        proc = None
        def start():
            nonlocal proc
            proc = subprocess.Popen(config, stdout=log, stderr=subprocess.STDOUT)
            for _ in range(120):
                if proc.poll() is not None:
                    raise RuntimeError(f"Daemon exited: {proc.returncode}")
                try:
                    status = rpc("testnetstatus")
                except (OSError, RuntimeError):
                    time.sleep(1)
                    continue
                assert status["isolated"] is True and status["testnet"] is True
                assert rpc("getinfo")["testnet"] is True
                assert rpc("getconnectioncount") == 0
                return status
            raise RuntimeError("Daemon not ready")
        def stop():
            nonlocal proc
            if proc and proc.poll() is None:
                try:
                    rpc("stop")
                    proc.wait(timeout=45)
                except (OSError, RuntimeError, subprocess.TimeoutExpired):
                    proc.kill()
                    proc.wait()
                    raise
            proc = None
        try:
            assert start()["blocks"] == 0
            hashes = rpc("testnetgenerate", 24)
            assert len(set(hashes)) == 24 and rpc("getblockcount") == 24
            assert rpc("getbestblockhash") == hashes[-1]
            assert rpc("getbalance") > 1
            address = rpc("getnewaddress")
            txid = rpc("sendtoaddress", address, 0.25)
            assert len(txid) == 64
            payment_hash = rpc("testnetgenerate", 1)[0]
            assert rpc("gettransaction", txid)["confirmations"] == 1
            rpc("testnetgenerate", 2)
            assert rpc("gettransaction", txid)["confirmations"] >= 3
            stop()
            assert start()["blocks"] == 27
            assert rpc("gettransaction", txid)["confirmations"] >= 3
            fork = rpc("testnetfork", 3)
            assert rpc("getbestblockhash") == fork[-1]
            assert rpc("getblockhash", 25) != payment_hash
            assert rpc("gettransaction", txid)["confirmations"] <= 0
            rpc("testnetgenerate", 3)
            assert rpc("gettransaction", txid)["confirmations"] >= 1
            assert rpc("getconnectioncount") == 0
            print("PASS: funded native payment, confirmation, persisted restart, competing branch reorg, reconfirmation, zero peers")
        except BaseException:
            log.flush()
            print((root / "daemon.log").read_text(errors="replace")[-18000:], file=sys.stderr)
            raise
        finally:
            stop()
            log.close()


if __name__ == "__main__":
    run(Path(sys.argv[1]).resolve())
