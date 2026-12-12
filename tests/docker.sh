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
src_id=$(cksum src/applets/boot_ops.c Dockerfile docker/rootfs/etc/init.d/rcS 2>/dev/null | cksum | awk '{print $1}')
docker build --build-arg PROFILE=full --build-arg LB_SRC_ID="$src_id" -t "$image" . || fail "build"
# Confirm PID1 is init (supervise mode).
cmd1=$(docker run --rm "$image" sh -c 'tr "\0" " " < /proc/1/cmdline; echo' | tr -d '\r\0')
echo "$cmd1" | grep -q '/bin/init' || fail "pid1 cmdline [$cmd1]"

out=$(docker run --rm "$image" sh -c 'echo ok; ls /bin/sh; ls /bin/busybox; ls /sbin/init' | tr -d '\r')
echo "$out" | grep -q '^ok$' || fail "echo [$out]"
echo "$out" | grep -q '/bin/sh' || fail "sh link [$out]"
echo "$out" | grep -q '/bin/busybox' || fail "busybox link [$out]"
echo "$out" | grep -q '/sbin/init' || fail "sbin init [$out]"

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

# Privileged initramfs-style switch_root: PID1, tmpfs root, newroot mountpoint, exec.
if ! docker run --privileged --rm --entrypoint /bin/true "$image" >/dev/null 2>&1; then
    echo "docker skip: privileged unavailable"
else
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
fi

echo "docker ok"
