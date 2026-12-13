#!/bin/sh
# CORPUS: offline=1 win=1
# Patterns from rustup-init style: uname/arch, mkdir -p, chmod, tar listing.
set -e
bin=${LB_BIN:?}
run=${LB_RUN:-}
trim() { tr -d '\r'; }

arch=$($run "$bin" uname -m | trim)
[ -n "$arch" ] || { echo "rustup-patterns: uname -m" >&2; exit 1; }

out=$($run "$bin" sh -c '
set -e
root=$(mktemp -d)
mkdir -p "$root/cargo/bin"
printf "%s\n" "#!/bin/sh" "echo rustc" > "$root/cargo/bin/rustc"
chmod +x "$root/cargo/bin/rustc" 2>/dev/null || true
cd "$root"
tar -cf cargo.tar cargo
tar -tf cargo.tar
rm -rf "$root"
' | trim)
echo "$out" | grep -q 'cargo/bin/rustc' || { echo "rustup-patterns: tar tf [$out]" >&2; exit 1; }

echo "rustup-patterns ok"
