#!/bin/sh
# Regression tests from the kerupt review round (REVIEW-kerupt.md).
set -eu

bin=${1:-./lazybox}
case "$bin" in
    /*) ;;
    *) bin=$(pwd)/$bin ;;
esac

root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
cd "$root"

fail() { echo "review_kerupt: $1" >&2; exit 1; }
eq() { [ "$1" = "$2" ] || fail "$3: got [$1] want [$2]"; }

printf 'b\na\nb\n' > in.txt
printf 'hello world\nfoo bar\n' > in2.txt

# awk: BEGIN-only must not read stdin; END runs after exit in BEGIN
eq "$("$bin" awk 'BEGIN{print 42}' </dev/null)" "42" "awk BEGIN"
eq "$("$bin" awk 'BEGIN{exit} END{print "end"}' </dev/null)" "end" "awk END after exit"
eq "$("$bin" awk 'BEGIN{for(i=1;i<=3;i++) if(i!=2) print i}' </dev/null)" "1
3" "awk BEGIN loop"

# tail: -c on files, -n +N, -c +N
eq "$("$bin" tail -c 4 in2.txt)" "bar" "tail -c file"
eq "$("$bin" tail -n +1 in.txt)" "b
a
b" "tail -n +1"
eq "$("$bin" tail -c +3 in2.txt)" "llo world
foo bar" "tail -c +3"
if "$bin" tail missing_xyz 2>/dev/null; then fail "tail missing should fail"; fi

# head: -n -N / -c -N (all but last)
eq "$("$bin" head -n -1 in.txt)" "b
a" "head -n -1"
eq "$("$bin" head -c -5 in2.txt)" "hello world
foo" "head -c -5"

# cut ranges
eq "$(echo abcdef | "$bin" cut -c2-4)" "bcd" "cut -c range"
eq "$(echo 'a b c d' | "$bin" cut -d' ' -f2-4)" "b c d" "cut -f range"
eq "$(echo abcdef | "$bin" cut -c-3)" "abc" "cut -c -M"
eq "$(echo abcdef | "$bin" cut -c4-)" "def" "cut -c N-"

# tr -s alone
eq "$(echo aabb | "$bin" tr -s ab)" "ab" "tr -s"

# od -A/-t
eq "$(printf 'AB' | "$bin" od -An -tx1)" " 41 42" "od -An -tx1"
eq "$(printf 'AB' | "$bin" od -An -tc)" "   A   B" "od -An -tc"

# ls -a shows . and ..
mkdir d && touch d/.h d/v
eq "$("$bin" ls -a d)" ".
..
.h
v" "ls -a"
eq "$("$bin" ls -A d)" ".h
v" "ls -A"

# shell (( )) comparisons and shifts
eq "$("$bin" sh -c '(( 3 > 2 )) && echo gt')" "gt" "arith >"
eq "$("$bin" sh -c '(( 3 >= 3 )) && echo ge')" "ge" "arith >="
eq "$("$bin" sh -c '(( 2 <= 1 )) || echo nle')" "nle" "arith <="
eq "$("$bin" sh -c 'x=5; (( x < 2 )) || echo notlt')" "notlt" "arith var <"
eq "$("$bin" sh -c '(( (1 << 4) == 16 )) && echo shift')" "shift" "arith <<"

# uniq -c padding matches GNU (%7d)
eq "$(printf 'a\na\nb\n' | "$bin" uniq -c)" "      2 a
      1 b" "uniq -c"

echo "review_kerupt ok"
