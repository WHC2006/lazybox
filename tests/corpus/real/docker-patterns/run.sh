#!/bin/sh
# CORPUS: offline=1 win=1
# Patterns from get.docker.com style flows: tar cz/xz roundtrip, grep -E, mktemp.
set -e
bin=${LB_BIN:?}
run=${LB_RUN:-}
trim() { tr -d '\r'; }

# Keep all path ops inside lazybox so Windows drive-resolved mktemp paths
# stay consistent (MSYS /tmp ≠ D:/tmp; wine Z:/tmp ≠ host /tmp).
$run "$bin" sh -c '
set -e
root=$(mktemp -d)
cd "$root"
mkdir -p tree/bin
printf hello > tree/bin/app
printf "v1.0.0\n" > tree/VERSION
tar -czf bundle.tar.gz tree
rm -rf tree
tar -xzf bundle.tar.gz
test -f tree/bin/app
got=$(cat tree/bin/app)
test "$got" = "hello"
cd /
rm -rf "$root"
echo docker-ok
' | trim | grep -q docker-ok || { echo "docker-patterns: tar roundtrip" >&2; exit 1; }

out=$(printf 'alpha\nbeta\n' | $run "$bin" grep -E '^(al|be)' | trim | head -n1)
[ "$out" = "alpha" ] || { echo "docker-patterns: grep -E [$out]" >&2; exit 1; }

echo "docker-patterns ok"
