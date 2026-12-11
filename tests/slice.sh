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

printf 'int main(void){return 0;}\n' > a.c
printf 'hello\n' > hello.txt
printf 'hidden\n' > .hidden.c
mkdir sub
printf 'note\n' > sub/note.txt

# shellcheck disable=SC2086
$run "$bin" -c "ls -la | grep .c > out.txt"

if [ ! -f out.txt ]; then
    echo "slice: out.txt missing" >&2
    exit 1
fi

if ! grep -q 'a\.c' out.txt; then
    echo "slice: a.c missing" >&2
    cat out.txt >&2 || true
    exit 1
fi
if ! grep -q 'hidden\.c' out.txt; then
    echo "slice: .hidden.c missing" >&2
    cat out.txt >&2 || true
    exit 1
fi
if grep -q 'hello\.txt' out.txt; then
    echo "slice: hello.txt should not match" >&2
    cat out.txt >&2 || true
    exit 1
fi

$run "$bin" -c "echo hi > greet.txt"
if [ "$(cat greet.txt)" != "hi" ]; then
    # Windows cat may keep text; compare loosely
    got=$(tr -d '\r' < greet.txt)
    if [ "$got" != "hi" ]; then
        echo "slice: echo redirect failed: $got" >&2
        exit 1
    fi
fi

$run "$bin" -c "cat a.c | grep main > main.txt"
if ! grep -q 'main' main.txt; then
    echo "slice: cat pipe failed" >&2
    cat main.txt >&2 || true
    exit 1
fi

echo "slice ok"
cat out.txt
