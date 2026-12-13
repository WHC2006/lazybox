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
    echo "pack: $1" >&2
    exit 1
}

mkdir -p tdir/sub
printf 'leaf\n' > tdir/sub/leaf.txt
out=$($run "$bin" tree tdir | trim)
echo "$out" | grep -q leaf.txt || fail "tree [$out]"

printf 'one\ntwo\nthree\n' > patchme.txt
cat > change.diff <<'EOF'
--- patchme.txt
+++ patchme.txt
@@ -1,3 +1,3 @@
 one
-two
+TWO
 three
EOF
$run "$bin" patch -i change.diff patchme.txt || fail "patch"
got=$($run "$bin" cat patchme.txt | trim)
[ "$got" = "$(printf 'one\nTWO\nthree')" ] || fail "patch content [$got]"

python3 - <<'PY'
import zipfile
with zipfile.ZipFile("pack.zip", "w", compression=zipfile.ZIP_STORED) as z:
    z.writestr("hello.txt", "payload\n")
PY
out=$($run "$bin" unzip -l pack.zip | trim)
echo "$out" | grep -q hello.txt || fail "unzip -l [$out]"
$run "$bin" unzip pack.zip || fail "unzip"
got=$($run "$bin" cat hello.txt | trim)
[ "$got" = "payload" ] || fail "unzip content [$got]"

mkdir -p unzip_d unzip_qo unzip_oqd
$run "$bin" unzip -d unzip_d -o pack.zip || fail "unzip -d"
got=$($run "$bin" cat unzip_d/hello.txt | trim)
[ "$got" = "payload" ] || fail "unzip -d content [$got]"
$run "$bin" unzip -q pack.zip -d unzip_qo || fail "unzip -q FILE -d DIR"
got=$($run "$bin" cat unzip_qo/hello.txt | trim)
[ "$got" = "payload" ] || fail "unzip -q -d content [$got]"
$run "$bin" unzip -oqd unzip_oqd pack.zip || fail "unzip -oqd"
got=$($run "$bin" cat unzip_oqd/hello.txt | trim)
[ "$got" = "payload" ] || fail "unzip -oqd content [$got]"
out=$($run "$bin" unzip -qt pack.zip | trim)
echo "$out" | grep -q 'No errors detected in compressed data' || fail "unzip -qt [$out]"

mkdir -p tarball/bin
printf 'tarball-payload\n' > tarball/bin/app
$run "$bin" tar -czf bundle.tar.gz tarball || fail "tar czf"
out=$($run "$bin" tar --version | trim)
echo "$out" | grep -q 'lazybox' || fail "tar --version [$out]"
echo "$out" | grep -Eqi 'bsdtar|busybox' && fail "tar --version probe text [$out]"
echo "$out" | grep -Eq '1\.3[1-9]|1\.[4-9]' && fail "tar --version gnu-new [$out]"
rm -rf tarball
$run "$bin" tar --no-same-owner -xzf bundle.tar.gz || fail "tar --no-same-owner -xzf"
got=$($run "$bin" cat tarball/bin/app | trim)
[ "$got" = "tarball-payload" ] || fail "tar nso content [$got]"

out=$(printf 'Linux\n' | $run "$bin" tr '[:upper:]' '[:lower:]' | trim)
[ "$out" = "linux" ] || fail "tr class upper/lower [$out]"
out=$(printf 'a b\tc\n' | $run "$bin" tr -d '[:space:]' | trim)
[ "$out" = "abc" ] || fail "tr -d space [$out]"
out=$(printf 'AbC\n' | $run "$bin" tr A-Z a-z | trim)
[ "$out" = "abc" ] || fail "tr A-Z a-z [$out]"

printf 'bzip-data\n' > bz.txt
$run "$bin" bzip2 -c bz.txt > bz.out || fail "bzip2"
got=$($run "$bin" bunzip2 -c bz.out | trim)
[ "$got" = "bzip-data" ] || fail "bunzip2 [$got]"

printf 'xz-data\n' > xz.txt
$run "$bin" xz -c xz.txt > xz.out || fail "xz"
got=$($run "$bin" unxz -c xz.out | trim)
[ "$got" = "xz-data" ] || fail "unxz [$got]"

printf 'lzop-data\n' > lz.txt
$run "$bin" lzop lz.txt || fail "lzop"
got=$($run "$bin" unlzop -c lz.txt.lzo | trim)
[ "$got" = "lzop-data" ] || fail "unlzop [$got]"

printf 'archive-me\n' > member.txt
$run "$bin" ar r pack.a member.txt || fail "ar r"
out=$($run "$bin" ar -t pack.a | trim)
echo "$out" | grep -q member.txt || fail "ar -t [$out]"
rm -f member.txt
$run "$bin" ar -x pack.a || fail "ar -x"
got=$($run "$bin" cat member.txt | trim)
[ "$got" = "archive-me" ] || fail "ar content [$got]"

$run "$bin" fallocate -l 32 sized.bin || fail "fallocate"
sz=$(wc -c < sized.bin | trim | tr -d ' ')
[ "$sz" = "32" ] || fail "fallocate size [$sz]"

printf 'secret\n' > gone.txt
$run "$bin" shred -u gone.txt || fail "shred"
[ ! -e gone.txt ] || fail "shred left file"

if [ -n "$run" ]; then
    $run "$bin" tree tdir >/dev/null || fail "wine tree"
    $run "$bin" ar -t pack.a >/dev/null || fail "wine ar"
    $run "$bin" fallocate -l 8 wine.bin || fail "wine fallocate"
fi

echo "pack ok"
