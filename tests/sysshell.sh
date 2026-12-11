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
    echo "sysshell: $1" >&2
    exit 1
}

case "$bin" in
    *.exe|*.EXE) shname="$root/sh.exe" ;;
    *) shname="$root/sh" ;;
esac
ln -s "$bin" "$shname" || cp "$bin" "$shname"
out=$($run "$shname" -c "echo from-sh" | trim)
[ "$out" = "from-sh" ] || fail "sh argv0 [$out]"

$run "$bin" --install "$root/inst" || fail "install"
found_sh=0
found_init=0
for f in "$root/inst"/*; do
    b=${f##*/}
    case "$b" in
        sh|sh.exe|sh\?|sh.exe\?) found_sh=1 ;;
        init|init.exe|init\?|init.exe\?) found_init=1 ;;
    esac
done
[ "$found_sh" -eq 1 ] || fail "install sh link"
[ "$found_init" -eq 1 ] || fail "install init link"

mkdir -p pathdir
printf 'x\n' > pathdir/mytool
out=$($run "$bin" -c "PATH=$root/pathdir; which mytool" | trim)
case "$out" in
    *mytool*) ;;
    *) fail "which PATH [$out]" ;;
esac
if [ -z "$run" ]; then
    out=$(PATH="$root/pathdir:$PATH" "$bin" which mytool | trim)
    case "$out" in
        *mytool*) ;;
        *) fail "direct which PATH [$out]" ;;
    esac
fi

set +e
err=$($run "$bin" mount /no-such-lazybox-dev /no-such-lazybox-mnt 2>&1)
mst=$?
set -e
[ "$mst" -ne 0 ] || fail "mount missing target succeeded"
echo "$err" | grep -q auto && fail "mount used auto [$err]"

printf 'hello grep\n' > g.txt
$run "$bin" grep -q hello g.txt || fail "grep -q"
mkdir -p tree
printf 'needle\n' > tree/a.txt
out=$($run "$bin" grep -r needle tree | trim)
echo "$out" | grep -q needle || fail "grep -r [$out]"

out=$($run "$bin" id | trim)
echo "$out" | grep -q uid= || fail "id [$out]"

printf 'abcd' > in.bin
$run "$bin" dd if=in.bin of=out.bin bs=2 count=2 || fail "dd"
got=$($run "$bin" cat out.bin | trim)
[ "$got" = "abcd" ] || fail "dd content [$got]"

printf 'link-target\n' > target.txt
$run "$bin" ln -s target.txt shown.txt || fail "symlink"
out=$($run "$bin" ls -l shown.txt | trim)
echo "$out" | grep -q -F -- '->' || fail "ls link target [$out]"

out=$($run "$bin" whoami | trim)
[ -n "$out" ] || fail "whoami empty"

out=$($run "$bin" readlink shown.txt | trim)
[ "$out" = "target.txt" ] || fail "readlink [$out]"

echo "sysshell ok"
