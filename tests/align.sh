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
    echo "align: $1" >&2
    exit 1
}

printf 'abc' > crc.txt
out=$($run "$bin" crc32 crc.txt | trim)
echo "$out" | grep -Eq '^[0-9a-fA-F]+ 3 ' || fail "crc32 [$out]"

printf 'abc' > sum.txt
out=$($run "$bin" sha384sum sum.txt | trim)
echo "$out" | grep -Eq '^[0-9a-f]{96}[[:space:]]' || fail "sha384sum [$out]"
out=$($run "$bin" sha3sum sum.txt | trim)
echo "$out" | grep -Eq '^[0-9a-f]{64}[[:space:]]' || fail "sha3sum [$out]"

printf 'Hi' > hex.bin
out=$($run "$bin" xxd -p hex.bin | trim)
echo "$out" | grep -qi '4869' || fail "xxd [$out]"

printf 'abc' | $run "$bin" iconv -f UTF-8 -t UTF-8 > iconv.out
[ "$(trim < iconv.out)" = "abc" ] || fail "iconv"

printf '1 a\n2 b\n' > j1
printf '1 x\n2 y\n' > j2
out=$($run "$bin" join j1 j2 | trim)
echo "$out" | grep -q '1 a x' || fail "join [$out]"

printf 'line\n' | $run "$bin" ts | trim | grep -q line || fail "ts"
out=$($run "$bin" ttysize | trim)
echo "$out" | grep -Eq '[0-9]+[[:space:]]+[0-9]+' || fail "ttysize [$out]"
out=$($run "$bin" uuidgen | trim)
echo "$out" | grep -Eq '^[0-9a-fA-F-]{36}$' || fail "uuidgen [$out]"

printf 'hello standard compression payload\n' > plain.txt
$run "$bin" bzip2 -c plain.txt > plain.bz2
$run "$bin" bunzip2 -c plain.bz2 | trim | grep -q 'standard compression' || fail "bzip2 roundtrip"
if command -v bzip2 >/dev/null 2>&1; then
    bzip2 -dc plain.bz2 | trim | grep -q 'standard compression' || fail "system bzip2 decode"
    bzip2 -c plain.txt > sys.bz2
    $run "$bin" bunzip2 -c sys.bz2 | trim | grep -q 'standard compression' || fail "system bzip2 encode"
fi

$run "$bin" xz -c plain.txt > plain.xz
$run "$bin" unxz -c plain.xz | trim | grep -q 'standard compression' || fail "xz roundtrip"
if command -v xz >/dev/null 2>&1; then
    xz -dc plain.xz | trim | grep -q 'standard compression' || fail "system xz decode"
    xz -c plain.txt > sys.xz
    $run "$bin" unxz -c sys.xz | trim | grep -q 'standard compression' || fail "system xz encode"
fi

$run "$bin" lzma -c plain.txt > plain.lzma
$run "$bin" unlzma -c plain.lzma | trim | grep -q 'standard compression' || fail "lzma roundtrip"

$run "$bin" lzop -c plain.txt > plain.lzo 2>/dev/null || $run "$bin" lzop plain.txt
if [ -f plain.lzo ]; then
    $run "$bin" unlzop -c plain.lzo | trim | grep -q 'standard compression' || fail "lzop roundtrip"
fi

$run "$bin" gzip -9 -c plain.txt > plain9.gz
$run "$bin" gzip -1 -c plain.txt > plain1.gz
$run "$bin" gzip -t plain9.gz || fail "gzip -t"
out=$($run "$bin" gzip -l plain9.gz | trim)
echo "$out" | grep -Eq '[0-9]' || fail "gzip -l [$out]"
$run "$bin" gunzip -c plain9.gz | trim | grep -q 'standard compression' || fail "gzip -9"

printf 'a\nb\nc\nd\n' | $run "$bin" sed '2,3d' | trim | grep -qx 'a' || fail "sed range"
printf 'abc\n' | $run "$bin" sed 'y/abc/xyz/' | trim | grep -qx xyz || fail "sed y"
printf 'aaa\n' | $run "$bin" sed 's/a/b/g' | trim | grep -qx bbb || fail "sed g"
printf 'aaa\n' | $run "$bin" sed 's/a/b/2' | trim | grep -qx aba || fail "sed nth"

