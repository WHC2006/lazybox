#!/bin/sh
# Phase D/F: real-script corpus — prevent userspace fidelity regressions.
set -eu

bin=${1:-./lazybox}
run=${LB_RUN:-}
case "$bin" in
    /*) ;;
    *) bin=$(pwd)/$bin ;;
esac

root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
cd "$root"

trim() { tr -d '\r'; }
fail() { echo "corpus: $1" >&2; exit 1; }

# set -euo pipefail variants
out=$($run "$bin" sh -c 'set -euo pipefail; echo $#:$1' | trim)
[ "$out" = "0:" ] || fail "set -euo pipefail [$out]"
out=$($run "$bin" sh -c 'set -eo pipefail; echo $#:$1' | trim)
[ "$out" = "0:" ] || fail "set -eo pipefail [$out]"
out=$($run "$bin" sh -c 'set -o pipefail; false | true; echo $?' | trim)
[ "$out" != "0" ] || fail "pipefail on [$out]"

# [[ ]] / =~ / (( ))
out=$($run "$bin" sh -c '[[ -n x ]] && echo y' | trim)
[ "$out" = "y" ] || fail "[[ -n [$out]"
out=$($run "$bin" sh -c '[[ abc =~ ^ab ]]; echo $?' | trim)
[ "$out" = "0" ] || fail "[[ =~ [$out]"
out=$($run "$bin" sh -c 'n=1; ((n=n+2)); echo $n:$?' | trim)
[ "$out" = "3:0" ] || fail "((n)) [$out]"

# function + command -v
out=$($run "$bin" sh -c 'function greeter() { echo hi; }; greeter' | trim)
[ "$out" = "hi" ] || fail "function [$out]"
$run "$bin" sh -c 'command -v definitely_missing_xyz' >/dev/null 2>&1 \
    && fail "command -v missing should fail" || true
$run "$bin" sh -c 'command -v echo' >/dev/null || fail "command -v echo"

# ln -fs
echo a > srcf
$run "$bin" ln -fs srcf linkf || fail "ln -fs"
[ -L linkf ] || fail "ln -fs not symlink"

# mktemp -d + trap EXIT cleanup pattern
out=$($run "$bin" sh -c 'd=$(mktemp -d); trap "rm -rf \"$d\"" EXIT; echo x > "$d/f"; test -f "$d/f"; echo ok' | trim)
[ "$out" = "ok" ] || fail "mktemp/trap [$out]"

# sha256sum -c
echo body > payload
sum=$($run "$bin" sha256sum payload | trim)
printf '%s\n' "$sum" > payload.sha
out=$($run "$bin" sha256sum -c payload.sha | trim)
echo "$out" | grep -q OK || fail "sha256sum -c [$out]"

# sh -s positional args (hermit-update style)
out=$(printf 'echo $1:$2\n' | $run "$bin" sh -s -- alpha beta | trim)
[ "$out" = "alpha:beta" ] || fail "sh -s [$out]"

# curl flag parse smoke (no network required for --help-ish unknown URL fail)
set +e
$run "$bin" curl -fsSL --retry 0 --connect-timeout 1 --progress-bar http://127.0.0.1:1/ >/dev/null 2>&1
crc=$?
set -e
[ "$crc" -ne 0 ] || fail "curl should fail to closed port"

# sed BRE capture + printf %s must not truncate (hermit tag_name path)
out=$(printf '  "tag_name": "v9.9.9",\n' | $run "$bin" sed -n 's/^[[:space:]]*"tag_name":[[:space:]]*"\([^"]*\)".*/\1/p' | trim)
[ "$out" = "v9.9.9" ] || fail "sed capture [$out]"
big=$(printf 'x%.0s' $(seq 1 2000))
out=$($run "$bin" sh -c 'printf %s "$1" | wc -c' _ "$big" | trim)
[ "$out" = "2000" ] || fail "printf %s size [$out]"

echo "corpus ok"
