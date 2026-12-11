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
    echo "consolehw: $1" >&2
    exit 1
}

out=$($run "$bin" resize | trim)
echo "$out" | grep -Eq '[0-9]' || fail "resize [$out]"
$run "$bin" reset >/dev/null || fail "reset"
$run "$bin" beep >/dev/null || fail "beep"
if $run "$bin" chvt >/dev/null 2>&1; then
    fail "chvt missing"
fi
if $run "$bin" setfont missing-font >/dev/null 2>&1; then
    fail "setfont missing"
fi
if $run "$bin" hdparm >/dev/null 2>&1; then
    fail "hdparm missing"
fi
$run "$bin" showkey </dev/null || fail "showkey"

out=$($run "$bin" ascii | trim)
echo "$out" | grep -q '0x41' || fail "ascii [$out]"

out=$($run "$bin" cal 12 2026 | trim)
echo "$out" | grep -q December || fail "cal [$out]"

out=$($run "$bin" factor 12 | trim)
echo "$out" | grep -q ' 2' || fail "factor 2 [$out]"
echo "$out" | grep -q ' 3' || fail "factor 3 [$out]"

out=$($run "$bin" bc '1+2' | trim)
[ "$out" = "3" ] || fail "bc [$out]"

out=$(printf '2 3 + p\n' | $run "$bin" dc | trim)
[ "$out" = "5" ] || fail "dc [$out]"

printf 'alpha\nbeta\ngamma\n' > lines
out=$(printf 'alpha\nbeta\ngamma\n' | $run "$bin" shuf | trim)
echo "$out" | grep -q alpha || fail "shuf alpha [$out]"
echo "$out" | grep -q beta || fail "shuf beta [$out]"
echo "$out" | grep -q gamma || fail "shuf gamma [$out]"

out=$(printf 'a b\nb c\n' | $run "$bin" tsort | trim)
echo "$out" | grep -q a || fail "tsort [$out]"
first=$(printf '%s\n' "$out" | sed -n '1p')
[ "$first" = "a" ] || fail "tsort order [$out]"

out=$($run "$bin" bbconfig | trim)
echo "$out" | grep -q CONFIG_ || fail "bbconfig [$out]"

printf 'letter\n' > note
$run "$bin" lpr note || fail "lpr"
out=$($run "$bin" lpq | trim)
echo "$out" | grep -q note || fail "lpq [$out]"

printf 'hello mail\n' | $run "$bin" sendmail user@example || fail "sendmail"
got=$($run "$bin" cat var/spool/mail/outbox | trim)
echo "$got" | grep -q 'hello mail' || fail "sendmail store [$got]"

printf 'mime body\n' > body
$run "$bin" makemime body > mime || fail "makemime"
out=$($run "$bin" reformime < mime | trim)
echo "$out" | grep -q 'mime body' || fail "reformime [$out]"

out=$($run "$bin" getenforce | trim)
echo "$out" | grep -Eq 'Enforcing|Permissive|Disabled' || fail "getenforce [$out]"

printf 'flashdata\n' > flashsrc
$run "$bin" flashcp flashsrc flashdst || fail "flashcp"
got=$($run "$bin" cat flashdst | trim)
[ "$got" = "flashdata" ] || fail "flashcp copy [$got]"
out=$($run "$bin" nanddump flashdst | trim)
[ "$out" = "flashdata" ] || fail "nanddump [$out]"

if [ -n "$run" ]; then
    out=$($run "$bin" resize | trim)
    echo "$out" | grep -Eq '[0-9]' || fail "wine resize [$out]"
    $run "$bin" reset >/dev/null || fail "wine reset"
    $run "$bin" beep >/dev/null || fail "wine beep"
    $run "$bin" ascii >/dev/null || fail "wine ascii"
    $run "$bin" cal >/dev/null || fail "wine cal"
    $run "$bin" factor 12 >/dev/null || fail "wine factor"
fi

echo "consolehw ok"
