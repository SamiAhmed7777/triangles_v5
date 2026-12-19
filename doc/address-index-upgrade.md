# PR #40 address-index upgrade and verification (draft; not deployable)

Baseline: master dd4e10fc6dd3c60dd7f25d9ca3b0ef451b4b078c; PR #40 merged.
Pre-fix comparison: 51ebf1b92c7e5fe6f3f469c20f493fcb2e3666e5.

## Findings / scope

The serialization macro's stream-type argument named nType shadowed the
member. SER_DISK is 2, also the P2SH discriminator; old P2PKH and P2SH
records could share a key namespace. Fixed bytes cannot be inferred reliably
from a sparse DB or an apparently working P2SH lookup. A migration between
LevelDB and RocksDB copies bytes, not semantic records.

PR #40 fixes serialization but FastImportBlockFile's second pass rebuilds
only general UTXO, tx index and supply, so reindex alone on baseline is not
a valid repair. This draft adds optional address replay during that existing
active-chain pass and persists the existing sync metadata. It deliberately
preserves current history semantics (transactions with positive indexed
outputs to an address; spend-only transactions are not promised). In addition,
the height range query must filter numeric heights because little-endian
serialized heights are not lexicographically ordered. This draft fixes that
by scanning the address key range, not changing on-disk height encoding.
Measure query latency for heavily used addresses.

## Automatic detection decision

Recommend explicit version metadata and fail-closed detection, **not**
automatic destructive migration. No auto-version marker is implemented here.
A later reviewed change should version the address index separately from
chain DB format, write a version only after complete rebuild, bind it to
backend, index start and best-chain hash, invalidate it on incomplete
reindex/migration/snapshot/disabled-index gaps, refuse address RPCs for
unknown or incomplete versions, and give an actionable message. Existing
unversioned indexes are suspect, including apparently corrected ones. Never
infer version from discriminator 2, an empty scan, tip equality, wallet
balance, or generic chain format; these are ambiguous. Existing legacy data
may include mixed indexes. Do not automatically delete or rename any data.
A new index from genesis or verified replay is the only certification path.

## Hermes: isolated verification (never use production nodes)

Use a disposable VM/container with outbound networking disabled during
execution (fetch/build dependencies beforehand), loopback-only P2P/RPC,
a new home directory, no mounted wallet/service volumes, no real funds.
No release workflow, merge, deployment or production connection. Preserve
all logs, exit statuses, commit IDs and test artifacts.

1. Check out the draft branch; record the exact SHA. Build against this
   repository's CMake dependencies (C++17, required Boost/OpenSSL, BDB,
   SQLite, RocksDB, libevent). In a fresh worktree:
   ```sh
   cmake -S . -B build -DBUILD_QT=OFF -DBUILD_DAEMON=ON -DBUILD_TESTS=ON
   cmake --build build --parallel 2
   find build -type f \( -name test_triangles -o -name test_chaindb_runtime -o -name trianglesd -o -name triangles-cli \)
   ctest --test-dir build -R 'triangles_unit_tests|chaindb_runtime_tests' --output-on-failure
   ctest --test-dir build --output-on-failure
   ```
   Run the test_triangles binary with
   `--run_test=addressindex_serialization_tests --log_level=all`
   and test_chaindb_runtime with
   `--run_test=addressindex_storage_tests --log_level=all`.
   Copy just the new serialization test to the pre-fix commit in a
   separate worktree, rebuild, and prove it fails on the old P2PKH bytes.
   Do not change the production data directory to reproduce failures.

2. Use the existing BTCPay isolated fixture procedure (triangles-btcpay
   docs/E2E.md), with test keys only. Mine/submit fixture blocks on loopback
   with the existing miner. Note: classic has no regtest or generate RPC.
   A short artificial chain cannot pass FastImportBlockFile's compiled
   newest-checkpoint requirement. Run direct RPC/restart tests on the short
   fixture; separately use an audited offline test copy of a complete raw
   block file through the compiled checkpoint for actual reindex, with
   newly generated test wallet rather than a live wallet. Do not bypass or
   weaken checkpoints to get a passing result. If no complete fixture is
   available, mark the end-to-end reconstruction gate BLOCKED.

