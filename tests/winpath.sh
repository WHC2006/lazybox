#!/bin/sh
set -eu

bin=${1:-./lazybox.exe}
# Use ${LB_RUN-wine}: empty LB_RUN= means native (no wine), unset defaults to wine.
run=${LB_RUN-wine}
case "$bin" in
    /*) ;;
    *) bin=$(pwd)/$bin ;;
esac

fail() {
    echo "winpath: $1" >&2
    exit 1
}

# Pure logic coverage is in path_unit via path.sh. This script smokes Windows
# drive-root and cwd behavior under wine when a Windows binary is present.
if [ ! -f "$bin" ]; then
    echo "winpath skip: no $bin"
    exit 0
fi

root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
cd "$root"

out=$($run "$bin" -c 'pwd' | tr -d '\r')
[ -n "$out" ] || fail "pwd empty"

# Create and enter a subdirectory on the current virtual drive.
$run "$bin" -c 'mkdir wpsub && cd wpsub && pwd' >"$root/out" 2>"$root/err" || fail "mkdir cd"
got=$(tr -d '\r' <"$root/out")
echo "$got" | grep -q 'wpsub' || fail "pwd sub [$got]"

# Drive-root form should round-trip through normalize when cd'ing to cwd root.
drive=$(printf '%s' "$out" | cut -c1)
case "$drive" in
    [A-Za-z])
        out2=$($run "$bin" -c "cd ${drive}:/ && pwd" | tr -d '\r')
        echo "$out2" | grep -Eq "^${drive}:/?\$|^${drive}:/$" || {
            echo "$out2" | grep -Eq "^${drive}:" || fail "drive root pwd [$out2]"
        }
        # Root-abs without a drive letter must rebind to the current drive.
        # Use a path under the wine-mapped temp dir (Z: is often /), not Z:/wpsub2.
        base_abs=$(printf '%s' "$out" | cut -c3-)
        [ -n "$base_abs" ] || fail "no root-abs base from [$out]"
        out3=$($run "$bin" -c "cd wpsub; mkdir -p ${base_abs}/wpsub2; cd ${base_abs}/wpsub2; pwd" | tr -d '\r' | tail -n 1)
        echo "$out3" | grep -Eq "^${drive}:${base_abs}/wpsub2$" || fail "root-abs bind [$out3]"

        # Drive-relative D:wpsub2 resolves against that drive's cwd.
        out4=$($run "$bin" -c "cd ${drive}:${base_abs}; cd ${drive}:wpsub2; pwd" | tr -d '\r' | tail -n 1)
        echo "$out4" | grep -Eq "^${drive}:${base_abs}/wpsub2$" || fail "drive-rel [$out4]"
        ;;
esac

# Subshell / pipeline / background must not leak per-drive cwd into the parent.
case "$drive" in
    [A-Za-z])
        base_abs=$(printf '%s' "$out" | cut -c3-)
        out6=$($run "$bin" -c "cd ${drive}:${base_abs}/wpsub; ( cd ${drive}:${base_abs}/wpsub2; pwd >/dev/null ); cd ${drive}:.; pwd" | tr -d '\r' | tail -n 1)
        echo "$out6" | grep -Eq "^${drive}:${base_abs}/wpsub$" || fail "subshell drive-cwd [$out6]"

        out7=$($run "$bin" -c "cd ${drive}:${base_abs}/wpsub; cd ${drive}:${base_abs}/wpsub2 | true; pwd" | tr -d '\r' | tail -n 1)
        echo "$out7" | grep -Eq "^${drive}:${base_abs}/wpsub$" || fail "pipeline drive-cwd [$out7]"

        out8=$($run "$bin" -c "cd ${drive}:${base_abs}/wpsub; cd ${drive}:${base_abs}/wpsub2 & wait; pwd" | tr -d '\r' | tail -n 1)
        echo "$out8" | grep -Eq "^${drive}:${base_abs}/wpsub$" || fail "background drive-cwd [$out8]"
        ;;
esac

# Optional second-drive smoke: skip when no other writable drive is visible.
other=
for d in C D E F; do
    [ "$d" = "$drive" ] || [ "$d" = "$(printf '%s' "$drive" | tr 'a-z' 'A-Z')" ] && continue
    if $run "$bin" -c "cd ${d}:/ 2>/dev/null && pwd" >/dev/null 2>&1; then
        other=$d
        break
    fi
done
if [ -n "$other" ]; then
    out5=$($run "$bin" -c "cd ${other}:/ && pwd" | tr -d '\r')
    echo "$out5" | grep -Eq "^${other}:" || fail "cross-drive cd [$out5]"
fi

echo "winpath ok"
