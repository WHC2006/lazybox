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
    echo "stage2: $1" >&2
    exit 1
}

out=$($run "$bin" -c "if true; then echo yes; else echo no; fi" | trim)
[ "$out" = "yes" ] || fail "if true got [$out]"

out=$($run "$bin" -c "if false; then echo yes; elif true; then echo elif; else echo no; fi" | trim)
[ "$out" = "elif" ] || fail "elif got [$out]"

out=$($run "$bin" -c "for x in a b; do echo \$x; done" | trim)
[ "$out" = "$(printf 'a\nb')" ] || fail "for got [$out]"

out=$($run "$bin" -c "n=0; while test \$n -lt 2; do echo \$n; n=2; done" | trim)
[ "$out" = "0" ] || fail "while got [$out]"

out=$($run "$bin" -c "echo \$(echo hi)" | trim)
[ "$out" = "hi" ] || fail "command substitution got [$out]"

out=$($run "$bin" -c "echo \`echo hi\`" | trim)
[ "$out" = "hi" ] || fail "backtick got [$out]"

out=$($run "$bin" -c "hi() { echo \$1; }; hi there" | trim)
[ "$out" = "there" ] || fail "function got [$out]"

out=$($run "$bin" -c 'echo '"'"'$(echo hi)'"'"'' | trim)
[ "$out" = '$(echo hi)' ] || fail "single quote substitution got [$out]"

cat > script.sh <<'EOF'
if true
then
echo multi
else
echo no
fi
EOF
out=$($run "$bin" script.sh | trim)
[ "$out" = "multi" ] || fail "multiline if got [$out]"

echo "stage2 ok"
