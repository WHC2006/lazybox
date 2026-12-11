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
    echo "disk: $1" >&2
    exit 1
}

$run "$bin" lsblk >/dev/null || fail "lsblk"

$run "$bin" mke2fs -L bootvol ext.img 256 || fail "mke2fs"
$run "$bin" blkid ext.img | trim | grep -q ext || fail "mke2fs blkid"
$run "$bin" fsck ext.img || fail "fsck ext"
out=$($run "$bin" tune2fs -l ext.img | trim)
echo "$out" | grep -q bootvol || fail "tune2fs -l [$out]"
$run "$bin" tune2fs -L renamed ext.img || fail "tune2fs -L"
out=$($run "$bin" findfs LABEL=renamed | trim)
[ "$out" = "ext.img" ] || fail "findfs [$out]"
$run "$bin" mkfs.ext2 -L aliasvol ext2.img 256 || fail "mkfs.ext2"
$run "$bin" fsck ext2.img || fail "fsck ext2"

$run "$bin" mkfs.vfat -n DOSVOL fat.img || fail "mkfs.vfat"
$run "$bin" blkid fat.img | trim | grep -q vfat || fail "mkfs.vfat blkid"
$run "$bin" fsck fat.img || fail "fsck fat"
$run "$bin" mkdosfs dos.img || fail "mkdosfs"
$run "$bin" fsck dos.img || fail "fsck dos"

$run "$bin" mkfs.minix minix.img || fail "mkfs.minix"
$run "$bin" fsck.minix minix.img || fail "fsck.minix"
$run "$bin" touch empty.img
if $run "$bin" fsck.minix empty.img >/dev/null 2>&1; then
    fail "fsck.minix empty"
fi
if $run "$bin" fsck empty.img >/dev/null 2>&1; then
    fail "fsck unknown"
fi

$run "$bin" mkswap -L swapvol swap.img || fail "mkswap"
$run "$bin" fsck swap.img || fail "fsck swap"
if $run "$bin" swapoff >/dev/null 2>&1; then
    fail "swapoff missing operand"
fi

$run "$bin" fdisk -l ext.img >/dev/null || fail "fdisk"

size=$($run "$bin" blockdev --getsize64 ext.img | trim)
[ -n "$size" ] || fail "blockdev size"
[ "$size" -gt 0 ] || fail "blockdev zero [$size]"

if $run "$bin" mountpoint . >/dev/null 2>&1; then
    fail "mountpoint ."
fi
if [ -z "$run" ]; then
    $run "$bin" mountpoint / >/dev/null || fail "mountpoint /"
fi

$run "$bin" touch attrs
$run "$bin" chattr +i attrs || fail "chattr +i"
out=$($run "$bin" lsattr attrs | trim)
echo "$out" | grep -q i || fail "lsattr [$out]"
$run "$bin" chattr -i attrs || fail "chattr -i"
out=$($run "$bin" lsattr attrs | trim)
echo "$out" | grep -q '^--' || fail "lsattr cleared [$out]"

$run "$bin" fstrim . || fail "fstrim"
$run "$bin" blkdiscard attrs || fail "blkdiscard"
$run "$bin" freeramdisk attrs || fail "freeramdisk"
if $run "$bin" freeramdisk missing.img >/dev/null 2>&1; then
    fail "freeramdisk missing"
fi
if $run "$bin" eject missing-device >/dev/null 2>&1; then
    fail "eject missing"
fi

if [ -n "$run" ]; then
    $run "$bin" lsblk >/dev/null || fail "wine lsblk"
    $run "$bin" blockdev --getsize64 ext.img >/dev/null || fail "wine blockdev"
    if $run "$bin" mountpoint . >/dev/null 2>&1; then
        fail "wine mountpoint"
    fi
fi

echo "disk ok"
