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
    echo "p1: $1" >&2
    exit 1
}

trim() {
    tr -d '\r'
}

printf 'one\ntwo\nthree\n' > lines.txt
printf 'int main(void){return 0;}\n' > a.c

$run "$bin" -c "mkdir -p a/b"
[ -d a/b ] || fail "mkdir -p"

$run "$bin" -c "touch f"
$run "$bin" -c "test -f f" || fail "touch"

$run "$bin" -c "cp a.c copy.c"
cmp -s a.c copy.c || fail "cp"

$run "$bin" -c "mv copy.c moved.c"
[ ! -e copy.c ] || fail "mv left source"
[ -f moved.c ] || fail "mv missing dest"

$run "$bin" -c "rm moved.c"
[ ! -e moved.c ] || fail "rm"

out=$($run "$bin" -c "head -n 1 lines.txt" | trim)
[ "$out" = "one" ] || fail "head got [$out]"

out=$($run "$bin" -c "tail -n 1 lines.txt" | trim)
[ "$out" = "three" ] || fail "tail got [$out]"

out=$($run "$bin" -c "wc -l lines.txt" | trim)
case "$out" in
    3*) ;;
    *) fail "wc got [$out]" ;;
esac

out=$($run "$bin" -c "echo hello | sed 's/hello/hi/'" | trim)
[ "$out" = "hi" ] || fail "sed got [$out]"

echo "p1 ok"
