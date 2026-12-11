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