3. In the isolated fixture, prepare two addresses of different types, an
   unused address, two confirmed payments to the first address, a confirmed
   P2SH output, a confirmed spend of one of the first address's outputs
   (include a same-block create/spend case if supported), and a displaced
   branch with an output not on the tip chain. Record expected outpoints,
   atomic amounts, heights and output-bearing txids directly from fixture
   transactions or an independent active-chain raw-block decoder. Include
   at least heights 255/256 for the range regression (unit tests cover them
   even if miner fixture is too short). Use exact integer atomic units,
   not floats. For a complete public-history fixture use public addresses
   and no real keys, and independent known historical outputs.

4. Start the **old** executable with address indexing enabled on a new
   disposable directory; populate the fixture, record broken RPC results,
   then stop it cleanly. Save a complete cold copy, including wallet sidecars,
   raw blocks, DB backend, config and any metadata. Do not copy a live DB.
   Compare hashes of the cold backup before/after the entire test. Make
   distinct working copies, one per test/backend. For an old-wallet
   preservation exercise, generate a disposable test key before shutdown;
   record its address, ismine state, signmessage/verify result, wallet
   transaction IDs and balances. Keep private keys/passwords out of logs.
   Where possible also test encrypted wallets with disposable credentials.

5. Use explicit absolute paths for daemon and CLI and the same backend
   throughout each run. Example shell setup inside the isolated VM
   (set FIXTURE to a *cold test* copy; not a default datadir):
   ```sh
   set -eu
   umask 077
   T=$(mktemp -d)
   : "${FIXTURE:?cold fixture directory required}"
   : "${DAEMON:?absolute draft trianglesd path required}"
   : "${CLI:?absolute draft triangles-cli path required}"
   : "${BACKEND:?rocksdb or leveldb required}"
   case "$BACKEND" in rocksdb|leveldb) ;; *) exit 1;; esac
   mkdir "$T/data"
   cp -a "$FIXTURE/." "$T/data/"
   D="$T/data"
   # Use a fresh test-only config, no copied peer or bootstrap directives.
   printf 'rpcuser=fixture\nrpcpassword=%s\n' "$(openssl rand -hex 32)" > "$D/triangles.conf"
   test -f "$D/blk0001.dat"
   sha256sum "$D/blk0001.dat" > "$T/raw.before"
   flags=(-datadir="$D" -server=1 -daemon=0 -rpcbind=127.0.0.1 -rpcport=32415
      -chaindb="$BACKEND" -addressindex=1 -txindex=1 -notor=1 -i2p=0
      -listen=0 -upnp=0 -nobootstrap=1 -snapshot=0 -staking=0
      -connect=127.0.0.1:1 -noseedurl=1 -onionseed=0 -dnsseed=0 -nosmsg)
   rpc() { "$CLI" -datadir="$D" -rpcconnect=127.0.0.1 -rpcport=32415 "$@"; }
   "$DAEMON" "${flags[@]}" -reindex > "$T/reindex.log" 2>&1 &
   PID=$!
   # Wait until RPC is responsive AND the expected height/hash is reached.
   # Abort if process exits; do not evaluate empty or partial results.
   ```
   Use Bash. Confirm zero peers and exact expected best height/hash. No
   snapshot files or symlinks may be present in the working copy. Never
   combine -reindex with forced backend migration, or -salvagewallet.
   The legacy backend and alternate derived directories are not certified
   by rebuilding the selected backend. Keep those offline; test separately.

