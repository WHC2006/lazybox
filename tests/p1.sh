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

fail() {
    echo "p1: $1" >&2
    exit 1
}

trim() {
    tr -d '\r'
}

printf 'one\ntwo\nthree\n' > lines.txt
printf 'int main(void){return 0;}\n' > a.c

$run "$bin" -c "mkdir -p a/b"
[ -d a/b ] || fail "mkdir -p"

$run "$bin" -c "touch f"
$run "$bin" -c "test -f f" || fail "touch"

$run "$bin" -c "cp a.c copy.c"
cmp -s a.c copy.c || fail "cp"

$run "$bin" -c "mv copy.c moved.c"
[ ! -e copy.c ] || fail "mv left source"
[ -f moved.c ] || fail "mv missing dest"

$run "$bin" -c "rm moved.c"
[ ! -e moved.c ] || fail "rm"

out=$($run "$bin" -c "head -n 1 lines.txt" | trim)
[ "$out" = "one" ] || fail "head got [$out]"

out=$($run "$bin" -c "tail -n 1 lines.txt" | trim)
[ "$out" = "three" ] || fail "tail got [$out]"

out=$($run "$bin" -c "wc -l lines.txt" | trim)
case "$out" in
    3*) ;;
    *) fail "wc got [$out]" ;;
esac

out=$($run "$bin" -c "echo hello | sed 's/hello/hi/'" | trim)
[ "$out" = "hi" ] || fail "sed got [$out]"

# printf: escapes, widths, and format reuse while arguments remain
out=$($run "$bin" -c "printf '%s-%d\n' hi 42" | trim)
[ "$out" = "hi-42" ] || fail "printf got [$out]"

out=$($run "$bin" -c "printf '[%05.2f]' 3.14159" | trim)
[ "$out" = "[03.14]" ] || fail "printf width got [$out]"

out=$($run "$bin" -c "printf 'a\tb\n'" | trim)
want_tab=$(printf 'a\tb')
[ "$out" = "$want_tab" ] || fail "printf escapes got [$out]"

out=$($run "$bin" -c "printf 'no-args\n' extra" | trim)
[ "$out" = "no-args" ] || fail "printf looped on a format without conversions [$out]"

# seq: one, two and three argument forms
out=$($run "$bin" -c "seq 3" | tr '\n' ' ' | trim)
[ "$out" = "1 2 3 " ] || fail "seq got [$out]"

out=$($run "$bin" -c "seq 2 2 6" | tr '\n' ' ' | trim)
[ "$out" = "2 4 6 " ] || fail "seq step got [$out]"

# tee: writes the file and passes the stream on
out=$($run "$bin" -c "echo tee-here | tee t.txt" | trim)
[ "$out" = "tee-here" ] || fail "tee stdout got [$out]"
out=$(cat t.txt | trim)
[ "$out" = "tee-here" ] || fail "tee file got [$out]"

# sleep: returns, and rejects a non-number
$run "$bin" -c "sleep 0.05" || fail "sleep failed"
$run "$bin" -c "sleep nope" 2>/dev/null && fail "sleep accepted a non-number"

# awk: fields, arithmetic, patterns, string functions, BEGIN/END
printf 'a 1\nb 2\nc 3\n' > aw.txt
out=$($run "$bin" --applet awk '{ s += $2 } END { printf "%d %d\n", s, NR }' aw.txt | trim)
[ "$out" = "6 3" ] || fail "awk sum [$out]"

out=$($run "$bin" --applet awk '$2 > 1 { print $1 }' aw.txt | tr '\n' ' ' | trim)
[ "$out" = "b c " ] || fail "awk pattern [$out]"

out=$(printf 'a:b\n' | $run "$bin" --applet awk -F: '{ print NF, $2, toupper($1) }' | trim)
[ "$out" = "2 b A" ] || fail "awk -F [$out]"

out=$($run "$bin" --applet awk '/^b/' aw.txt | tr '\n' ' ' | trim)
[ "$out" = "b 2 " ] || fail "awk regex [$out]"

