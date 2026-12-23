# TRI desktop release trust policy (proposal, v1)

Scope: `SamiAhmed7777/triangles_v5` (classic C++/Qt) and
`SamiAhmed7777/tri7` (Rust). This document and the offline conformance
tests do not enable a downloader or installer, change any release job,
or authorize a production signing key.

## Implementations before this branch (superseded)

Before the authenticated-updater branch, TRI7's `src/updater.rs` checked
GitHub Releases and release-note SHA256 digests (integrity, not signature
authentication), and the classic desktop code had no in-wallet updater
(only detached PGP release signing scripts). Both are superseded by the
TUF-based implementation described under "Implementation status" below; no
GitHub/release-note authentication fallback remains.

## Shared signed manifest specification

Use The Update Framework (TUF) 1.x metadata and a maintained implementation
rather than a custom signature format:
https://theupdateframework.github.io/specification/latest/

Maintain independent trust roots, metadata namespaces, durable version
history and stable channels for each product. Select root metadata from a
trusted installed build, never from a release response alone. Establish
offline root and release signing roles, threshold approval, documented
key rotation and recovery before enabling an update client. GitHub account
access, HTTPS, release notes, SHA256SUMS and Git tags alone are not sufficient
authentication for unattended updates.

The authenticated TUF targets entry contains length and SHA256 hash, with
custom fields `schema: 1`, `product: "tri7" | "triangles_v5"`,
`channel: "stable"`, `version` (canonical numeric version, three components
for TRI7 and four for classic), `platform`, and `package`. The client
chooses the target from a local allowlist appropriate to the installed
product, OS, architecture and package type. The example test target names
are synthetic; production names must be derived from reviewed packaging
metadata, not guessed.

The verified target must match the installed product/channel/platform/package,
a strictly newer version than the running executable, and not be older
than the persisted highest verified release version. Equal high-water
versions may be retried after an interrupted download. Metadata version
rollback, expiration, threshold signatures and root rotation are governed
by TUF, not by the custom fields. Record the authenticated high-water mark
durably before staging; a failed save blocks staging. Reject missing,
malformed or incompatible metadata and mismatched lengths/hashes.
No fallback to unverified release notes.

## User experience and installation boundaries

1. Automatic metadata checks may be quiet, but clearly label an
   unverified release as unavailable for managed installation.
2. After authenticated metadata and policy checks, offer a background
   download preference; stage in an application-owned private temporary
   directory outside wallet and blockchain directories. Bound transfer
   size; verify finished bytes; retain no failed partial payload.
3. Default to explicit install approval. An optional restart-install mode
   remains a separate future milestone, disabled until signing, platform
   packaging and clean-shutdown behavior are independently verified.
4. Never modify seed/keys, wallet files, chainstate, block data or settings
   as part of application replacement. Never install during a transaction,
   staking transition, wallet write, or active database shutdown.
5. Prefer each OS package manager for managed installations. Preserve
   data-path settings, avoid privilege escalation, and keep an independently
   verified previous executable where supported. A local, deliberate rollback
   must not reset the network update high-water mark. If database compatibility
   is uncertain, stop and offer recovery instructions instead of replacing data.

## Acceptance gates

The offline Python conformance tests exercise the *post-authentication*
target policy only. They do not implement TUF, signature verification,
network fetching, durable state, or native wallet integration. Run
`python3 -m unittest discover -s tests/update_policy -v` from the repository root
(or `python -m unittest discover -s tests/update_policy -v` on Windows).

Before implementing or enabling managed downloads: select maintained TUF
clients, agree on product trust roots, pass official metadata validation
and key-rotation test vectors, test signature/expiry/replay failures, and
validate real package mappings. Before enabling restart installation:
exercise interruption, restart, failed install, restore and data preservation
on disposable Windows, macOS and Linux profiles. Use synthetic files only;
no real wallets, funds, broadcast, or release publication.

## Implementation status (authenticated updater branch)

