#!/usr/bin/env bash
# Stage the reviewed ENS runtime beside a wallet package.
#
# Usage: scripts/ci/stage-ens-runtime.sh <runtime-source-dir> <package-dir>
#
# <runtime-source-dir> must contain node (or node.exe on Windows),
# ens-desktop.mjs and build-pins.json produced by the reviewed SDK
# ens-runtime/build.mjs. The destination gets <package-dir>/ens-runtime/.
set -euo pipefail

if [ "$#" -ne 2 ]; then
    echo "Usage: $0 <runtime-source-dir> <package-dir>" >&2
    exit 2
fi

ROOT="$1"
DEST="$2"
NODE_NAME="node"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) NODE_NAME="node.exe" ;;
esac

if [ -f "${ROOT}/ens-runtime/ens-desktop.mjs" ]; then
    SRC="${ROOT}/ens-runtime"
    PINS="${ROOT}/build-pins.json"
else
    SRC="${ROOT}"
    PINS="${ROOT}/build-pins.json"
fi

if [ ! -f "${SRC}/${NODE_NAME}" ] || [ ! -f "${SRC}/ens-desktop.mjs" ] || [ ! -f "${PINS}" ]; then
    echo "ENS runtime source is incomplete: need ${NODE_NAME}, ens-desktop.mjs, build-pins.json in ${ROOT}" >&2
    exit 3
fi

python3 - "${PINS}" "${SRC}/${NODE_NAME}" "${SRC}/ens-desktop.mjs" <<'PY'
import hashlib, json, sys
pins = json.load(open(sys.argv[1], encoding='utf-8'))
def sha(path):
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for chunk in iter(lambda: f.read(1 << 20), b''):
            h.update(chunk)
    return h.hexdigest()
checks = [('TRI_ENS_NODE_SHA256', sys.argv[2]), ('TRI_ENS_BRIDGE_SHA256', sys.argv[3])]
for key, path in checks:
    expected = pins.get(key, '')
    if len(expected) != 64 or any(c not in '0123456789abcdefABCDEF' for c in expected):
        raise SystemExit(f'invalid {key} in build-pins.json')
    actual = sha(path)
    if actual.lower() != expected.lower():
        raise SystemExit(f'{key} mismatch for {path}')
PY

mkdir -p "${DEST}/ens-runtime"
install -m 0755 "${SRC}/${NODE_NAME}" "${DEST}/ens-runtime/${NODE_NAME}"
install -m 0644 "${SRC}/ens-desktop.mjs" "${DEST}/ens-runtime/ens-desktop.mjs"
install -m 0644 "${PINS}" "${DEST}/ens-runtime/build-pins.json"
echo "Staged ENS runtime into ${DEST}/ens-runtime"
ls -l "${DEST}/ens-runtime"
