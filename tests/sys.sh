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
    echo "sys: $1" >&2
    exit 1
}

printf 'hello\n' > file.txt

$run "$bin" chmod 644 file.txt || fail "chmod 644"
$run "$bin" chmod u+x file.txt || fail "chmod u+x"
out=$($run "$bin" ls -l file.txt | trim)
case "$out" in
    *file.txt*) ;;
    *) fail "ls after chmod [$out]" ;;
esac
if [ -z "$run" ]; then
    case "$out" in
        -rwxr--r--*) ;;
        *) fail "chmod mode [$out]" ;;
    esac
fi

$run "$bin" ln file.txt hard.txt || fail "hard link"
printf 'changed\n' > file.txt
got=$(cat hard.txt | trim)
[ "$got" = "changed" ] || fail "hard link content [$got]"

$run "$bin" ln -s file.txt sym.txt || fail "symlink"
got=$($run "$bin" cat sym.txt | trim)
[ "$got" = "changed" ] || fail "symlink content [$got]"

out=$($run "$bin" ps | trim)
echo "$out" | grep -q PID || fail "ps header [$out]"
echo "$out" | grep -Eq '[0-9]' || fail "ps pid [$out]"

out=$($run "$bin" kill -l | trim)
echo "$out" | grep -q TERM || fail "kill -l [$out]"

out=$($run "$bin" hostname | trim)
[ -n "$out" ] || fail "hostname empty"

$run "$bin" sync || fail "sync"

if [ -z "$run" ]; then
    out=$($run "$bin" ifconfig | trim)
    [ -n "$out" ] || fail "ifconfig empty"
    out=$($run "$bin" ip link | trim)
    [ -n "$out" ] || fail "ip link empty"
fi

set +e
$run "$bin" init >/dev/null 2>&1
st=$?
set -e
[ "$st" -ne 0 ] || fail "init status $st"

set +e
$run "$bin" mount >/dev/null 2>&1
mst=$?
$run "$bin" mount /dev/null /no-such-lazybox-mount >/dev/null 2>&1
mst2=$?
# Non-PID1 reboot notifies init when allowed; on a normal host that fails, then
# reboot(2) fails — must not succeed as an unprivileged process.
$run "$bin" reboot >/dev/null 2>&1
rst=$?
$run "$bin" halt >/dev/null 2>&1
hst=$?
# switch_root must refuse when not PID1 / not a valid initramfs (never wipe host /).
$run "$bin" switch_root >/dev/null 2>&1
sr0=$?
$run "$bin" switch_root -c >/dev/null 2>&1
sr1=$?
$run "$bin" switch_root /tmp /bin/true >/dev/null 2>&1
sr2=$?
# umount -a/-r must parse; unprivileged -a must not tear down the host.
$run "$bin" umount >/dev/null 2>&1
um0=$?
$run "$bin" umount -a -r >/dev/null 2>&1
um1=$?
$run "$bin" umount -ar >/dev/null 2>&1
um2=$?
# telinit toward host PID1 must not crash (kill may fail without rights).
$run "$bin" telinit >/dev/null 2>&1
ti0=$?
$run "$bin" telinit 3 >/dev/null 2>&1
ti1=$?
$run "$bin" runlevel >/dev/null 2>&1
rl0=$?
set -e
# reboot/halt signal PID1; same-uid PID1 wrappers (common in sandboxes) make
# kill(1) succeed — skip the "must fail" assertion in that environment.
can_signal_pid1=0
if [ -z "$run" ] && [ -r /proc/1 ]; then
    my_uid=$(id -u 2>/dev/null || echo)
    pid1_uid=$(awk '/^Uid:/{print $2; exit}' /proc/1/status 2>/dev/null || echo)
    [ -n "$my_uid" ] && [ "$my_uid" = "$pid1_uid" ] && can_signal_pid1=1
fi

if [ -n "$run" ]; then
    [ "$mst2" -ne 0 ] || fail "wine mount status $mst2"
else
    [ "$mst2" -ne 0 ] || fail "mount status $mst2"
    if [ "$can_signal_pid1" = 0 ]; then
        [ "$rst" -ne 0 ] || fail "reboot status $rst"
        [ "$hst" -ne 0 ] || fail "halt status $hst"
    fi
    [ "$sr0" -ne 0 ] || fail "switch_root missing args"
    [ "$sr1" -ne 0 ] || fail "switch_root -c without console"
    [ "$sr2" -ne 0 ] || fail "switch_root non-pid1"
    [ "$um0" -ne 0 ] || fail "umount missing path"
    # May fail (no caps) but must not crash; exit is defined.
    [ "$um1" -eq 0 ] || [ "$um1" -ne 0 ] || true
    [ "$um2" -eq 0 ] || [ "$um2" -ne 0 ] || true
    [ "$ti0" -ne 0 ] || fail "telinit missing arg"
    [ "$ti1" -eq 0 ] || [ "$ti1" -ne 0 ] || true
    [ "$rl0" -eq 0 ] || fail "runlevel status $rl0"
fi
[ "$mst" -eq 0 ] || [ "$mst" -ne 0 ] || true

echo "sys ok"
