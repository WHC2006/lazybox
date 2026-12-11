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

printf 'int main(void){return 0;}\n' > a.c
mkdir sub
printf 'note\n' > sub/note.txt

trim() {
    tr -d '\r'
}

fail() {
    echo "stage1: $1" >&2
    exit 1
}

out=$($run "$bin" -c "true && echo yes" | trim)
[ "$out" = "yes" ] || fail "true && echo yes got [$out]"

out=$($run "$bin" -c "false && echo no" | trim)
[ -z "$out" ] || fail "false && echo no got [$out]"

out=$($run "$bin" -c "false || echo yes" | trim)
[ "$out" = "yes" ] || fail "false || echo yes got [$out]"

out=$($run "$bin" -c "false; echo after" | trim)
[ "$out" = "after" ] || fail "false; echo after got [$out]"
set +e
$run "$bin" -c "false; echo after" >/dev/null
st=$?
set -e
[ "$st" -eq 0 ] || fail "false; echo after status $st"

out=$($run "$bin" -c "FOO=bar; echo \"\$FOO\"" | trim)
[ "$out" = "bar" ] || fail "FOO=bar echo got [$out]"

out=$($run "$bin" -c "FOO=bar; echo '\$FOO'" | trim)
[ "$out" = "\$FOO" ] || fail "single quote got [$out]"

out=$($run "$bin" -c "false; echo \$?" | trim)
[ "$out" = "1" ] || fail "status got [$out]"

pwd1=$($run "$bin" -c "pwd" | trim)
out=$($run "$bin" -c "cd sub && pwd" | trim)
case "$out" in
    */sub) ;;
    *) fail "cd pwd got [$out]" ;;
esac
pwd2=$($run "$bin" -c "pwd" | trim)
[ "$pwd1" = "$pwd2" ] || fail "pwd changed across calls [$pwd1] [$pwd2]"

out=$($run "$bin" -c "test -f a.c && echo found" | trim)
[ "$out" = "found" ] || fail "test -f got [$out]"

out=$($run "$bin" -c "[ -d sub ] && echo dir" | trim)
[ "$out" = "dir" ] || fail "[ -d ] got [$out]"

set +e
out=$($run "$bin" -c "exit 7; echo no" | trim)
$run "$bin" -c "exit 7; echo no" >/dev/null
st=$?
set -e
[ -z "$out" ] || fail "exit printed [$out]"
[ "$st" -eq 7 ] || fail "exit status $st"

$run "$bin" -c "ls -la | grep .c > out.txt"
grep -q 'a\.c' out.txt || fail "slice command broke"

echo "stage1 ok"
