#!/bin/sh
# CORPUS: offline=1 win=1
# Patterns from nvm install.sh: profile detection, command -v, mkdir -p, ln -fs style ops.
set -e
bin=${LB_BIN:?}
run=${LB_RUN:-}
trim() { tr -d '\r'; }

$run "$bin" sh -c 'command -v echo' >/dev/null || { echo "nvm-patterns: command -v" >&2; exit 1; }

root=$($run "$bin" mktemp -d | trim)
$run "$bin" mkdir -p "$root/bin" "$root/nvm"
echo '#!/bin/sh' > "$root/nvm/nvm.sh"
echo 'echo nvmok' >> "$root/nvm/nvm.sh"
$run "$bin" chmod +x "$root/nvm/nvm.sh" 2>/dev/null || chmod +x "$root/nvm/nvm.sh"

# append-to-profile pattern
prof=$root/profile
touch "$prof"
$run "$bin" sh -c 'printf "%s\n" "export NVM_DIR=\"$1\"" >> "$2"' _ "$root/nvm" "$prof"
grep -q NVM_DIR "$prof" || { echo "nvm-patterns: profile" >&2; exit 1; }

out=$($run "$bin" sh -c '[[ -n x ]] && echo y' | trim)
[ "$out" = "y" ] || { echo "nvm-patterns: [[" >&2; exit 1; }

rm -rf "$root"
echo "nvm-patterns ok"
