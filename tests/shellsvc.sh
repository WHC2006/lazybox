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
    echo "shellsvc: $1" >&2
    exit 1
}

$run "$bin" -c ':' || fail "colon"
$run "$bin" -c '[[ a = a ]]' || fail "dbracket true"
if $run "$bin" -c '[[ a = b ]]'; then
    fail "dbracket false"
fi
$run "$bin" -c 'let 1+2' || fail "let nonzero"
if $run "$bin" -c 'let 0'; then
    fail "let zero"
fi

out=$($run "$bin" -c 'echo hi; history' | trim)
echo "$out" | grep -q 'echo hi' || fail "history [$out]"

out=$($run "$bin" -c 'help' | trim)
echo "$out" | grep -q history || fail "help [$out]"

out=$($run "$bin" -c 'times' | trim)
[ -n "$out" ] || fail "times empty"

out=$($run "$bin" -c 'ulimit -n' | trim)
echo "$out" | grep -Eq '[0-9]|unlimited' || fail "ulimit [$out]"

mkdir sub
out=$($run "$bin" -c 'chdir sub; pwd' | trim)
echo "$out" | grep -q sub || fail "chdir [$out]"

out=$($run "$bin" ash -c 'echo ashok' | trim)
[ "$out" = "ashok" ] || fail "ash [$out]"
out=$($run "$bin" bash -c 'echo bashok' | trim)
[ "$out" = "bashok" ] || fail "bash [$out]"
out=$($run "$bin" hush -c 'echo hushok' | trim)
[ "$out" = "hushok" ] || fail "hush [$out]"

printf '* * * * * echo cronok > marker\n' > jobs
$run "$bin" crontab jobs || fail "crontab"
out=$($run "$bin" crontab -l | trim)
echo "$out" | grep -q cronok || fail "crontab -l [$out]"
$run "$bin" crond -f || fail "crond"
got=$($run "$bin" cat marker | trim)
[ "$got" = "cronok" ] || fail "crond marker [$got]"

mkdir env
printf 'bar\n' > env/FOO
out=$($run "$bin" envdir env printenv FOO | trim)
[ "$out" = "bar" ] || fail "envdir [$out]"

out=$($run "$bin" envuidgid root printenv UID | trim)
echo "$out" | grep -Eq '[0-9]' || fail "envuidgid [$out]"

out=$($run "$bin" chpst echo chpstok | trim)
[ "$out" = "chpstok" ] || fail "chpst [$out]"
out=$($run "$bin" setuidgid root echo suidok | trim)
[ "$out" = "suidok" ] || fail "setuidgid [$out]"
out=$($run "$bin" softlimit echo softok | trim)
[ "$out" = "softok" ] || fail "softlimit [$out]"

mkdir svc
printf 'echo runok > ran\n' > svc/run
$run "$bin" runsv svc || fail "runsv"
got=$($run "$bin" cat ran | trim)
[ "$got" = "runok" ] || fail "runsv output [$got]"
$run "$bin" svok svc || fail "svok"
if $run "$bin" svok missing >/dev/null 2>&1; then
    fail "svok missing"
fi

mkdir log
printf 'logline\n' | $run "$bin" svlogd log || fail "svlogd"
got=$($run "$bin" cat log/current | trim)
[ "$got" = "logline" ] || fail "svlogd output [$got]"

if [ -n "$run" ]; then
    $run "$bin" -c ':' || fail "wine colon"
    $run "$bin" -c '[[ a = a ]]' || fail "wine dbracket"
    $run "$bin" -c 'help' >/dev/null || fail "wine help"
    out=$($run "$bin" ash -c 'echo ashok' | trim)
    [ "$out" = "ashok" ] || fail "wine ash [$out]"
fi

echo "shellsvc ok"
