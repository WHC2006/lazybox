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
    echo "admin: $1" >&2
    exit 1
}

mkdir -p d
printf 'hello\n' > d/a.txt
out=$($run "$bin" du d | trim)
echo "$out" | grep -Eq '[0-9]' || fail "du [$out]"

out=$($run "$bin" groups | trim)
[ -n "$out" ] || fail "groups empty"

printf 'payload\n' > file.txt
printf 'file.txt\n' | $run "$bin" cpio -o > pack.cpio || fail "cpio -o"
out=$($run "$bin" cpio -t < pack.cpio | trim)
echo "$out" | grep -q file.txt || fail "cpio -t [$out]"
rm -f file.txt
$run "$bin" cpio -i < pack.cpio || fail "cpio -i"
got=$($run "$bin" cat file.txt | trim)
[ "$got" = "payload" ] || fail "cpio content [$got]"

out=$($run "$bin" pgrep lazybox | trim)
[ -n "$out" ] || fail "pgrep empty"

$run "$bin" timeout 2 true || fail "timeout true"
set +e
$run "$bin" timeout 2 false
st=$?
set -e
[ "$st" -ne 0 ] || fail "timeout false status $st"

out=$($run "$bin" -c "type cd" | trim)
echo "$out" | grep -q builtin || fail "type cd [$out]"
out=$($run "$bin" -c "type ls" | trim)
echo "$out" | grep -q applet || fail "type ls [$out]"

printf 'FOO=bar\n' > s.sh
out=$($run "$bin" -c "source s.sh; echo \$FOO" | trim)
[ "$out" = "bar" ] || fail "source [$out]"

set +e
$run "$bin" sh -e -c "false; echo survived" > sh-e.out
st=$?
set -e
out=$(trim < sh-e.out)
[ "$st" -ne 0 ] || fail "sh -e status $st"
[ "$out" != "survived" ] || fail "sh -e continued [$out]"

set +e
$run "$bin" wget http://127.0.0.1:1/missing >/dev/null 2>&1
st=$?
set -e
[ "$st" -ne 0 ] || fail "wget status $st"

if [ -n "$run" ]; then
    set +e
    $run "$bin" hwclock >/dev/null 2>&1
    hst=$?
    $run "$bin" lsmod >/dev/null 2>&1
    lst=$?
    set -e
    [ "$hst" -ne 0 ] || fail "wine hwclock status $hst"
    [ "$lst" -ne 0 ] || fail "wine lsmod status $lst"
fi

echo "admin ok"
