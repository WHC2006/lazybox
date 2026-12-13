#!/bin/sh
# CORPUS: offline=1 win=1
# Patterns from get.docker.com style flows: tar cz/xz roundtrip, grep -E, mktemp.
set -e
bin=${LB_BIN:?}
run=${LB_RUN:-}
trim() { tr -d '\r'; }

root=$($run "$bin" mktemp -d | trim)
cd "$root"
mkdir -p tree/bin
echo hello > tree/bin/app
echo 'v1.0.0' > tree/VERSION

$run "$bin" tar -czf bundle.tar.gz tree || { echo "docker-patterns: tar czf" >&2; exit 1; }
rm -rf tree
$run "$bin" tar -xzf bundle.tar.gz || { echo "docker-patterns: tar xzf" >&2; exit 1; }
[ -f tree/bin/app ] || { echo "docker-patterns: missing app" >&2; exit 1; }
out=$(cat tree/bin/app | trim)
[ "$out" = "hello" ] || { echo "docker-patterns: content [$out]" >&2; exit 1; }

out=$(printf 'alpha\nbeta\n' | $run "$bin" grep -E '^(al|be)' | trim | head -n1)
[ "$out" = "alpha" ] || { echo "docker-patterns: grep -E [$out]" >&2; exit 1; }

cd /
rm -rf "$root"
echo "docker-patterns ok"
