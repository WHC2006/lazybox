#!/bin/sh
# CORPUS: offline=1 win=1
# Patterns from starship-style installers: need cmd, uname, tar, install -d.
set -e
bin=${LB_BIN:?}
run=${LB_RUN:-}
trim() { tr -d '\r'; }

out=$($run "$bin" uname -s | trim)
[ -n "$out" ] || { echo "starship-patterns: uname" >&2; exit 1; }

root=$($run "$bin" mktemp -d | trim)
$run "$bin" install -d "$root/bin" || { echo "starship-patterns: install -d" >&2; exit 1; }

# Keep find|xargs entirely inside one lazybox shell so LB_RUN is not nested
# (wine-inside-wine) and Windows path forms stay consistent.
$run "$bin" sh -c '
set -e
printf payload > "$1/bin/starship"
chmod +x "$1/bin/starship" 2>/dev/null || true
mkdir -p "$1/src"
printf a > "$1/src/a.txt"
printf b > "$1/src/b.txt"
find "$1/src" -name "*.txt" -print | xargs -I{} test -f {}
' _ "$root" || { echo "starship-patterns: find|xargs" >&2; exit 1; }

$run "$bin" rm -rf "$root"
echo "starship-patterns ok"
