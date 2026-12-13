#!/bin/sh
set -eu

bin=${1:-./lazybox}
run=${LB_RUN:-}
case "$bin" in
    /*) ;;
    *) bin=$(pwd)/$bin ;;
esac

# Relative tree under cwd so MinGW -o works with MSYS2_ARG_CONV_EXCL=*.
root_rel=".lb-embed-$$"
mkdir -p "$root_rel"
trap 'rm -rf "$root_rel"' EXIT
here=$(pwd)
root_abs="$here/$root_rel"

trim() {
    tr -d '\r'
}

fail() {
    echo "embed: $1" >&2
    exit 1
}

pick_cc() {
    if [ -n "${CC:-}" ]; then
        printf '%s\n' "$CC"
        return
    fi
    if command -v cc >/dev/null 2>&1; then
        printf '%s\n' cc
        return
    fi
    printf '%s\n' gcc
}

out=$($run "$bin" sh -c "echo hi" | trim)
[ "$out" = "hi" ] || fail "sh -c got [$out]"

bb_name=busybox
case "$bin" in *.exe|*.EXE) bb_name=busybox.exe ;; esac
cp "$bin" "$root_rel/$bb_name"
chmod +x "$root_rel/$bb_name" || true
out=$($run "$root_abs/$bb_name" sh -c "echo hi" | trim)
[ "$out" = "hi" ] || fail "busybox sh -c got [$out]"

set +e
err=$($run "$bin" sh -c 2>&1 >/dev/null)
st=$?
set -e
[ "$st" = "2" ] || fail "missing sh -c status $st"
echo "$err" | trim | grep -q "needs a command" || fail "missing sh -c message [$err]"

mkdir -p "$root_rel/work/sub"
native_win=0
case "$bin" in *.exe|*.EXE) native_win=1 ;; esac
case "$(uname -s 2>/dev/null || true)" in MINGW*|MSYS*|CYGWIN*) native_win=1 ;; esac

if [ -n "$run" ]; then
    x86_64-w64-mingw32-gcc -std=c11 -Iinclude -Isrc -Isrc/common -o "$root_rel/embed_host.exe" tests/embed_host.c liblazybox-win.a -static -lm -lws2_32
    host="$root_rel/embed_host.exe"
elif [ "$native_win" = 1 ]; then
    cc_bin=$(pick_cc)
    if ! "$cc_bin" -std=c11 -Iinclude -Isrc -Isrc/common -o "$root_rel/embed_host.exe" \
            tests/embed_host.c liblazybox-win.a -static -lm -lws2_32 \
        && ! "$cc_bin" -std=c11 -Iinclude -Isrc -Isrc/common -o "$root_rel/embed_host.exe" \
            tests/embed_host.c liblazybox-win.a -lm -lws2_32; then
        fail "native win embed_host link (cc=$cc_bin)"
    fi
    host="$root_rel/embed_host.exe"
else
    cc_bin=$(pick_cc)
    "$cc_bin" -std=c11 ${CFLAGS:-} -Iinclude -Isrc -Isrc/common -o "$root_rel/embed_host" \
        tests/embed_host.c liblazybox.a ${LDFLAGS:-} -lpthread -lm
    host="$root_rel/embed_host"
fi

work="$root_abs/work"

if [ -n "$run" ]; then
    $run "$host" "$work" || fail "windows host"
else
    "$host" "$work" || fail "host"
fi

echo "embed ok"
