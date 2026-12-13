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

# Phase 3: getent / tar / find / sed / awk / pipefail / iptables
mkdir -p etc
printf 'root:x:0:0:root:/root:/bin/sh\n' > etc/passwd
printf 'root:x:0:\n' > etc/group
printf '127.0.0.1 localhost\n' > etc/hosts
out=$($run "$bin" getent passwd root | trim)
echo "$out" | grep -q '^root:' || fail "getent passwd [$out]"
out=$($run "$bin" getent hosts localhost | trim)
echo "$out" | grep -q localhost || fail "getent hosts [$out]"

mkdir -p tree/keep tree/skip
printf 'keep\n' > tree/keep/a.txt
printf 'skip\n' > tree/skip/b.txt
$run "$bin" tar -cf tree.tar --exclude='skip' tree || fail "tar exclude create"
out=$($run "$bin" tar -tf tree.tar | trim)
echo "$out" | grep -q 'tree/keep' || fail "tar exclude keep [$out]"
echo "$out" | grep -q 'skip' && fail "tar exclude leaked [$out]" || true
printf 'tree/keep/a.txt\n' > namelist
$run "$bin" tar -cf listed.tar -T namelist || fail "tar -T create"
out=$($run "$bin" tar -tf listed.tar | trim)
echo "$out" | grep -q 'tree/keep/a.txt' || fail "tar -T list [$out]"
mkdir -p stripin/dir
printf 'x\n' > stripin/dir/file.txt
$run "$bin" tar -cf strip.tar -C stripin dir || fail "tar strip create"
mkdir stripout
$run "$bin" tar -xf strip.tar -C stripout --strip-components=1 || fail "tar strip extract"
[ -f stripout/file.txt ] || fail "tar strip missing"

out=$($run "$bin" find . -user "$(id -u)" -name 'afile' | trim)
echo "$out" | grep -q afile || fail "find -user [$out]"
# overlayfs /tmp can give the cwd and new files different st_dev; -xdev then
# correctly skips them. Only assert when devices match.
dev_dir=$(stat -c %d . 2>/dev/null || stat -f %d . 2>/dev/null || echo)
dev_file=$(stat -c %d visible 2>/dev/null || stat -f %d visible 2>/dev/null || echo)
if [ -n "$dev_dir" ] && [ "$dev_dir" = "$dev_file" ]; then
    out=$($run "$bin" find . -xdev -name 'visible' | trim)
    echo "$out" | grep -q visible || fail "find -xdev [$out]"
else
    echo "opts: skip find -xdev (st_dev mismatch; likely overlayfs)"
fi

out=$(printf 'a\nb\nc\n' | $run "$bin" sed -n 'N;P;D' | trim)
echo "$out" | grep -q a || fail "sed NPD a [$out]"
echo "$out" | grep -q b || fail "sed NPD b [$out]"

out=$($run "$bin" awk 'BEGIN { print ENVIRON["PATH"] }' | trim)
[ -n "$out" ] || fail "awk ENVIRON empty"

out=$($run "$bin" sh -c 'set -o pipefail; false | true; echo $?' | trim)
[ "$out" != "0" ] || fail "pipefail should fail [$out]"
out=$($run "$bin" sh -c 'set +o pipefail; false | true; echo $?' | trim)
[ "$out" = "0" ] || fail "pipefail off [$out]"

$run "$bin" iptables -F || fail "iptables -F"
$run "$bin" iptables -A INPUT -j ACCEPT || fail "iptables -A"
out=$($run "$bin" iptables -L INPUT | trim)
echo "$out" | grep -q INPUT || fail "iptables -L [$out]"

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
