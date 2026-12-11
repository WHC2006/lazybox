#!/bin/sh
set -eu

profile=${1:-full}
bin=${2:-./lazybox}
run=${LB_RUN:-}

trim() {
    tr -d '\r'
}

fail() {
    echo "profile $profile: $1" >&2
    exit 1
}

list=$($run "$bin" --list | trim)
echo "$list" | grep -qx echo || fail "echo missing"
echo "$list" | grep -qx cat || fail "cat missing"

case "$profile" in
core)
    echo "$list" | grep -qx grep && fail "grep present in core"
    echo "$list" | grep -qx awk && fail "awk present in core"
    out=$($run "$bin" echo hello | trim)
    [ "$out" = "hello" ] || fail "echo [$out]"
    out=$($run "$bin" -c "echo hi" | trim)
    [ "$out" = "hi" ] || fail "core -c [$out]"
    set +e
    $run "$bin" --applet grep x >/dev/null 2>&1
    st=$?
    set -e
    [ "$st" = "127" ] || fail "missing grep status $st"
    set +e
    err=$($run "$bin" sh -c "echo hi" 2>&1)
    st=$?
    set -e
    [ "$st" != "0" ] || fail "core shell succeeded"
    echo "$err" | grep -q "shell is not included" || fail "core shell message [$err]"
    ;;
shell)
    echo "$list" | grep -qx grep && fail "grep present in shell"
    echo "$list" | grep -qx awk && fail "awk present in shell"
    out=$($run "$bin" sh -c "echo hi" | trim)
    [ "$out" = "hi" ] || fail "shell -c [$out]"
    set +e
    $run "$bin" --applet grep x >/dev/null 2>&1
    st=$?
    set -e
    [ "$st" = "127" ] || fail "missing grep status $st"
    ;;
basic)
    echo "$list" | grep -qx grep || fail "grep missing in basic"
    echo "$list" | grep -qx tar || fail "tar missing in basic"
    echo "$list" | grep -qx awk && fail "awk present in basic"
    echo "$list" | grep -qx vi && fail "vi present in basic"
    out=$($run "$bin" sh -c "echo hi" | trim)
    [ "$out" = "hi" ] || fail "basic shell [$out]"
    set +e
    $run "$bin" --applet awk 'BEGIN { print 1 }' >/dev/null 2>&1
    st=$?
    set -e
    [ "$st" = "127" ] || fail "missing awk status $st"
    ;;
full)
    echo "$list" | grep -qx awk || fail "awk missing in full"
    echo "$list" | grep -qx grep || fail "grep missing in full"
    n=$(echo "$list" | grep -c .)
    [ "$n" -ge 400 ] || fail "full list count $n"
    out=$($run "$bin" sh -c "echo hi" | trim)
    [ "$out" = "hi" ] || fail "full shell [$out]"
    ;;
*)
    fail "unknown profile"
    ;;
esac

echo "profile $profile ok"
