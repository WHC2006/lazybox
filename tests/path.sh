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
# Wine/cross: LB_RUN set. Native MinGW/MSYS or *.exe: use win archive.
# Otherwise host liblazybox.a.
native_win=0
case "$bin" in *.exe|*.EXE) native_win=1 ;; esac
case "$(uname -s 2>/dev/null || true)" in MINGW*|MSYS*|CYGWIN*) native_win=1 ;; esac

if [ -n "$run" ]; then
    x86_64-w64-mingw32-gcc -std=c11 -Iinclude -Isrc -Isrc/common -o "$root/path_unit.exe" tests/path_unit.c liblazybox-win.a -static -lm -lws2_32 || \
        x86_64-w64-mingw32ucrt-gcc -std=c11 -Iinclude -Isrc -Isrc/common -o "$root/path_unit.exe" tests/path_unit.c liblazybox-win.a -static -lm -lws2_32
    $run "$root/path_unit.exe" || fail "windows path_unit"
elif [ "$native_win" = 1 ]; then
    if ! cc -std=c11 -Iinclude -Isrc -Isrc/common -o "$root/path_unit.exe" tests/path_unit.c liblazybox-win.a -static -lm -lws2_32; then
        fail "native win path_unit link (cwd=$(pwd); lib=$(ls liblazybox-win.a 2>&1))"
    fi
    "$root/path_unit.exe" || fail "path_unit"
else
    cc -std=c11 -Iinclude -Isrc -Isrc/common -o "$root/path_unit" tests/path_unit.c liblazybox.a -lpthread -lm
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
