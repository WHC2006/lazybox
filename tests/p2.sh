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

fail() {
    echo "p2: $1" >&2
    exit 1
}

trim() {
    tr -d '\r'
}

printf 'int main(void){return 0;}\n' > a.c
printf 'hello\n' > hello.txt
printf 'c\nb\na\nb\n' > words.txt
printf 'a\na\nb\n' > uniq.txt
printf 'abc' > abc.bin

out=$($run "$bin" -c "find . -name '*.c'" | trim)
echo "$out" | grep -q 'a\.c' || fail "find got [$out]"

out=$($run "$bin" -c "echo a b | xargs echo" | trim)
[ "$out" = "a b" ] || fail "xargs got [$out]"

out=$($run "$bin" -c "sort words.txt" | trim)
[ "$out" = "a
b
b
c" ] || fail "sort got [$out]"

out=$($run "$bin" -c "sort -u words.txt" | trim)
[ "$out" = "a
b
c" ] || fail "sort -u got [$out]"

out=$($run "$bin" -c "uniq uniq.txt" | trim)
[ "$out" = "a
b" ] || fail "uniq got [$out]"

out=$($run "$bin" -c "echo a:b:c | cut -d : -f 2" | trim)
[ "$out" = "b" ] || fail "cut got [$out]"

out=$($run "$bin" -c "echo abc | tr a-z A-Z" | trim)
[ "$out" = "ABC" ] || fail "tr got [$out]"

out=$($run "$bin" -c "basename /tmp/a.c" | trim)
[ "$out" = "a.c" ] || fail "basename got [$out]"

out=$($run "$bin" -c "dirname /tmp/a.c" | trim)
[ "$out" = "/tmp" ] || fail "dirname got [$out]"

out=$($run "$bin" -c "which echo" | trim)
echo "$out" | grep -q 'echo' || fail "which got [$out]"

out=$($run "$bin" -c "sha256sum abc.bin" | trim)
echo "$out" | grep -q 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad' || fail "sha256sum got [$out]"

echo "p2 ok"
