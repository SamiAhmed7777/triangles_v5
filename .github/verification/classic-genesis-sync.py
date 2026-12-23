#!/usr/bin/env python3
"""One time-bounded, snapshot-free mainnet initial-sync verification.

The source-pinned Classic package is downloaded by the workflow. The legacy
daemon initializes a disposable empty wallet; it is not possible to disable its
wallet entirely. Staking and incoming connections are disabled. No wallet or
credential files are uploaded, no payments/broadcasts are performed.
"""
import base64, collections, json, os, pathlib, re, secrets, shutil, signal
import subprocess, sys, tempfile, threading, time, urllib.request

GENESIS = "7e7a6e4dd5fe895106fca912dfbacaeaf2a89e76c6a588df8ff96e0e18b96021"
EXPLORER = "https://blocks.cryptographic-triangles.org/rest/"
# Observed independently on Dec 23, 2026, before this run.
REFERENCE_HEIGHT = 2238884
REFERENCE_HASH = "c24569d0b8089562e54eea8c5bcacbe820dc9373f4f1423f21ee02b3ce0914c7"
BINARY = pathlib.Path(os.environ["CLASSIC_BIN"]).resolve()
OUT = pathlib.Path("evidence").resolve()
OUT.mkdir(mode=0o700, exist_ok=True)
TOTAL_SECONDS = 300 * 60
STARTUP_SECONDS = 8 * 60
STALL_SECONDS = 20 * 60
PORT = 29112
PASSWORD = secrets.token_hex(32)
headers = {"Authorization": "Basic " + base64.b64encode(("genesis_test:" + PASSWORD).encode()).decode(),
           "Content-Type": "application/json"}
recent = collections.deque(maxlen=250)
planner_recent = collections.deque(maxlen=600)
samples = OUT / "progress.jsonl"
hex64 = re.compile(r"^[0-9a-f]{64}$")
allowed_lines = re.compile(r"starting tor|bootstrapped|tor-native|tor socks|tor proxy|tor.*ready|i2p-native|i2p.*start|proxy error|seed fetch|seed.*found|sync-diag|sync-checkpoint|starting.*sync|block.*rejected|error.*block|invalid.*block|disconnect|failed.*connect|failed.*sync|block.*timeout|snapshot|remote bootstrap", re.I)
planner_lines = re.compile(r"SYNC-DIAG|IBD-DIAG: (STATUS|header rejected|header PoW FAILED|accepted .* headers|version handler|sent getblocks|inv received|block-planner|sync manager queued|stall|bridge-repair|download path|control-loop|headers watchdog|every connected peer)", re.I)
private_lines = re.compile(r"wallet\.dat|private key|secret key|rpcpassword|wallet backup|keypool|seed phrase|rpcuser", re.I)

def report(event, **fields):
    item = dict(utc=time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), event=event, **fields)
    line = json.dumps(item, sort_keys=True)
    with samples.open("a", encoding="utf-8") as f:
        f.write(line + "\n")
    print(line, flush=True)

def public(path):
    req = urllib.request.Request(EXPLORER + path,
                                 headers={"User-Agent":"Classic-genesis-sync-verification/1.0"})
    with urllib.request.urlopen(req, timeout=15) as response:
        return json.load(response)

def validate_hash(value):
    if not isinstance(value, str) or not hex64.fullmatch(value):
        raise ValueError("invalid block hash")
    return value

def reference():
    obj = public("chaininfo")
    if obj["chain"] != "main":
        raise RuntimeError("public explorer chain mismatch")
    h, digest = int(obj["blocks"]), validate_hash(obj["bestblockhash"])
    if h < REFERENCE_HEIGHT:
        raise RuntimeError("public explorer unexpectedly below pinned reference")
    return h, digest

def remote_hash(height):
    obj = public("blockbyheight/" + str(height))
    if int(obj["height"]) != height:
        raise RuntimeError("public explorer wrong block height")
    return validate_hash(obj["hash"])

def rpc(method, *params):
    payload = json.dumps({"jsonrpc":"1.0", "id":"genesis-test",
                          "method":method, "params":list(params)}).encode()
    req = urllib.request.Request(f"http://127.0.0.1:{PORT}", data=payload, headers=headers)
    with urllib.request.urlopen(req, timeout=12) as response:
        obj = json.load(response)
    if obj.get("error"):
        raise RuntimeError("RPC error " + str(obj["error"].get("code")))
    return obj["result"]

def capture(pipe):
    for line in iter(pipe.readline, ""):
        # Preserve only bounded network/validation diagnostics. No raw wallet,
        # config, stdout, peer database, secrets, or host credentials are exported.
        cleaned = line.strip()
        if private_lines.search(cleaned):
            continue
        cleaned = re.sub(r"[a-z2-7]{52,56}\.(?:onion|b32\.i2p)(?::\d+)?", "[public-peer]", cleaned)
        cleaned = cleaned.replace(PASSWORD, "[redacted]")[:800]
        if planner_lines.search(cleaned):
            planner_recent.append(cleaned)
        elif allowed_lines.search(cleaned):
            recent.append(cleaned)

