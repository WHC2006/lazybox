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

trim() {
    tr -d '\r'
}

fail() {
    echo "embed: $1" >&2
    exit 1
}

out=$($run "$bin" sh -c "echo hi" | trim)
[ "$out" = "hi" ] || fail "sh -c got [$out]"

cp "$bin" "$root/busybox"
chmod +x "$root/busybox" || true
out=$($run "$root/busybox" sh -c "echo hi" | trim)
[ "$out" = "hi" ] || fail "busybox sh -c got [$out]"

set +e
err=$($run "$bin" sh -c 2>&1 >/dev/null)
st=$?
set -e
[ "$st" = "2" ] || fail "missing sh -c status $st"
echo "$err" | trim | grep -q "needs a command" || fail "missing sh -c message [$err]"

mkdir -p "$root/work/sub"
here=$(pwd)
if [ -n "$run" ]; then
    x86_64-w64-mingw32-gcc -std=c11 -Iinclude -Isrc -o "$root/embed_host.exe" tests/embed_host.c liblazybox-win.a -static -lm -lws2_32
    host="$root/embed_host.exe"
else
    cc -std=c11 -Iinclude -Isrc -o "$root/embed_host" tests/embed_host.c liblazybox.a -lpthread -lm
    host="$root/embed_host"
fi

work=$root/work
case "$work" in
    /*) ;;
    *) work=$here/$work ;;
esac

if [ -n "$run" ]; then
    $run "$host" "$work" || fail "windows host"
else
    "$host" "$work" || fail "host"
fi

echo "embed ok"
