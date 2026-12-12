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

fail() {
    echo "path: $1" >&2
    exit 1
}

here=$(pwd)
if [ -n "$run" ]; then
    x86_64-w64-mingw32-gcc -std=c11 -Iinclude -Isrc -o "$root/path_unit.exe" tests/path_unit.c liblazybox-win.a -static -lm -lws2_32 || \
        x86_64-w64-mingw32ucrt-gcc -std=c11 -Iinclude -Isrc -o "$root/path_unit.exe" tests/path_unit.c liblazybox-win.a -static -lm -lws2_32
    $run "$root/path_unit.exe" || fail "windows path_unit"
else
    cc -std=c11 -Iinclude -Isrc -o "$root/path_unit" tests/path_unit.c liblazybox.a -lpthread -lm
    "$root/path_unit" || fail "path_unit"
fi

# Shell-visible smoke on the host binary: normalize via cd/pwd where possible.
out=$($run "$bin" -c 'cd /; pwd' | tr -d '\r')
case "$out" in
    /|?:/) ;;
    *)
        # wine may report a drive root
        echo "$out" | grep -Eq '^(/|[A-Za-z]:/)$' || fail "cd / pwd [$out]"
        ;;
esac

echo "path ok"