out=$($run "$bin" --applet awk 'BEGIN { for (i = 1; i <= 3; i++) if (i != 2) print i }' | tr '\n' ' ' | trim)
[ "$out" = "1 3 " ] || fail "awk for/if [$out]"

out=$(printf 'hello\n' | $run "$bin" --applet awk '{ print length($0), substr($0, 2, 3), index($0, "ll") }' | trim)
[ "$out" = "5 ell 3" ] || fail "awk string functions [$out]"

# diff: normal and unified, exit status, identical files
printf 'a\nb\nc\n' > d1.txt
printf 'a\nX\nc\n' > d2.txt
out=$($run "$bin" -c "diff d1.txt d2.txt" || true)
want=$(printf '2c2\n< b\n---\n> X')
[ "$out" = "$want" ] || fail "diff [$out]"
$run "$bin" -c "diff d1.txt d1.txt" || fail "diff of identical files returned non-zero"
out=$($run "$bin" -c "diff -q d1.txt d2.txt" || true)
[ "$out" = "Files differ" ] || fail "diff -q [$out]"
out=$($run "$bin" -c "diff -u d1.txt d2.txt" 2>/dev/null | sed -n '3,9p' || true)
case "$out" in
    "@@"*) ;;
    *) fail "diff -u has no hunk header [$out]" ;;
esac

# gzip: round trip, and zcat of its own output
printf 'compress me\n' > g.txt
$run "$bin" -c "gzip g.txt" || fail "gzip failed"
[ -f g.txt.gz ] || fail "gzip wrote no archive"
[ -f g.txt ] && fail "gzip kept the original"
out=$($run "$bin" -c "zcat g.txt.gz" | trim)
[ "$out" = "compress me" ] || fail "zcat [$out]"
$run "$bin" -c "gzip -d g.txt.gz" || fail "gunzip failed"
out=$(cat g.txt | trim)
[ "$out" = "compress me" ] || fail "gunzip lost the data [$out]"

# tar: create -z, list, extract
$run "$bin" -c "mkdir -p tree/sub"
echo payload > tree/sub/f.txt
$run "$bin" -c "tar -czf t.tgz tree" || fail "tar -czf failed"
$run "$bin" -c "tar -tzf t.tgz" | grep -q "tree/sub/f.txt" || fail "tar -t did not list the file"
$run "$bin" -c "mkdir out"
$run "$bin" -c "tar -xzf t.tgz -C out" || fail "tar -xzf failed"
out=$(cat out/tree/sub/f.txt | trim)
[ "$out" = "payload" ] || fail "tar extract [$out]"

# small additions: true/false, expr, md5sum, date, uname, rmdir, ls -d, head -N, time
$run "$bin" -c "true" || fail "true returned non-zero"
$run "$bin" -c "false" && fail "false returned zero"
out=$($run "$bin" --applet expr 2 + 3 '*' 4 | trim)
[ "$out" = "14" ] || fail "expr [$out]"
out=$(printf 'x\n' | $run "$bin" --applet md5sum | trim | cut -d' ' -f1)
[ "$out" = "401b30e3b8b5d629635a5c613cdb7919" ] || fail "md5sum [$out]"
case "$($run "$bin" -c "date +%Y-%m-%d" | trim)" in
    ????-??-??) ;;
    *) fail "date format" ;;
esac
[ -n "$($run "$bin" -c "uname -s" | trim)" ] || fail "uname -s is empty"
$run "$bin" -c "mkdir -p rmd/a && rmdir -p rmd/a" || fail "rmdir -p"
[ -d rmd ] && fail "rmdir -p left a directory"
out=$($run "$bin" -c "ls -d tree" | trim)
[ "$out" = "tree" ] || fail "ls -d [$out]"
out=$($run "$bin" -c "head -1 lines.txt" | trim)
[ "$out" = "one" ] || fail "head -1 [$out]"
out=$($run "$bin" -c "tail -1 lines.txt" | trim)
[ "$out" = "three" ] || fail "tail -1 [$out]"
$run "$bin" -c "time true" 2>/dev/null || fail "time failed"

echo "p1 ok"
