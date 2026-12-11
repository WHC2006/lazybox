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
    echo "edit: $1" >&2
    exit 1
}

printf 'view-me\nsecond\n' > view.txt
out=$($run "$bin" more view.txt | trim)
[ "$out" = "$(printf 'view-me\nsecond')" ] || fail "more [$out]"
out=$($run "$bin" less view.txt | trim)
[ "$out" = "$(printf 'view-me\nsecond')" ] || fail "less [$out]"

if $run "$bin" more missing-view.txt >/dev/null 2>&1; then
    fail "more missing status"
fi

printf 'a\nhello\nworld\n.\nw\nq\n' | $run "$bin" ed edited.txt >/dev/null || fail "ed"
got=$($run "$bin" cat edited.txt | trim)
[ "$got" = "$(printf 'hello\nworld')" ] || fail "ed content [$got]"

printf 'i\nalpha\nbeta\n.\n:wq\n' | $run "$bin" vi edited-vi.txt >/dev/null || fail "vi"
got=$($run "$bin" cat edited-vi.txt | trim)
[ "$got" = "$(printf 'alpha\nbeta')" ] || fail "vi content [$got]"

if [ -n "$run" ]; then
    $run "$bin" more view.txt >/dev/null || fail "wine more"
    printf 'a\nwine\n.\nw\nq\n' | $run "$bin" ed wine-ed.txt >/dev/null || fail "wine ed"
    printf 'i\nwine\n.\n:wq\n' | $run "$bin" vi wine-vi.txt >/dev/null || fail "wine vi"
fi

echo "edit ok"
