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
echo payload > "$root/bin/starship"
$run "$bin" chmod +x "$root/bin/starship" 2>/dev/null || chmod +x "$root/bin/starship"

# find + xargs -I style batch rename path check
mkdir -p "$root/src"
echo a > "$root/src/a.txt"
echo b > "$root/src/b.txt"
$run "$bin" find "$root/src" -name '*.txt' -print | $run "$bin" xargs -I{} $run "$bin" sh -c 'test -f "$1"' _ {} \
    || { echo "starship-patterns: find|xargs" >&2; exit 1; }

rm -rf "$root"
echo "starship-patterns ok"
