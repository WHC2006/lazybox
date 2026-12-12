#!/bin/sh
set -eu

image=${DOCKER_IMAGE:-lazybox:local}

fail() {
    echo "docker: $1" >&2
    exit 1
}

if ! command -v docker >/dev/null 2>&1; then
    echo "docker skip: docker not installed"
    exit 0
fi

if ! docker info >/dev/null 2>&1; then
    echo "docker skip: daemon not reachable"
    exit 0
fi

# Rebuild with a source id so init/rootfs edits invalidate the compile layer.
src_id=$(cksum src/applets/boot_ops.c src/applets/registry.c Dockerfile docker/rootfs/etc/init.d/rcS 2>/dev/null | cksum | awk '{print $1}')
docker build --build-arg PROFILE=full --build-arg LB_SRC_ID="$src_id" -t "$image" . || fail "build"
# Confirm PID1 is init (supervise mode).
cmd1=$(docker run --rm "$image" sh -c 'tr "\0" " " < /proc/1/cmdline; echo' | tr -d '\r\0')
echo "$cmd1" | grep -q '/bin/init' || fail "pid1 cmdline [$cmd1]"

out=$(docker run --rm "$image" sh -c "echo ok; ls /bin/sh; ls /bin/busybox; ls '/bin/['; ls /sbin/init; ls /sbin/switch_root; ls /sbin/umount; ls /sbin/ip; ls /sbin/hwclock; ls /sbin/sysctl; ls /sbin/depmod; ls /sbin/telinit; ls /sbin/runlevel" | tr -d '\r')
echo "$out" | grep -q '^ok$' || fail "echo [$out]"
echo "$out" | grep -q '/bin/sh' || fail "sh link [$out]"
echo "$out" | grep -q '/bin/busybox' || fail "busybox link [$out]"

# bash/ash/hush aliases for installer scripts that invoke bash.
for shn in bash ash hush; do
    docker run --rm --entrypoint /bin/sh "$image" -c "test -e /bin/$shn && command -v $shn" >/dev/null 2>&1 \
        || fail "$shn link"
done

# set -euo pipefail must not treat pipefail as $1 (hermit root cause).
setout=$(docker run --rm --entrypoint /bin/sh "$image" -c 'set -euo pipefail; echo $#:$1' | tr -d '\r')
[ "$setout" = "0:" ] || fail "set -euo pipefail [$setout]"

# Real CA bundle for hermit/mbedtls (empty file → "Problem with the SSL CA cert").
cac=$(docker run --rm --entrypoint /bin/sh "$image" -c 'wc -c < /etc/ssl/certs/ca-certificates.crt' | tr -d '\r')
[ "$cac" -gt 1000 ] || fail "CA bundle too small [$cac]"
echo "$out" | grep -q '/bin/\[' || fail "bin [ link [$out]"
echo "$out" | grep -q '/sbin/init' || fail "sbin init [$out]"
echo "$out" | grep -q '/sbin/switch_root' || fail "sbin switch_root [$out]"
echo "$out" | grep -q '/sbin/umount' || fail "sbin umount [$out]"
echo "$out" | grep -q '/sbin/ip' || fail "sbin ip [$out]"
echo "$out" | grep -q '/sbin/hwclock' || fail "sbin hwclock [$out]"
echo "$out" | grep -q '/sbin/sysctl' || fail "sbin sysctl [$out]"
echo "$out" | grep -q '/sbin/depmod' || fail "sbin depmod [$out]"
echo "$out" | grep -q '/sbin/telinit' || fail "sbin telinit [$out]"
echo "$out" | grep -q '/sbin/runlevel' || fail "sbin runlevel [$out]"

# /bin/[ must work as a real applet (not only shell builtin).
docker run --rm "$image" '/bin/[' -n ok ']' >/dev/null 2>&1 || fail "/bin/[ -n ok ]"
if docker run --rm "$image" '/bin/[' -z ok ']' >/dev/null 2>&1; then
    fail "/bin/[ -z ok ] should be false"
fi

# PID1 init must propagate command exit status (supervise mode).
docker run --rm "$image" true >/dev/null 2>&1 || fail "true exit"
if docker run --rm "$image" false >/dev/null 2>&1; then
    fail "false should be non-zero"
fi

mode=$(docker run --rm "$image" sh -c 'stat /tmp' | tr -d '\r')
echo "$mode" | grep -Eq 'Mode:[[:space:]]*1777' || fail "tmp mode [$mode]"

lsout=$(docker run --rm "$image" sh -c 'ls -ld /tmp' | tr -d '\r')
echo "$lsout" | grep -q 't' || fail "ls sticky [$lsout]"

n=$(docker run --rm "$image" sh -c 'ls /bin | wc -l' | tr -d '\r')
[ "$n" -gt 100 ] || fail "too few applets [$n]"

# Inside the container, reboot/halt signal PID1 so the container stops (BusyBox-style).
cid=$(docker run -d "$image" sleep 120)
docker exec "$cid" reboot >/dev/null 2>&1 || true
i=0
while [ "$i" -lt 40 ]; do
    running=$(docker inspect -f '{{.State.Running}}' "$cid" 2>/dev/null || echo false)
    [ "$running" = "false" ] && break
    i=$((i + 1))
    sleep 0.25