def diagnostics():
    with (OUT / "network-diagnostics.txt").open("w", encoding="utf-8") as f:
        f.write("\n".join(list(recent)) + "\n")
    with (OUT / "planner-diagnostics.txt").open("w", encoding="utf-8") as f:
        f.write("\n".join(list(planner_recent)) + "\n")

def peer_summary(peers):
    now = time.time()
    rows = []
    for p in peers:
        if p.get("inbound"):
            continue
        addr = str(p.get("addr",""))
        # Do not publish actual peer addresses; distinguish transport.
        kind = "onion" if ".onion" in addr else "i2p" if ".b32.i2p" in addr else "other"
        recv = int(p.get("lastrecv",0) or 0)
        rows.append({"transport":kind, "startingheight":p.get("startingheight"),
                     "version":p.get("version"), "blocksdelivered":p.get("blocksdelivered",0),
                     "session_age_s":max(0,int(now-int(p.get("conntime",0)))) if p.get("conntime") else None,
                     "lastrecv_age_s":max(0, int(now-recv)) if recv else None,
                     "banscore":p.get("banscore")})
    return rows

def sync():
    start = time.monotonic()
    try:
        if remote_hash(0) != GENESIS:
            raise RuntimeError("independent explorer genesis mismatch")
        if remote_hash(REFERENCE_HEIGHT) != REFERENCE_HASH:
            raise RuntimeError("independent explorer pinned reference changed")
        ref_height, ref_hash = reference()
        report("reference", height=ref_height, hash=ref_hash, genesis=GENESIS)
    except Exception as e:
        # Network unavailability must not masquerade as a consensus mismatch.
        # Abort on a returned conflicting hash/chain, continue against the
        # previously observed anchor for progress only if HTTP unavailable.
        if isinstance(e, RuntimeError):
            raise
        ref_height, ref_hash = REFERENCE_HEIGHT, REFERENCE_HASH
        report("reference_http_unavailable", error=type(e).__name__,
               pinned_height=ref_height, pinned_hash=ref_hash)

    with tempfile.TemporaryDirectory(prefix="tri-classic-genesis-") as temp:
        root = pathlib.Path(temp)
        data = root / "node"
        home = root / "home"
        data.mkdir(mode=0o700)
        home.mkdir(mode=0o700)
        if list(data.iterdir()):
            raise RuntimeError("nonempty initial data directory")
        conf = data / "triangles.conf"
        conf.write_text(
            "snapshot=0\nbootstrap=0\nlisten=0\nupnp=0\nstaking=0\nsmsg=0\nkeypool=0\n"
            "server=1\nrpcuser=genesis_test\nrpcpassword=" + PASSWORD +
            f"\nrpcbind=127.0.0.1\nrpcallowip=127.0.0.1\nrpcport={PORT}\n"
            "port=34112\ntorsocks=29099\ni2p=1\ni2psocks=29100\ni2psam=17656\n",
            encoding="utf-8")
        conf.chmod(0o600)
        env = dict(os.environ, HOME=str(home), LD_LIBRARY_PATH=str(BINARY.parent / "lib"))
        args = [str(BINARY), "-datadir="+str(data), "-conf="+str(conf),
                "-snapshot=0", "-bootstrap=0", "-listen=0", "-staking=0", "-printtoconsole"]
        report("start", state="empty datadir, snapshot and bootstrap disabled",
               package_source="bdd3128e75a87b0bb80897178020a9f56f3563f2",
               audited_master="d3ff448a213d1f45a678f6cf066ffca574903e52")
        child = subprocess.Popen(args, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                 text=True, errors="replace", bufsize=1, start_new_session=True)
        t = threading.Thread(target=capture,args=(child.stdout,),daemon=True)
        t.start()
        last_height = -1
        progress_at = start
        compared = set()
        next_mark_attempt = {}
        consecutive_tip = 0
        last_ref = 0.0
        last_report = 0.0
        rpc_ready = False
        try:
            while time.monotonic()-start < TOTAL_SECONDS:
                now = time.monotonic()
                if child.poll() is not None:
                    report("daemon_exit_before_completion", code=child.returncode)
                    return False
                if (data / "utxo-snapshot.bin").exists() or any(data.glob("bootstrap*.dat")):
                    report("forbidden_snapshot_or_bootstrap_file_created")
                    return False
                if shutil.disk_usage(data).free < 2 * 1024**3:
                    report("bounded_stop", cause="disk space below 2 GiB")
                    return False
                try:
                    info = rpc("getblockchaininfo")
                    peers = rpc("getpeerinfo")
                except Exception as e:
                    if not rpc_ready and now-start >= STARTUP_SECONDS:
                        report("bounded_stop", cause="RPC startup unavailable", error=type(e).__name__)
                        return False
                    if rpc_ready and now-progress_at > STALL_SECONDS:
                        report("bounded_stop", cause="RPC lost after progress", error=type(e).__name__)
                        return False
                    if now-last_report >= 30:
                        report("waiting_for_rpc", elapsed_s=int(now-start), error=type(e).__name__)
                        last_report = now
                    time.sleep(8)
                    continue

                if not rpc_ready:
                    if rpc("getblockhash",0) != GENESIS:
                        raise RuntimeError("local genesis does not match expected")
                    rpc_ready = True
                height = int(info["blocks"])
                digest = validate_hash(info["bestblockhash"])
                if info["chain"] != "main":
                    raise RuntimeError("local daemon wrong network")
                if height > last_height:
                    last_height = height
                    progress_at = now
                rows = peer_summary(peers)
                fresh = [p for p in rows if p["lastrecv_age_s"] is not None
                         and p["lastrecv_age_s"] < 180 and p["version"]]
                if now-last_report >= 30:
                    report("progress", height=height, blockhash=digest,
                           elapsed_s=int(now-start), no_progress_s=int(now-progress_at),
                           outbound_fresh=len(fresh), peers=rows, target_height=ref_height,
                           free_gib=round(shutil.disk_usage(data).free/1024**3,2))
                    diagnostics()
                    last_report = now
                # Compare exact historical checkpoints with independent TRI7
                # API as we reach them, including the previous stalled heights.
                for mark in (0,500,501,3000,3001,4641,10000,100000,1000000,2203924,REFERENCE_HEIGHT):
                    if height < mark or mark in compared or now < next_mark_attempt.get(mark,0):
                        continue
                    next_mark_attempt[mark] = now + 300
                    try:
                        expected = ({
                            500: "0000000000a18e7ec72e0b43f15006a410e56ed51fcc3348eb696cc0557d0e52",
                            501: "000000000006c4bbcd2d9920fc9ac39b2f565a3676edeb250984e9909bc32aee",
                            3000: "00000000003d471eb2766777f993f093944d5e1d76bb8637e7eb60b199689d95",
                            3001: "00000000005b877fff940d6c869e8841e178d1e0db0b97f84e85cf315a7c0624",
                            REFERENCE_HEIGHT: REFERENCE_HASH
                        }[mark] if mark in (500,501,3000,3001,REFERENCE_HEIGHT) else remote_hash(mark))
                    except Exception as e:
                        if isinstance(e, RuntimeError):
                            raise
                        report("historical_reference_unavailable", height=mark, error=type(e).__name__)
                        continue
                    actual = rpc("getblockhash",mark)
                    report("independent_hash", height=mark, matched=actual==expected, local=actual, remote=expected)
                    if actual != expected:
                        raise RuntimeError("independent historical hash mismatch")
                    compared.add(mark)
                # Refresh remote tip every five minutes, or promptly when
                # caught up. Confirm same chain and fresh outbound peers twice.
                if now-last_ref >= 300 or height >= ref_height:
                    try:
                        ref_height, ref_hash = reference()
                        last_ref = now
                        if height >= ref_height:
                            anchor = rpc("getblockhash",ref_height)
                            if anchor != ref_hash:
                                raise RuntimeError("independent current tip hash mismatch")
                            if fresh and REFERENCE_HEIGHT in compared:
                                consecutive_tip += 1
                                report("tip_match", height=height, independent_height=ref_height,
                                       independent_hash=ref_hash, outbound_fresh=len(fresh),
                                       confirmations=consecutive_tip)
                                if consecutive_tip >= 2:
                                    report("PASS", height=height, blockhash=digest,
                                           independent_height=ref_height, independent_hash=ref_hash,
                                           snapshot=False, bootstrap=False)
                                    return True
                            else:
                                consecutive_tip = 0
                        else:
                            consecutive_tip = 0
                    except Exception as e:
                        if isinstance(e, RuntimeError):
                            raise
                        consecutive_tip = 0
                        last_ref = now
                        report("current_reference_unavailable",error=type(e).__name__)
                if now-progress_at >= STALL_SECONDS:
                    report("bounded_stop",cause="validated height stagnant for 20 minutes",
                           height=height, blockhash=digest,outbound_fresh=len(fresh),peers=rows)
                    return False
                time.sleep(15)
            report("bounded_stop",cause="five-hour test time limit",height=last_height)
            return False
        finally:
            diagnostics()
            # Stop only our own disposable process. No production wallet or
            # node is accessed. Do not treat a forced stop as a successful sync.
            if child.poll() is None:
                try:
                    rpc("stop")
                except Exception:
                    pass
                try:
                    child.wait(timeout=30)
                except subprocess.TimeoutExpired:
                    os.killpg(child.pid,signal.SIGTERM)
                    try:
                        child.wait(timeout=15)
                    except subprocess.TimeoutExpired:
                        os.killpg(child.pid,signal.SIGKILL)
                        child.wait()
            report("disposable_shutdown",code=child.returncode)
            t.join(timeout=3)
            diagnostics()

if __name__ == "__main__":
    try:
        result = sync()
    except Exception as e:
        report("FAILED",error=type(e).__name__,detail=str(e).replace(PASSWORD,"[redacted]")[:300])
        result = False
    sys.exit(0 if result else 1)