- **Classic** now verifies update metadata with The Update Framework 1.x via
  the native `contrib/tri-update-verifier` helper built on the maintained AWS
  Labs `tough` client (no maintained C++ TUF client exists). The Qt-facing
  `src/update/updateclient.{h,cpp}` re-checks the shared post-authentication
  policy (`updatepolicy.{h,cpp}`), persists the high-water mark durably before
  staging, downloads into a private staging directory with length/SHA256
  verification and partial cleanup, and offers Check and Download actions.
  Background downloads follow an explicit check. The foreground Verify and download action refreshes authenticated metadata
  before staging, rather than reusing a cached check. Classic accepts exact
  production target types and release names: Windows x64 `nsis` /
  `Cryptographic-Triangles-{version}-win-x64-setup.exe`, Linux x64 `deb` /
  `cryptographic-triangles_{version}_amd64.deb`, macOS ARM64 `dmg` /
  `Cryptographic-Triangles-v{version}-macos-arm64.dmg`. The generic
  `package` / synthetic `.bin` target is accepted only by explicitly insecure
  testing builds. Cached offers must also match the installed product/platform
  and local package policy; production packages cannot use the synthetic
  single-file replacement routine. The GUI cannot replace or
  restore the running wallet. The replacement and rollback routines are
  exercised on disposable files only. A separate installer with verified
  shutdown and platform package handling is still required. Restart installation
  remains disabled.
  On Windows, the detached shutdown handoff transport uses an inherited
  exact process handle, private nonce receipt pipe, helper readiness and
  expected executable identity. The GUI only emits an armed receipt on its
  normal return after core shutdown, with successful BDB flush and no
  remaining tracked workers. Forced fallback exits return failure instead of
  impersonating a normal return. This proves the normal shutdown path, not
  full chain-backend durability or permission to install. No current GUI
  action arms a session or enables package installation. A reviewed installer
  must supply the missing authenticated transactional path, including explicit
  chain-backend quiescence and data preservation, before using it.
- **Tests:** synthetic TUF fixtures generated with `python-tuf` 6.0.0
  (`tests/update_tuf/generate_fixtures.py`) cover policy conformance, valid
  selection, expiry, root rotation (valid and missing old signature), signature
  thresholds, metadata rollback, tampered metadata/payloads, high-water
  persistence failure, corrupt state, background download preference,
  restart-install refusal, install safety guards, rollback and data
  preservation. CI runs the updater suite on Linux, Windows and macOS with the
  helper built from source. No production trust root is shipped; without one,
  managed updates report unavailable and stage nothing.
- **Remaining blockers before production enablement:** offline production
  root/release key ceremony and threshold policy, real TUF repository hosting
  at the configured endpoints, reviewed production package/asset mappings and
  helper packaging per platform, independent review of restart-install and
  clean shutdown, and validation with production keys. Synthetic tests cover
  the verification and replacement logic, not a production signing ceremony.

### Classic Windows managed application inventory

A release publisher must extract the **exact final NSIS installer** into a
fresh disposable stage and produce the separate target
`Cryptographic-Triangles-{version}-win-x64-setup.exe.managed.json`
using `python contrib/nsis/generate-managed-inventory.py --installer ...
--stage ... --output ...`. The signed TUF target custom fields stay schema 1
and use product `triangles_v5`, channel `stable`, platform
`windows-x64`, package `nsis-inventory`, and the exact package version.
The inventory bytes bind the exact signed installer name, SHA256 and length
and enumerate the exact extracted managed files (including the uninstaller).

Keep the installed-version manifest cache outside the managed application
directory, and preserve its signed inventory target plus corresponding
installer **metadata entry** in each current signed repository. The detached
coordinator must re-authenticate both the installed and pending inventory
against current TUF metadata using `managed-inventory`, even when manifest
bytes are cached. It does not need to re-download the old installer.
The helper authenticates only matching installed or eligible update
versions; this command returns inventory bytes, not install permission.
The transaction rechecks exact files and rejects unexpected files or data
directory overlap. Missing, expired, changed or unsigned inventory fails
closed. The unsigned local cache has no authority by itself.

The installer manifest generator is unsigned release preparation only.
Production activation still requires reviewed coordinator packaging outside
the application directory, trusted metadata publishing, actual integrated
package-to-relaunch acceptance and the one-time authenticated bootstrap.
