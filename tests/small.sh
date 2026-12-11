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
    echo "small: $1" >&2
    exit 1
}

here=$(pwd)
out=$($run "$bin" pwd | trim)
case "$out" in
    "$here"|"$here"/*) ;;
    *)
        # wine may print a different spelling of the same directory
        [ -n "$out" ] || fail "pwd empty"
        ;;
esac

out=$($run "$bin" -c 'export SMALLVAR=hello; printenv SMALLVAR' | trim)
[ "$out" = "hello" ] || fail "printenv [$out]"

$run "$bin" test 1 -eq 1 || fail "test true"
set +e
$run "$bin" test 1 -eq 2
st=$?
set -e
[ "$st" -ne 0 ] || fail "test false status $st"

printf 'copy-me\n' > src.txt
$run "$bin" install src.txt dst.txt || fail "install"
got=$($run "$bin" cat dst.txt | trim)
[ "$got" = "copy-me" ] || fail "install content [$got]"

printf 'a\nb\nc\n' > lines.txt
out=$($run "$bin" tac lines.txt | trim)
[ "$out" = "$(printf 'c\nb\na')" ] || fail "tac [$out]"

out=$($run "$bin" nl lines.txt | trim)
echo "$out" | grep -q 'a' || fail "nl [$out]"
echo "$out" | grep -q '1' || fail "nl number [$out]"

out=$($run "$bin" rev lines.txt | trim)
[ "$out" = "$(printf 'a\nb\nc')" ] || fail "rev [$out]"

printf 'abcdefghij\n' > fold.txt
out=$($run "$bin" fold -w 4 fold.txt | trim)
[ "$out" = "$(printf 'abcd\nefgh\nij')" ] || fail "fold [$out]"

printf 'same\n' > one.txt
printf 'same\n' > two.txt
$run "$bin" cmp one.txt two.txt || fail "cmp same"
printf 'diff\n' > two.txt
set +e
$run "$bin" cmp -s one.txt two.txt
st=$?
set -e
[ "$st" -ne 0 ] || fail "cmp diff status $st"

printf 'hello' > plain.txt
enc=$($run "$bin" base64 plain.txt | trim)
[ -n "$enc" ] || fail "base64 empty"
printf '%s\n' "$enc" > enc.txt
got=$($run "$bin" base64 -d enc.txt | trim)
[ "$got" = "hello" ] || fail "base64 roundtrip [$got]"

printf 'abc' > abc.txt
out=$($run "$bin" sha1sum abc.txt | trim)
echo "$out" | grep -q a9993e364706816aba3e25717850c26c9cd0d89d || fail "sha1sum [$out]"
out=$($run "$bin" sha512sum abc.txt | trim)
echo "$out" | grep -q ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f || fail "sha512sum [$out]"

printf 'a\r\nb\r\n' > crlf.txt
$run "$bin" dos2unix crlf.txt || fail "dos2unix"
got=$($run "$bin" cat crlf.txt | trim)
[ "$got" = "$(printf 'a\nb')" ] || fail "dos2unix content [$got]"

printf '1\n2\n3\n' > splitin.txt
$run "$bin" split -l 2 splitin.txt part || fail "split"
[ -f partaa ] || fail "split missing partaa"
got=$($run "$bin" cat partaa | trim)
[ "$got" = "$(printf '1\n2')" ] || fail "split content [$got]"

if [ -n "$run" ]; then
    $run "$bin" pwd >/dev/null || fail "wine pwd"
    $run "$bin" base64 plain.txt >/dev/null || fail "wine base64"
    $run "$bin" cmp one.txt one.txt || fail "wine cmp"
    set +e
    $run "$bin" mkfifo pipe.fifo >/dev/null 2>&1
    st=$?
    set -e
    [ "$st" -ne 0 ] || fail "wine mkfifo status $st"
fi

echo "small ok"
