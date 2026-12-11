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
    echo "proc: $1" >&2
    exit 1
}

out=$($run "$bin" top | trim)
echo "$out" | grep -q PID || fail "top [$out]"
echo "$out" | grep -q NAME || fail "top names [$out]"

out=$($run "$bin" pstree | trim)
[ -n "$out" ] || fail "pstree empty"

if [ -z "$run" ]; then
    out=$($run "$bin" -c 'pwdx $$' | trim)
    echo "$out" | grep -q ':' || fail "pwdx [$out]"

    out=$($run "$bin" -c 'pmap $$' | trim)
    [ -n "$out" ] || fail "pmap empty"

    out=$($run "$bin" -c 'lsof -p $$' | trim)
    [ -n "$out" ] || fail "lsof empty"

    out=$($run "$bin" fuser . | trim)
    echo "$out" | grep -Eq '[0-9]' || fail "fuser [$out]"

    out=$($run "$bin" watch echo watched | trim)
    [ "$out" = "watched" ] || fail "watch [$out]"

    out=$($run "$bin" iostat | trim)
    echo "$out" | grep -q cpu || fail "iostat [$out]"
    out=$($run "$bin" vmstat | trim)
    echo "$out" | grep -q mem || fail "vmstat [$out]"
    out=$($run "$bin" mpstat | trim)
    echo "$out" | grep -q CPU || fail "mpstat [$out]"

    out=$($run "$bin" -c 'taskset -p $$' | trim)
    echo "$out" | grep -q affinity || fail "taskset [$out]"
    out=$($run "$bin" -c 'ionice -p $$' | trim)
    echo "$out" | grep -q class || fail "ionice [$out]"
    out=$($run "$bin" -c 'chrt -p $$' | trim)
    echo "$out" | grep -q policy || fail "chrt [$out]"

    $run "$bin" -c 'renice -n 0 $$' >/dev/null || fail "renice"
    $run "$bin" killall5 -0 || fail "killall5"

    out=$($run "$bin" sysctl kernel.ostype | trim)
    echo "$out" | grep -q Linux || fail "sysctl [$out]"

    $run "$bin" who >/dev/null || fail "who"
    $run "$bin" users >/dev/null || fail "users"
    $run "$bin" w >/dev/null || fail "w"
    $run "$bin" last >/dev/null || fail "last"
fi

if [ -n "$run" ]; then
    $run "$bin" pstree >/dev/null || fail "wine pstree"
    $run "$bin" who >/dev/null || fail "wine who"
    $run "$bin" top >/dev/null || fail "wine top"
fi

echo "proc ok"
