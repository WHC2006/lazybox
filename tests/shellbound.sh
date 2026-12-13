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
    echo "shellbound: $1" >&2
    exit 1
}

out=$($run "$bin" -c 'echo a\
b' | trim)
[ "$out" = "ab" ] || fail "line continuation [$out]"

out=$($run "$bin" -c 'set -- a b c d e f g h i j; echo $10 ${10}' | trim)
[ "$out" = "a0 j" ] || fail "positional digits [$out]"

out=$($run "$bin" -c 'x=hi; echo "\$x"' | trim)
[ "$out" = '$x' ] || fail "escaped dollar [$out]"

out=$($run "$bin" -c 'x=abcdef; echo ${x:1:3} ${x: -2} ${x/b/X} ${x//b/X}' | trim)
[ "$out" = "bcd ef aXcdef aXcdef" ] || fail "parameter edits [$out]"

out=$($run "$bin" -c 'x=a/b; echo ${x/\//-}' | trim)
[ "$out" = "a-b" ] || fail "escaped replacement [$out]"

out=$($run "$bin" -c 'echo $((1+2*3)) $((3>2)) $((2&&0)) $((1?4:5)) $((0x10)) $((010)) $((1<<3))' | trim)
[ "$out" = "7 1 0 4 16 8 8" ] || fail "arithmetic [$out]"

if $run "$bin" -c 'echo $((1/0)); echo after' >/dev/null 2>&1; then
    fail "division by zero continued"
fi

out=$($run "$bin" -c 'echo `echo \`echo hi\``' | trim)
[ "$out" = "hi" ] || fail "nested backticks [$out]"

touch aa.txt
out=$($run "$bin" -c 'echo [a]a.txt' | trim)
[ "$out" = "aa.txt" ] || fail "glob class [$out]"

out=$($run "$bin" -c 'echo err >&2' 2>&1 | trim)
[ "$out" = "err" ] || fail "dup stderr [$out]"

$run "$bin" -c '{ echo a; echo b; } > g'
out=$($run "$bin" -c 'cat g' | trim)
[ "$out" = "$(printf 'a\nb')" ] || fail "group redirect [$out]"

out=$(printf 'aa bb\n' | $run "$bin" -c '{ read a b; echo [$a][$b]; }' | trim)
[ "$out" = "[aa][bb]" ] || fail "group read [$out]"

out=$(printf 'a\nb\n' | $run "$bin" -c 'while read x; do echo [$x]; done' | trim)
[ "$out" = "$(printf '[a]\n[b]')" ] || fail "while read [$out]"

out=$($run "$bin" -c 'set -u; echo ${nope:-ok}' | trim)
[ "$out" = "ok" ] || fail "nounset default [$out]"

if $run "$bin" -c 'set -u; echo $unset_u_xyz; echo after' >/dev/null 2>&1; then
    fail "nounset unset continued"
fi

out=$($run "$bin" -c 'trap "echo bye" EXIT; echo hi' | trim)
[ "$out" = "$(printf 'hi\nbye')" ] || fail "exit trap [$out]"

if $run "$bin" -c 'echo ${x' >/dev/null 2>&1; then
    fail "unclosed expansion accepted"
fi

out=$($run "$bin" -c '[[ abc == a* ]]; echo $?' | trim)
[ "$out" = "0" ] || fail "double bracket [$out]"

out=$($run "$bin" -c '[[ a = a && b = b ]]; echo $?' | trim)
[ "$out" = "0" ] || fail "double bracket and [$out]"

out=$(printf '\tcat <<-EOF\n\thello\n\tEOF\n' | sed 's/^\t//' > /dev/null; true)
printf 'cat <<-EOF\n\thello\n\tEOF\n' > hd.sh
out=$($run "$bin" hd.sh | trim)
[ "$out" = "hello" ] || fail "heredoc strip [$out]"

out=$($run "$bin" -c 'set -- a b; x="$@"; echo "[$x]"' | trim)
[ "$out" = "[a b]" ] || fail "quoted at [$out]"

out=$($run "$bin" -c 'let x=2+3; echo $x' | trim)
[ "$out" = "5" ] || fail "let [$out]"

out=$($run "$bin" -c 'n=0; until [ $n -ge 2 ]; do n=$((n+1)); done; echo $n' | trim)
[ "$out" = "2" ] || fail "until test [$out]"

out=$($run "$bin" -c 'x=$(false); echo $?' | trim)
[ "$out" = "1" ] || fail "assignment subst status [$out]"

out=$($run "$bin" -c '(exit 256); echo $?' | trim)
[ "$out" = "0" ] || fail "exit modulo [$out]"

out=$($run "$bin" -c 'echo hi 3> fd3; echo ok' | trim)
[ "$out" = "$(printf 'hi\nok')" ] || fail "numbered fd [$out]"

out=$($run "$bin" -c 'echo {a,b}' | trim)
[ "$out" = "{a,b}" ] || fail "brace word [$out]"

if $run "$bin" -c '; echo a' >/dev/null 2>&1; then
    fail "leading semicolon accepted"
fi

if $run "$bin" -c 'true && ; echo $?' >/dev/null 2>&1; then
    fail "empty and accepted"
fi

# &> redirects stdout and stderr (syntax exercised inside lazybox -c)
$run "$bin" -c '{ echo out; echo err >&2; } &> and_out.txt; cat and_out.txt' >"$root/and_cap.txt" || fail "ampersand-gt"
got=$(tr -d '\r' <"$root/and_cap.txt")
echo "$got" | grep -q out || fail "&> missing stdout [$got]"
echo "$got" | grep -q err || fail "&> missing stderr [$got]"

# <<< here-string
out=$($run "$bin" -c "cat <<< 'hello'" | trim)
[ "$out" = "hello" ] || fail "here-string [$out]"
# double-quoted / bare here-string expand; single-quoted does not
out=$($run "$bin" -c 'x=world; cat <<< "hello $x"' | trim)
[ "$out" = "hello world" ] || fail "here-string expand dq [$out]"
out=$($run "$bin" -c 'x=world; cat <<< hello_$x' | trim)
[ "$out" = "hello_world" ] || fail "here-string expand bare [$out]"
out=$($run "$bin" -c "x=world; cat <<< 'hello \$x'" | trim)
[ "$out" = 'hello $x' ] || fail "here-string noexpand sq [$out]"

# $'...' ANSI-C quoting (\\ so the outer shell keeps \t / \x for lazybox)
out=$($run "$bin" -c "printf %s \$'x\\ty'" | trim)
[ "$out" = "$(printf 'x\ty')" ] || fail "ansi-c tab [$out]"
out=$($run "$bin" -c "printf %s \$'\\x41'" | trim)
[ "$out" = "A" ] || fail "ansi-c hex [$out]"

echo shellbound ok
