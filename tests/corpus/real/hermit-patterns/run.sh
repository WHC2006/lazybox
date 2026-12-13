#!/bin/sh
# CORPUS: offline=1 win=1
# Patterns from hermit / curl|sh installers: pipefail, mktemp, sed capture, sha256sum -c.
set -e
bin=${LB_BIN:?}
run=${LB_RUN:-}
trim() { tr -d '\r'; }

out=$($run "$bin" sh -c 'set -euo pipefail; echo ok' | trim)
[ "$out" = "ok" ] || { echo "hermit-patterns: pipefail [$out]" >&2; exit 1; }

d=$($run "$bin" mktemp -d | trim)
[ -n "$d" ] || { echo "hermit-patterns: mktemp -d" >&2; exit 1; }
echo body > "$d/payload"
sum=$($run "$bin" sha256sum "$d/payload" | trim)
printf '%s\n' "$sum" > "$d/payload.sha"
out=$($run "$bin" sha256sum -c "$d/payload.sha" | trim)
echo "$out" | grep -q OK || { echo "hermit-patterns: sha256sum -c [$out]" >&2; exit 1; }

out=$(printf '  "tag_name": "v1.2.3",\n' | $run "$bin" sed -n 's/^[[:space:]]*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | trim)
[ "$out" = "v1.2.3" ] || { echo "hermit-patterns: sed [$out]" >&2; exit 1; }

# curl flag parse (no network): closed port must fail
set +e
$run "$bin" curl -fsSL --retry 0 --connect-timeout 1 http://127.0.0.1:1/ >/dev/null 2>&1
crc=$?
set -e
[ "$crc" -ne 0 ] || { echo "hermit-patterns: curl should fail" >&2; exit 1; }

rm -rf "$d"
echo "hermit-patterns ok"
