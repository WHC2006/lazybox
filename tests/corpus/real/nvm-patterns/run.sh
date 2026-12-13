#!/bin/sh
# CORPUS: offline=1 win=1
# Patterns from nvm install.sh: profile detection, command -v, mkdir -p, ln -fs style ops.
set -e
bin=${LB_BIN:?}
run=${LB_RUN:-}
trim() { tr -d '\r'; }

$run "$bin" sh -c 'command -v echo' >/dev/null || { echo "nvm-patterns: command -v" >&2; exit 1; }

$run "$bin" sh -c '
set -e
root=$(mktemp -d)
mkdir -p "$root/bin" "$root/nvm"
printf "%s\n" "#!/bin/sh" "echo nvmok" > "$root/nvm/nvm.sh"
chmod +x "$root/nvm/nvm.sh" 2>/dev/null || true
prof=$root/profile
: > "$prof"
printf "%s\n" "export NVM_DIR=\"$root/nvm\"" >> "$prof"
grep -q NVM_DIR "$prof"
rm -rf "$root"
echo nvm-ok
' | trim | grep -q nvm-ok || { echo "nvm-patterns: profile" >&2; exit 1; }

out=$($run "$bin" sh -c '[[ -n x ]] && echo y' | trim)
[ "$out" = "y" ] || { echo "nvm-patterns: [[" >&2; exit 1; }

echo "nvm-patterns ok"
