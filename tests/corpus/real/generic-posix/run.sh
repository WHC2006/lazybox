#!/bin/sh
# CORPUS: offline=1 win=1
# Common business-script shapes: set -euo, (( )), function, sed -E, head/tail/wc.
set -e
bin=${LB_BIN:?}
run=${LB_RUN:-}
trim() { tr -d '\r'; }

out=$($run "$bin" sh -c 'set -euo pipefail; n=1; ((n=n+2)); function g(){ echo $n; }; g' | trim)
[ "$out" = "3" ] || { echo "generic-posix: arithmetic/function [$out]" >&2; exit 1; }

out=$(printf 'one\ntwo\nthree\n' | $run "$bin" sed -E 's/^t/T/' | trim | $run "$bin" tr '\n' ' ' | trim)
echo "$out" | grep -q Two || { echo "generic-posix: sed -E [$out]" >&2; exit 1; }

out=$(printf 'a\nb\nc\n' | $run "$bin" head -n 2 | $run "$bin" wc -l | trim)
[ "$out" = "2" ] || { echo "generic-posix: head|wc [$out]" >&2; exit 1; }

echo "generic-posix ok"
