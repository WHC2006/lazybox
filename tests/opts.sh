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
    echo "opts: $1" >&2
    exit 1
}

printf 'hello\n' > visible
printf 'secret\n' > .hidden
out=$($run "$bin" ls -A | trim)
echo "$out" | grep -q .hidden || fail "ls -A [$out]"
echo "$out" | grep -q visible || fail "ls -A visible [$out]"

out=$($run "$bin" ls -h visible | trim)
echo "$out" | grep -Eq '[0-9]' || fail "ls -h [$out]"

printf 'a\n' > afile
printf 'b\n' > bfile
out=$($run "$bin" ls -r | trim)
first=$(printf '%s\n' "$out" | sed -n '1p')
last=$(printf '%s\n' "$out" | sed -n '$p')
[ "$first" != "$last" ] || fail "ls -r [$out]"

printf 'tar body\n' > payload
$run "$bin" tar -cf pack.tar payload || fail "tar create"
out=$($run "$bin" tar -xOf pack.tar | trim)
echo "$out" | grep -q 'tar body' || fail "tar -O [$out]"

out=$($run "$bin" awk -e 'BEGIN { print "awkok" }' | trim)
[ "$out" = "awkok" ] || fail "awk -e [$out]"

printf 'xxhello yy\nhello\n' > words
out=$(printf 'xxhello yy\n' | $run "$bin" grep -o hello | trim)
[ "$out" = "hello" ] || fail "grep -o [$out]"
out=$(printf 'hello\nhello there\n' | $run "$bin" grep -x hello | trim)
[ "$out" = "hello" ] || fail "grep -x [$out]"
out=$(printf 'abc\n' | $run "$bin" egrep 'a.c' | trim)
[ "$out" = "abc" ] || fail "egrep [$out]"
out=$(printf 'a.c\n' | $run "$bin" fgrep 'a.c' | trim)
[ "$out" = "a.c" ] || fail "fgrep [$out]"

out=$(printf 'one two\n' | $run "$bin" sed -e 's/one/ONE/' | trim)
[ "$out" = "ONE two" ] || fail "sed -e [$out]"
printf 'keep me\n' > sedfile
$run "$bin" sed -i 's/keep/kept/' sedfile || fail "sed -i"
out=$($run "$bin" cat sedfile | trim)
[ "$out" = "kept me" ] || fail "sed -i content [$out]"

printf 'x\n' > Mixed.TXT
out=$($run "$bin" find . -iname 'mixed.txt' | trim)
echo "$out" | grep -q 'Mixed.TXT' || fail "find -iname [$out]"
$run "$bin" ln -s visible linkname || fail "ln"
out=$($run "$bin" find . -type l | trim)
echo "$out" | grep -q linkname || fail "find -type l [$out]"

out=$($run "$bin" ps -f | trim)
echo "$out" | grep -q COMMAND || fail "ps -f [$out]"

out=$($run "$bin" ip a | trim)
[ -n "$out" ] || fail "ip a empty"

out=$(printf 'alpha\n' | $run "$bin" cat -n | trim)
echo "$out" | grep -q alpha || fail "cat -n [$out]"
echo "$out" | grep -Eq '[0-9]' || fail "cat -n number [$out]"

out=$($run "$bin" echo -e 'a\nb' | trim)
echo "$out" | grep -q a || fail "echo -e a [$out]"
echo "$out" | grep -q b || fail "echo -e b [$out]"
lines=$(printf '%s\n' "$out" | wc -l | trim)
[ "$lines" -ge 2 ] || fail "echo -e lines [$out]"

out=$($run "$bin" df -h | trim)
echo "$out" | grep -Eq '[0-9]' || fail "df -h [$out]"
out=$($run "$bin" du -h . | trim)
echo "$out" | grep -Eq '[0-9]' || fail "du -h [$out]"

out=$($run "$bin" id -u | trim)
echo "$out" | grep -Eq '^[0-9]+$' || fail "id -u [$out]"

out=$(printf 'one two\n' | $run "$bin" xargs -n 1 echo | trim)
echo "$out" | grep -q one || fail "xargs one [$out]"
echo "$out" | grep -q two || fail "xargs two [$out]"

out=$($run "$bin" basename path/file.txt .txt | trim)
[ "$out" = "file" ] || fail "basename [$out]"

if [ -n "$run" ]; then
    out=$($run "$bin" ls -A | trim)
    echo "$out" | grep -q .hidden || fail "wine ls -A [$out]"
    out=$(printf 'xxhello\n' | $run "$bin" grep -o hello | trim)
    [ "$out" = "hello" ] || fail "wine grep -o [$out]"
    out=$(printf 'abc\n' | $run "$bin" egrep 'a.c' | trim)
    [ "$out" = "abc" ] || fail "wine egrep [$out]"
    out=$(printf 'alpha\n' | $run "$bin" cat -n | trim)
    echo "$out" | grep -q alpha || fail "wine cat -n [$out]"
    out=$($run "$bin" id -u | trim)
    echo "$out" | grep -Eq '^[0-9]+$' || fail "wine id -u [$out]"
fi

echo "opts ok"
