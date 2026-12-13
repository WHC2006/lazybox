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
    echo "net: $1" >&2
    exit 1
}

out=$($run "$bin" ipcalc 192.168.1.10/24 | trim)
echo "$out" | grep -q '192.168.1.0' || fail "ipcalc [$out]"
if $run "$bin" ipcalc bad >/dev/null 2>&1; then
    fail "ipcalc invalid"
fi

$run "$bin" dnsdomainname >/dev/null || fail "dnsdomainname"

if $run "$bin" netcat >/dev/null 2>&1; then
    fail "netcat missing port"
fi

if [ -z "$run" ]; then
    out=$($run "$bin" nslookup localhost | trim)
    echo "$out" | grep -Eq '[0-9a-fA-F:.]+' || fail "nslookup [$out]"

    $run "$bin" netstat >/dev/null || fail "netstat"
    $run "$bin" ipaddr >/dev/null || fail "ipaddr"
    $run "$bin" iplink >/dev/null || fail "iplink"
    $run "$bin" iproute >/dev/null || fail "iproute"
    $run "$bin" arp >/dev/null || fail "arp"
    $run "$bin" ip addr >/dev/null || fail "ip addr"
    $run "$bin" ip route >/dev/null || fail "ip route"
    $run "$bin" iptables -L >/dev/null || fail "iptables -L"
    $run "$bin" iptables -F >/dev/null || fail "iptables -F"

    if $run "$bin" ifup >/dev/null 2>&1; then
        fail "ifup missing interface"
    fi
    if $run "$bin" telnet >/dev/null 2>&1; then
        fail "telnet missing args"
    fi

    printf 'hello-httpd\n' > hello.txt
    $run "$bin" httpd -f -p 0 > port.txt &
    pid=$!
    i=0
    while [ "$i" -lt 50 ]; do
        [ -s port.txt ] && break
        i=$((i + 1))
        sleep 0.1
    done
    port=$(trim < port.txt)
    [ -n "$port" ] || fail "httpd port"
    $run "$bin" wget -O got.txt "http://127.0.0.1:$port/hello.txt" || fail "wget httpd"
    got=$(trim < got.txt)
    [ "$got" = "hello-httpd" ] || fail "httpd body [$got]"
    out=$($run "$bin" wget -qO - "http://127.0.0.1:$port/hello.txt" | trim)
    [ "$out" = "hello-httpd" ] || fail "wget -qO - [$out]"
    out=$($run "$bin" wget -qO- "http://127.0.0.1:$port/hello.txt" | trim)
    [ "$out" = "hello-httpd" ] || fail "wget -qO- [$out]"
    $run "$bin" wget -qO wget_qo.txt "http://127.0.0.1:$port/hello.txt" || fail "wget -qO file"
    got=$(trim < wget_qo.txt)
    [ "$got" = "hello-httpd" ] || fail "wget -qO file body [$got]"
    $run "$bin" wget --quiet --output-document=wget_od.txt "http://127.0.0.1:$port/hello.txt" || fail "wget --output-document"
    got=$(trim < wget_od.txt)
    [ "$got" = "hello-httpd" ] || fail "wget --output-document body [$got]"
    set +e
    $run "$bin" wget -qO - >/dev/null 2>&1
    wrc=$?
    set -e
    [ "$wrc" -ne 0 ] || fail "wget -qO - without url should fail"

    out=$($run "$bin" curl -s "http://127.0.0.1:$port/hello.txt" | trim)
    [ "$out" = "hello-httpd" ] || fail "curl stdout [$out]"
    $run "$bin" curl -s -o curlout.txt "http://127.0.0.1:$port/hello.txt" || fail "curl -o"
    got=$(trim < curlout.txt)
    [ "$got" = "hello-httpd" ] || fail "curl -o body [$got]"
    $run "$bin" curl -fsSL --compressed --output curl_out.txt "http://127.0.0.1:$port/hello.txt" || fail "curl --output"
    got=$(trim < curl_out.txt)
    [ "$got" = "hello-httpd" ] || fail "curl --output body [$got]"
    $run "$bin" curl --fail --silent --location --output curl_out2.txt "http://127.0.0.1:$port/hello.txt" || fail "curl long --output"
    got=$(trim < curl_out2.txt)
    [ "$got" = "hello-httpd" ] || fail "curl long --output body [$got]"
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
fi

if [ -n "$run" ]; then
    $run "$bin" ipcalc 192.168.1.10/24 >/dev/null || fail "wine ipcalc"
    $run "$bin" dnsdomainname >/dev/null || fail "wine dnsdomainname"
    if $run "$bin" netcat >/dev/null 2>&1; then
        fail "wine netcat"
    fi
fi

echo "net ok"
