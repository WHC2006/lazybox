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
    echo "bootacct: $1" >&2
    exit 1
}

$run "$bin" addgroup staff || fail "addgroup"
$run "$bin" adduser -g staff alice || fail "adduser"
grep -q '^alice:' etc/passwd || fail "adduser passwd"
grep -q '^staff:' etc/group || fail "addgroup file"

want=$($run "$bin" cryptpw secret | trim)
printf 'secret\n' | $run "$bin" passwd alice || fail "passwd"
grep -qF "$want" etc/shadow || fail "passwd hash"

$run "$bin" adduser bob || fail "adduser bob"
wantb=$($run "$bin" cryptpw other | trim)
printf 'bob:other\n' | $run "$bin" chpasswd || fail "chpasswd"
grep -qF "$wantb" etc/shadow || fail "chpasswd hash"

out=$(printf 'secret\n' | $run "$bin" login alice echo logged | trim)
[ "$out" = "logged" ] || fail "login [$out]"
if printf 'wrong\n' | $run "$bin" login alice echo logged >/dev/null 2>&1; then
    fail "login wrong password"
fi
out=$(printf 'secret\n' | $run "$bin" su alice -c 'echo suok' | trim)
[ "$out" = "suok" ] || fail "su [$out]"
if printf 'wrong\n' | $run "$bin" su alice -c 'echo suok' >/dev/null 2>&1; then
    fail "su wrong password"
fi

$run "$bin" add-shell /bin/lazybox || fail "add-shell"
grep -q '/bin/lazybox' etc/shells || fail "add-shell file"
$run "$bin" remove-shell /bin/lazybox || fail "remove-shell"
if grep -q '/bin/lazybox' etc/shells; then
    fail "remove-shell left path"
fi

if $run "$bin" nologin >/dev/null 2>&1; then
    fail "nologin status"
fi

printf 'logline\n' | $run "$bin" syslogd -n || fail "syslogd"
out=$($run "$bin" logread | trim)
[ "$out" = "logline" ] || fail "logread [$out]"

mkdir parts
printf 'echo partok > marker\n' > parts/01say
$run "$bin" run-parts parts || fail "run-parts"
got=$($run "$bin" cat marker | trim)
[ "$got" = "partok" ] || fail "run-parts output [$got]"

mkdir mods
printf 'name=demo\n' > mods/demo.ko
$run "$bin" depmod mods || fail "depmod"
grep -q 'demo.ko' mods/modules.dep || fail "modules.dep"
out=$($run "$bin" modinfo mods/demo.ko | trim)
echo "$out" | grep -q 'demo.ko' || fail "modinfo [$out]"

$run "$bin" bootchartd || fail "bootchartd"
[ -f bootchart.out ] || fail "bootchart.out missing"

if $run "$bin" linuxrc >/dev/null 2>&1; then
    fail "linuxrc status"
fi
if $run "$bin" run-init >/dev/null 2>&1; then
    fail "run-init status"
fi

$run "$bin" start-stop-daemon -S -b -m -p daemon.pid -x sleep -- 30 || fail "start-stop start"
[ -s daemon.pid ] || fail "pid file"
$run "$bin" start-stop-daemon -K -p daemon.pid || fail "start-stop stop"

$run "$bin" deluser alice || fail "deluser"
if grep -q '^alice:' etc/passwd; then
    fail "deluser left alice"
fi
$run "$bin" delgroup staff || fail "delgroup"
if grep -q '^staff:' etc/group; then
    fail "delgroup left staff"
fi

if [ -n "$run" ]; then
    if $run "$bin" nologin >/dev/null 2>&1; then
        fail "wine nologin"
    fi
    $run "$bin" cryptpw secret >/dev/null || fail "wine cryptpw"
    $run "$bin" run-parts parts >/dev/null || fail "wine run-parts"
fi

echo "bootacct ok"
