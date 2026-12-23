#!/usr/bin/env bash
# Traverse PE import tables instead of parsing ldd's runtime-dependent output.
# Every non-Windows import must be present beside the packaged executables.
set -euo pipefail
dist=${1:?usage: package-windows-runtime.sh DIST}
system32="$(cygpath -u "${SYSTEMROOT:-${SystemRoot:-C:\\Windows}}")/System32"
test -d "$dist"
declare -a queue=()
declare -A seen=()
while IFS= read -r -d '' file; do queue+=("$file"); done < <(find "$dist" -type f \( -iname '*.exe' -o -iname '*.dll' \) -print0)
test "${#queue[@]}" -gt 0
for (( index=0; index<${#queue[@]}; index++ )); do
  binary=${queue[index]}
  key=${binary,,}
  if [[ -n ${seen[$key]+x} ]]; then continue; fi
  seen[$key]=1
  # objdump failure is fatal; empty imports are legitimate.
  table="$(objdump -p "$binary")"
  while IFS= read -r imported; do
    [[ -n "$imported" ]] || continue
    [[ "$imported" != */* && "$imported" != *\\* && "$imported" != *:* ]] || { echo "Invalid PE import: $imported" >&2; exit 1; }
    lower=${imported,,}
    case "$lower" in
      api-ms-win-*|ext-ms-win-*) continue ;; # Windows API-set virtual DLLs
    esac
    if [[ -f "$system32/$imported" ]]; then continue; fi
    if [[ ! -s "$dist/$imported" ]]; then
      if [[ ! -s "/ucrt64/bin/$imported" ]]; then
        echo "Unresolved non-system import $imported from $binary" >&2
        exit 1
      fi
      cp "/ucrt64/bin/$imported" "$dist/$imported"
    fi
    queue+=("$dist/$imported")
  done < <(printf '%s\n' "$table" | awk '/DLL Name:/ { sub(/^.*DLL Name:[[:space:]]*/,""); sub(/\r$/,""); print }')
done
echo "Verified PE imports for ${#seen[@]} packaged binaries and DLLs."
