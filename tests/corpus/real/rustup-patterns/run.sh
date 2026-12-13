#!/bin/sh
# CORPUS: offline=1 win=1
# Patterns from rustup-init style: uname/arch, mkdir -p, chmod, tar listing.
set -e
bin=${LB_BIN:?}
run=${LB_RUN:-}
trim() { tr -d '\r'; }

arch=$($run "$bin" uname -m | trim)
[ -n "$arch" ] || { echo "rustup-patterns: uname -m" >&2; exit 1; }

root=$($run "$bin" mktemp -d | trim)
$run "$bin" mkdir -p "$root/cargo/bin"
printf '#!/bin/sh\necho rustc\n' > "$root/cargo/bin/rustc"
$run "$bin" chmod +x "$root/cargo/bin/rustc" 2>/dev/null || chmod +x "$root/cargo/bin/rustc"

cd "$root"
$run "$bin" tar -cf cargo.tar cargo
out=$($run "$bin" tar -tf cargo.tar | trim)
echo "$out" | grep -q 'cargo/bin/rustc' || { echo "rustup-patterns: tar tf [$out]" >&2; exit 1; }

rm -rf "$root"
echo "rustup-patterns ok"
