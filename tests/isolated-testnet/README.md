# Disposable native TRI integration fixture

Build **only for tests** with `-DENABLE_ISOLATED_TESTNET=ON -DBUILD_QT=OFF -DBUILD_DAEMON=ON`.
Normal builds omit the fixture RPCs and reject the private fixture flag.
The test build refuses to start without `-testnet=1 -isolatedtestnet=1 -datadir=<private marker directory>`.
Create the marker `.tri-isolated-testnet` containing `TRI_ISOLATED_TESTNET_V1` plus newline.
The chain/wallet state goes in an isolated-testnet subdirectory, not the real testnet directory.
This is a private early-PoW chain, not a public testnet: only the genesis checkpoint remains;
every non-genesis fixture block passes native validation. No P2P, Tor or I2P listener/worker starts.
Run inside a loopback-only network namespace or fully internal disposable Docker network, never on
a public interface and never with a real wallet. Tests intentionally cap chain height at 99.

RPCs:
- `testnetstatus`: checks the isolated identity and current block height.
- `testnetgenerate N`: mines N coinbase/mempool blocks and returns their hashes.
- `testnetfork depth`: mines a competing coinbase-only branch and returns the new branch's hashes
  once it wins the native chain selection; disconnected transactions may return to the mempool.

The acceptance script uses native RPC and checks funded payment, restart, competing chain reorg
and reconfirmation. It refuses to run without an OS network namespace containing only loopback.
This fixture does not prove production PoS, public-testnet interoperability or BTCPay/Pocket release
readiness. Do not distribute a fixture build.

The fixture also checks `getoutpointsnapshot`, a read-only JSON-RPC command
that is disabled until the operator sets `-rpcoutpointsnapshot=1`. It accepts
1–16 distinct confirmed `txid:vout` strings, a byte count (1–2500) and the
expected active tip hash. It replies in request order with the chain, tip,
minimum fee in atom strings and each output's atom value, script, confirmation
count, reward flags and local mempool-spend flag. A stale tip, initial download
or missing confirmed output rejects the entire snapshot. It does not admit,
reserve or broadcast anything, does not verify maturity and does not prove
that the node is current. Keep it on authenticated loopback JSON-RPC with an
explicit method allowlist; do not expose it through an Internet-facing proxy.

The acceptance script also checks the `getblockchaininfo` booleans
`initialblockdownload` and `forcestaking` across restart, with staking disabled
and zero peers. The latter reports the configured override, not staking activity.
These fields do not themselves establish public-network synchronization.
