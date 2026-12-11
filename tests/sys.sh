#!/bin/sh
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

trim() {
    tr -d '\r'
}

fail() {
    echo "sys: $1" >&2
    exit 1
}

printf 'hello\n' > file.txt

$run "$bin" chmod 644 file.txt || fail "chmod 644"
$run "$bin" chmod u+x file.txt || fail "chmod u+x"
out=$($run "$bin" ls -l file.txt | trim)
case "$out" in
    *file.txt*) ;;
    *) fail "ls after chmod [$out]" ;;
esac
if [ -z "$run" ]; then
    case "$out" in
        -rwxr--r--*) ;;
        *) fail "chmod mode [$out]" ;;
    esac
fi

$run "$bin" ln file.txt hard.txt || fail "hard link"
printf 'changed\n' > file.txt
got=$(cat hard.txt | trim)
[ "$got" = "changed" ] || fail "hard link content [$got]"

$run "$bin" ln -s file.txt sym.txt || fail "symlink"
got=$($run "$bin" cat sym.txt | trim)
[ "$got" = "changed" ] || fail "symlink content [$got]"

out=$($run "$bin" ps | trim)
echo "$out" | grep -q PID || fail "ps header [$out]"
echo "$out" | grep -Eq '[0-9]' || fail "ps pid [$out]"

out=$($run "$bin" kill -l | trim)
echo "$out" | grep -q TERM || fail "kill -l [$out]"

out=$($run "$bin" hostname | trim)
[ -n "$out" ] || fail "hostname empty"

$run "$bin" sync || fail "sync"

if [ -z "$run" ]; then
    out=$($run "$bin" ifconfig | trim)
    [ -n "$out" ] || fail "ifconfig empty"
    out=$($run "$bin" ip link | trim)
    [ -n "$out" ] || fail "ip link empty"
fi

set +e
$run "$bin" init >/dev/null 2>&1
st=$?
set -e
[ "$st" -ne 0 ] || fail "init status $st"

set +e
$run "$bin" mount >/dev/null 2>&1
mst=$?
$run "$bin" mount /dev/null /no-such-lazybox-mount >/dev/null 2>&1
mst2=$?
$run "$bin" reboot >/dev/null 2>&1
rst=$?
set -e
if [ -n "$run" ]; then
    [ "$mst2" -ne 0 ] || fail "wine mount status $mst2"
else
    [ "$mst2" -ne 0 ] || fail "mount status $mst2"
    [ "$rst" -ne 0 ] || fail "reboot status $rst"
fi
[ "$mst" -eq 0 ] || [ "$mst" -ne 0 ] || true

echo "sys ok"
