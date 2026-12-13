#!/bin/sh
# Run curated offline real-script corpus under tests/corpus/real/*/
set -eu

bin=${1:-./lazybox}
run=${LB_RUN:-}
win_only=${CORPUS_WIN:-0}

case "$bin" in
    /*) ;;
    *) bin=$(pwd)/$bin ;;
esac

root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
base=$root/tests/corpus/real
failed=0
ran=0
skipped=0

[ -d "$base" ] || {
    echo "corpus_real: missing $base" >&2
    exit 1
}

for dir in "$base"/*/; do
    [ -d "$dir" ] || continue
    script=$dir/run.sh
    [ -f "$script" ] || continue
    meta=$(head -n 5 "$script" | tr '\n' ' ')
    case "$meta" in
        *offline=0*|*NETWORK=1*)
            echo "corpus_real: skip $(basename "$dir") (network)"
            skipped=$((skipped + 1))
            continue
            ;;
    esac
    if [ "$win_only" = 1 ]; then
        case "$meta" in
            *win=1*) ;;
            *)
                echo "corpus_real: skip $(basename "$dir") (not win=1)"
                skipped=$((skipped + 1))
                continue
                ;;
        esac
    fi
    ran=$((ran + 1))
    echo "corpus_real: $(basename "$dir")"
    if ! LB_BIN="$bin" LB_RUN="$run" sh "$script"; then
        echo "corpus_real: FAIL $(basename "$dir")" >&2
        failed=$((failed + 1))
    fi
done

echo "corpus_real: ran=$ran skipped=$skipped failed=$failed"
[ "$failed" -eq 0 ] || exit 1
[ "$ran" -gt 0 ] || {
    echo "corpus_real: no cases ran" >&2
    exit 1
}
echo "corpus_real ok"
