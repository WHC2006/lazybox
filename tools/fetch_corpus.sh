#!/bin/sh
# Download well-known install/bootstrap scripts into tests/corpus/raw/ for heatmap mining.
# Requires network. Raw cache is gitignored; curated offline fixtures live in tests/corpus/real/.
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
raw=$root/tests/corpus/raw
mkdir -p "$raw"

fetch() {
    name=$1
    url=$2
    out=$raw/$name
    if [ -f "$out" ] && [ "${FORCE:-0}" != 1 ]; then
        echo "skip $name (exists)"
        return 0
    fi
    echo "fetch $name <- $url"
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL --retry 3 --connect-timeout 20 -o "$out.tmp" "$url" || {
            echo "warn: failed $url" >&2
            rm -f "$out.tmp"
            return 0
        }
    else
        wget -q -O "$out.tmp" "$url" || {
            echo "warn: failed $url" >&2
            rm -f "$out.tmp"
            return 0
        }
    fi
    mv "$out.tmp" "$out"
}

# Pinned where possible. FORCE=1 refreshes.
fetch rustup-init.sh "https://sh.rustup.rs"
fetch nvm-install.sh "https://raw.githubusercontent.com/nvm-sh/nvm/v0.40.1/install.sh"
fetch ohmyzsh-install.sh "https://raw.githubusercontent.com/ohmyzsh/ohmyzsh/master/tools/install.sh"
fetch deno-install.sh "https://deno.land/install.sh"
fetch bun-install.sh "https://bun.sh/install"
fetch fnm-install.sh "https://fnm.vercel.app/install"
fetch pyenv-installer.sh "https://raw.githubusercontent.com/pyenv/pyenv-installer/master/bin/pyenv-installer"
fetch sdkman-install.sh "https://get.sdkman.io"
fetch docker-get.sh "https://get.docker.com"
fetch mise-install.sh "https://mise.jdx.dev/install.sh"
fetch hermit-install.sh "https://github.com/cashapp/hermit/releases/download/stable/install.sh"
fetch starship-install.sh "https://starship.rs/install.sh"
fetch ohmybash-install.sh "https://raw.githubusercontent.com/ohmybash/oh-my-bash/master/tools/install.sh"
fetch asdf-install.md "https://raw.githubusercontent.com/asdf-vm/asdf/master/docs/manage/getting-started.md"
fetch volta-install.sh "https://get.volta.sh"

echo "raw corpus: $(ls -1 "$raw" 2>/dev/null | wc -l) files in $raw"