done
running=$(docker inspect -f '{{.State.Running}}' "$cid" 2>/dev/null || echo false)
docker rm -f "$cid" >/dev/null 2>&1 || true
[ "$running" = "false" ] || fail "reboot did not stop container"

cid=$(docker run -d "$image" sleep 120)
docker exec "$cid" halt >/dev/null 2>&1 || true
i=0
while [ "$i" -lt 40 ]; do
    running=$(docker inspect -f '{{.State.Running}}' "$cid" 2>/dev/null || echo false)
    [ "$running" = "false" ] && break
    i=$((i + 1))
    sleep 0.25
done
running=$(docker inspect -f '{{.State.Running}}' "$cid" 2>/dev/null || echo false)
docker rm -f "$cid" >/dev/null 2>&1 || true
[ "$running" = "false" ] || fail "halt did not stop container"

# Privileged: umount -a removes a tmpfs we mounted; switch_root still works.
if ! docker run --privileged --rm --entrypoint /bin/true "$image" >/dev/null 2>&1; then
    echo "docker skip: privileged unavailable"
else
    umout=$(docker run --privileged --rm --entrypoint /bin/sh "$image" -c '
set -e
mkdir -p /tmp/umt
mount -t tmpfs tmpfs /tmp/umt
echo hi > /tmp/umt/f
mount | grep -q " /tmp/umt "
# -a best-effort: other mounts may fail; tmpfs we added must be gone.
umount -a -r || true
if mount | grep -q " /tmp/umt "; then exit 2; fi
echo umount_ok
' 2>&1) || fail "umount -a [$umout]"
    echo "$umout" | tr -d '\r' | grep -q umount_ok || fail "umount -a marker [$umout]"

    srout=$(docker run --privileged --rm --entrypoint /bin/sh "$image" -c '
set -e
mkdir -p /r
mount -t tmpfs tmpfs /r
mkdir -p /r/bin /r/new
mount -t tmpfs tmpfs /r/new
mkdir -p /r/new/bin
cp /bin/lazybox /r/init
cp /bin/lazybox /r/bin/lazybox
cp /bin/lazybox /r/new/bin/lazybox
ln -s -f lazybox /r/bin/switch_root
ln -s -f lazybox /r/bin/sh
ln -s -f lazybox /r/new/bin/sh
chmod 755 /r/init /r/bin/lazybox /r/new/bin/lazybox
echo SWITCHED > /r/new/marker
# Bare applet names stay in-process (PID1); path form would spawn a child.
exec chroot /r switch_root /new /bin/sh -c "cat /marker"
' 2>&1) || fail "switch_root run [$srout]"
    echo "$srout" | tr -d '\r' | grep -q SWITCHED || fail "switch_root marker [$srout]"

    # Inittab mode: SIGUSR1 runs shutdown (umount -a -r) then exits the container.
    icid=$(docker run --privileged -d --entrypoint /bin/init "$image")
    # Give sysinit/askfirst a moment to enter the wait loop.
    sleep 0.5
    docker kill -s USR1 "$icid" >/dev/null 2>&1 || true
    i=0
    while [ "$i" -lt 40 ]; do
        running=$(docker inspect -f '{{.State.Running}}' "$icid" 2>/dev/null || echo false)
        [ "$running" = "false" ] && break
        i=$((i + 1))
        sleep 0.25
    done
    running=$(docker inspect -f '{{.State.Running}}' "$icid" 2>/dev/null || echo false)
    docker rm -f "$icid" >/dev/null 2>&1 || true
    [ "$running" = "false" ] || fail "inittab SIGUSR1 did not stop container"

    # telinit + runlevel via SIGWINCH /var/run/runlevel.req
    tdir=$(mktemp -d)
    printf '%s\n' \
        '::sysinit:/etc/init.d/rcS' \
        ':2:initdefault:' \
        '::respawn:/bin/sleep 3600' \
        '::shutdown:/bin/umount -a -r' \
        '::ctrlaltdel:/bin/reboot' \
        '::restart:/sbin/init' > "$tdir/inittab"
    tcid=$(docker run --privileged -d --entrypoint /bin/init \
        -v "$tdir/inittab:/etc/inittab:ro" "$image")
    sleep 0.5
    docker exec "$tcid" telinit 3 >/dev/null 2>&1 || fail "telinit 3"
    sleep 0.5
    rl=$(docker exec "$tcid" runlevel 2>/dev/null | tr -d '\r' || true)
    echo "$rl" | grep -q '3' || fail "runlevel after telinit [$rl]"
    docker kill -s HUP "$tcid" >/dev/null 2>&1 || true
    sleep 0.3
    running=$(docker inspect -f '{{.State.Running}}' "$tcid" 2>/dev/null || echo false)
    [ "$running" = "true" ] || fail "SIGHUP killed init"
    docker rm -f "$tcid" >/dev/null 2>&1 || true
    rm -rf "$tdir"
fi

echo "docker ok"
