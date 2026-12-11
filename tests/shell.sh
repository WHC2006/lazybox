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
    echo "shell: $1" >&2
    exit 1
}

out=$($run "$bin" -c "case abc in a*) echo hit ;; *) echo miss ;; esac" | trim)
[ "$out" = "hit" ] || fail "case got [$out]"

out=$($run "$bin" -c "n=0; until test \$n -eq 2; do n=2; done; echo \$n" | trim)
[ "$out" = "2" ] || fail "until got [$out]"

out=$($run "$bin" -c "{ echo a; echo b; }" | trim)
[ "$out" = "$(printf 'a\nb')" ] || fail "group got [$out]"

mkdir sub
before=$($run "$bin" -c "pwd" | trim)
$run "$bin" -c "(cd sub; pwd)" >/dev/null
after=$($run "$bin" -c "pwd" | trim)
[ "$before" = "$after" ] || fail "subshell pwd leaked [$before] [$after]"
out=$($run "$bin" -c "cd sub; pwd; cd ..; (cd sub; pwd); pwd" | trim)
# each -c starts fresh; check inside one command
out=$($run "$bin" -c "mkdir -p sub2; (cd sub2; pwd); pwd" | trim)
outer=$(printf '%s\n' "$out" | sed -n '2p')
inner=$(printf '%s\n' "$out" | sed -n '1p')
case "$inner" in
    */sub2) ;;
    *) fail "subshell inner pwd [$inner]" ;;
esac
[ "$outer" = "$before" ] || fail "outer pwd changed [$outer] [$before]"

out=$($run "$bin" -c "cat <<EOF
hello
EOF" | trim)
[ "$out" = "hello" ] || fail "heredoc got [$out]"

out=$($run "$bin" -c "echo \$((2+3*4))" | trim)
[ "$out" = "14" ] || fail "arith got [$out]"

out=$($run "$bin" -c "v=abc; echo \${#v}" | trim)
[ "$out" = "3" ] || fail "length got [$out]"

out=$($run "$bin" -c "v=abc; echo \${v:-none}" | trim)
[ "$out" = "abc" ] || fail "default got [$out]"

out=$($run "$bin" -c "set -- a b c; shift; echo \$1" | trim)
[ "$out" = "b" ] || fail "shift got [$out]"

out=$($run "$bin" -c "for x in a b c; do echo \$x; break; done" | trim)
[ "$out" = "a" ] || fail "break got [$out]"

out=$($run "$bin" -c "f() { return 4; }; f; echo \$?" | trim)
[ "$out" = "4" ] || fail "return got [$out]"

$run "$bin" -c "sleep 0 & wait" >/dev/null || $run "$bin" -c "echo slept & wait" >/dev/null

out=$(printf 'echo hi\nexit\n' | $run "$bin" sh | trim)
case "$out" in
    *hi*) ;;
    *) fail "stdin sh got [$out]" ;;
esac

out=$($run "$bin" -c "eval 'echo hi'" | trim)
[ "$out" = "hi" ] || fail "eval got [$out]"

set +e
$run "$bin" -c "readonly x=1; x=2" >/dev/null 2>&1
st=$?
set -e
[ "$st" -ne 0 ] || fail "readonly assignment status $st"
out=$($run "$bin" -c "readonly x=1; x=2; echo \$x" | trim)
[ "$out" = "1" ] || fail "readonly value got [$out]"

echo "shell ok"