6. Verify raw chain unchanged, marker cleared, both history and UTXO match
   independent expected results for every fixture address:
   ```sh
   sha256sum -c "$T/raw.before"
   test ! -e "$D/REINDEX_INCOMPLETE"
   rpc getblockcount
   rpc getbestblockhash
   rpc getaddressbalance '{"addresses":["REPLACE_WITH_FIXTURE_ADDRESS"]}'
   rpc getaddressutxos '{"addresses":["REPLACE_WITH_FIXTURE_ADDRESS"]}'
   rpc getaddresstxids '{"addresses":["REPLACE_WITH_FIXTURE_ADDRESS"],"start":0,"end":1000}'
   ```
   Automate the exact comparisons using the committed verifier:
   ```sh
   python3 src/test/addressindex_fixture_verify.py --cli "$CLI" --datadir "$D" \
       --rpcport 32415 --expected "$T/expected.json"
   ```
   Generate expected.json from independently decoded fixture transactions.
   Required structure: {"height": integer, "tip": "blockhash",
   "addresses": [{"address": "fixture address", "utxos": [{"txid":"hash",
   "outputIndex":0,"satoshis":100,"height":1}], "txids":["hash"],
   "ranges":[{"start":1,"end":1,"txids":["hash"]}],"wallet_owned":true}]}.
   The example values are illustrative; supply the actual fixture values.
   For an unused address use empty utxos and txids; wallet_owned is optional.
   Substitute fixture addresses and actual bounds. Exact assertions: UTXO
   set equals expected (txid, outputIndex, satoshis, height), balance equals
   sum of those outputs, history set equals expected output-bearing txids;
   test full range, inclusive single-height and excluded-height ranges,
   multi-address deduplication, P2SH separation, empty address, spent
   output absent but its funding tx retained, side-branch outputs absent.
   Verify best-chain / general UTXO totals independently. Capture before
   and after results, not just successful exit status.

7. Stop with `rpc stop; wait "$PID"`. Restart same copy without
   -reindex and repeat all exact assertions. Repeat with `-rescan` once
   (separate wallet recovery operation) and confirm old test key remains
   owned and signs/verifies a nonce; wallet history and balance unchanged
   relative to independent chain expectations. Do not require wallet.dat
   byte equality after normal wallet writes: cold backup hash must match,
   ownership and spend authority are the invariant. Test continued
   receive/spend/reorg above the fixture tip using only isolated funds.

8. Interrupted-reindex case: repeat on a separate cold copy, terminate
   daemon during replay after REINDEX_INCOMPLETE appears. Confirm ordinary
   startup refuses that copy, marker persists, and explicit retry rebuilds
   successfully with raw file unchanged. Missing/truncated blk0001.dat
   must not silently expose a complete index. Test disabled address index
   separately and treat enabling it on an existing chain as requiring replay.
   Also verify raw-byte LevelDB to RocksDB copy does NOT magically certify
   an old address index. Record migration failure and stale/fallback tests.

9. With a successfully rebuilt and restarted **isolated** daemon only,
   repeat BTCPay PR #5 exact/partial payment, duplicate observation,
   restart and reorg lifecycle cases. Do not use merchant credentials
   or production services.

## Upgrade/rollback runbook (NOT authorization to deploy)

Until tests above pass on both backends and an independently verified
checkpoint-complete fixture, **do not use this for existing merchant
datadirs**. Baseline PR #40 alone is insufficient. Audit existing data
offline, stop readers/payment processing and staking, arrange a consistent
full cold backup and separate wallet backup plus raw block checksum.
Retain the old executable and untouched backup, verify restoration using
test wallets offline. Rehearse on a cloned directory following the exact
verification above. Do not run on a production directory. After an approved
future rollout, restart without the one-time rebuild flag and validate tip,
address index, wallet ownership and invoice reconciliation BEFORE accepting
payments. If any check fails, stop, retain failed clone/logs and restore the
entire untouched backup together with its matching old executable; do not
downgrade binaries against rebuilt DBs, delete wallets, or mix DBs from
different runs. No live-node maintenance in this task.

## Review gates

- Full build and test output attached. No claim of passing tests until run.
- No checkpoint changes, release binaries, consensus changes, or auto wipe.
- Review replay parity with ConnectBlock/DisconnectBlock, especially same
  block spends, DB I/O errors, zero outputs, and start/best metadata.
- Check complete fixture reindex and wallet recovery on BOTH backends.
- Decide separately whether to expand outgoing-only history semantics and
  implement explicit version enforcement. Do not merge this draft.
