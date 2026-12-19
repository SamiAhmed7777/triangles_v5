# Classic wallet ENS recipient lookup (.eth)

The classic Qt wallet Send Coins screen includes an explicit, read-only ENS lookup panel below the recipient entries. It uses the same bounded one-request desktop bridge as TRI7 and never signs or broadcasts a transaction.

## Configuration

The wallet reads the bridge configuration from the environment:

- `TRI_ENS_RPC_URL` — required explicit `https://` Ethereum mainnet JSON-RPC endpoint. No default endpoint, CCIP Read or automatic fallback is used.
- `TRI_ENS_NODE` and `TRI_ENS_BRIDGE` — optional absolute paths to Node (`node`, `nodejs` or `node.exe`) and the `ens-desktop.mjs` bridge. When unset, the wallet looks for `ens-runtime/node` (or `node.exe` on Windows) and `ens-runtime/ens-desktop.mjs` beside the wallet executable. This path fallback only locates the runtime; it does not supply an RPC endpoint or a usable default lookup configuration — `TRI_ENS_RPC_URL` is always required.
- `TRI_ENS_NODE_SHA256` and `TRI_ENS_BRIDGE_SHA256` — optional SHA-256 pins for the runtime files; when set, both files are hashed and rejected on mismatch before the bridge starts.

The bridge child receives a cleared environment containing only `TRI_ENS_RPC_URL` (plus `SystemRoot` on Windows). No wallet keys, addresses, amounts or other wallet data are passed to it. The parent enforces a 15-second deadline, a 4096-byte response cap, cancellation and child termination/reaping.

## Flow

1. Enter an ASCII `.eth` name and click **Look up**.
2. The panel displays the full ENS name, full TRI address and Ethereum safe block, and enables **Confirm address and recheck**.
3. Click **Confirm address and recheck**; the bridge re-resolves the unchanged candidate in a new process and rejects changed records or blocks.
4. Click **Use checked address**; the exact validated P2PKH address is placed in the first recipient's **Pay To** field. The ordinary Send confirmation and signing flow still applies.

The classic wallet independently decodes the raw EIP-2304 script record via `triens::ParseRecord`, verifies that it encodes exactly the displayed address, validates the address through the wallet model, and rejects testnet/unsupported records. P2SH records are rejected by the desktop bridge, preserving the current Send policy.

## Standalone use outside the wallet

The SDK bridge can be used outside the wallet as a one-request JSON adapter:

```sh
echo '{"action":"lookup","name":"example.eth"}' | \
  TRI_ENS_RPC_URL=https://your-trusted-mainnet-rpc.example \
  node ens-runtime/ens-desktop.mjs
```

A successful response is `{"ok":true,"candidate":{...}}`; recheck the unchanged candidate with `{"action":"recheck","candidate":{...}}`. The standalone bridge enforces the 4096-byte input bound and one JSON response; deadline, output-size limit, cancellation and child reaping are the responsibility of a parent supervisor. Direct CLI use without a supervisor is not a supported untrusted-input interface. See `docs/ens-desktop-bridge.md` in the Triangles SDK for the full contract.

## Packaging the runtime beside the wallet

Release packaging must stage the reviewed SDK runtime into `ens-runtime/` beside the wallet executable (on macOS, beside the binary inside `Contents/MacOS`):

```sh
scripts/ci/stage-ens-runtime.sh /path/to/reviewed-sdk-stage <package-dir>
```

The source is a stage produced by the SDK `ens-runtime/build.mjs` (`node`/`node.exe`, `ens-desktop.mjs`, `build-pins.json`). The script verifies both SHA-256 pins before copying, writes `ens-runtime/build-pins.json` and refuses a missing or tampered runtime. At runtime the wallet auto-discovers `ens-runtime/node` (or `node.exe`) and `ens-runtime/ens-desktop.mjs` beside the executable; `TRI_ENS_RPC_URL` is still required. Environment `TRI_ENS_NODE` / `TRI_ENS_BRIDGE` remain development overrides only.

Linux `.deb` packages place the runtime under `/usr/lib/cryptographic-triangles/ens-runtime/`; the Windows portable zip places it beside `triangles-qt.exe`; the macOS app places it beside the `MacOS/triangles-qt` executable.