mkdir -p findme
printf 'x\n' > findme/keep.txt
printf 'y\n' > findme/skip.log
out=$($run "$bin" find findme -name '*.txt' | trim)
echo "$out" | grep -q keep.txt || fail "find name [$out]"
out=$($run "$bin" find findme -name '*.txt' -o -name '*.log' | trim)
echo "$out" | grep -q skip.log || fail "find or [$out]"

printf 'hello world longest\nshort\n' | $run "$bin" wc -L | trim | grep -Eq '^[[:space:]]*19' || fail "wc -L"

printf 'one\ntwo\n' > cat.txt
out=$($run "$bin" cat -n cat.txt | trim)
echo "$out" | grep -q '1' || fail "cat -n [$out]"

printf 'b\na\n' | $run "$bin" sort -f | trim | sed -n '1p' | grep -q a || fail "sort"
printf 'A\na\nb\n' | $run "$bin" uniq -i | trim | grep -c . | grep -q 2 || fail "uniq -i"

printf 'aa\nbb\n' > d1
printf 'AA\nbb\n' > d2
$run "$bin" diff -i d1 d2 >/dev/null || fail "diff -i"

out=$($run "$bin" date -I | trim)
echo "$out" | grep -Eq '^[0-9]{4}-[0-9]{2}-[0-9]{2}$' || fail "date -I [$out]"
out=$($run "$bin" date -R | trim)
echo "$out" | grep -q '+0000' || fail "date -R [$out]"

out=$($run "$bin" uname -o | trim)
[ -n "$out" ] || fail "uname -o"

out=$($run "$bin" id -gn | trim)
[ -n "$out" ] || fail "id -gn [$out]"

out=$($run "$bin" stat -c '%s' cat.txt | trim)
[ "$out" = "8" ] || fail "stat -c %s [$out]"

mkdir -p tsrc
printf 'tar-data\n' > tsrc/f
$run "$bin" tar -cf t.tar -C tsrc f
out=$($run "$bin" tar -tf t.tar | trim)
echo "$out" | grep -q f || fail "tar list [$out]"
$run "$bin" tar -cjf t.tbz -C tsrc f
out=$($run "$bin" tar -tjf t.tbz | trim)
echo "$out" | grep -q f || fail "tar -j [$out]"

out=$($run "$bin" awk 'BEGIN { a[1] = "ok"; print a[1] }' | trim)
[ "$out" = "ok" ] || fail "awk array [$out]"
out=$($run "$bin" awk 'BEGIN { print split("a:b:c", arr, ":"); print arr[2] }' | trim)
echo "$out" | grep -q b || fail "awk split [$out]"
out=$($run "$bin" awk 'function add(a, b) { return a + b } BEGIN { print add(2, 3) }' | trim)
[ "$out" = "5" ] || fail "awk function [$out]"
out=$(printf 'a b\n' | $run "$bin" awk '{ $1 = "z"; print }' | trim)
[ "$out" = "z b" ] || fail "awk field [$out]"
out=$($run "$bin" awk 'BEGIN { s = "foo"; sub(/foo/, "bar", s); print s }' | trim)
[ "$out" = "bar" ] || fail "awk sub [$out]"

out=$($run "$bin" ps -o pid,comm | trim)
echo "$out" | grep -q pid || fail "ps -o [$out]"

mkdir -p cols
printf 'x\n' > cols/alpha
out=$($run "$bin" ls -Q cols | trim)
echo "$out" | grep -q '"alpha"' || fail "ls -Q [$out]"

printf 'copy\n' > src.txt
$run "$bin" cp src.txt dst.txt
$run "$bin" cp -n src.txt dst.txt
[ "$(cat dst.txt)" = "copy" ] || fail "cp -n"

printf 'abc' > unit.in
$run "$bin" unit >/dev/null || fail "unit"

echo "align ok"
