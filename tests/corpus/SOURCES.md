# Corpus sources

Raw downloads (gitignored) come from `tools/fetch_corpus.sh`. Curated offline
fixtures under `real/` are adapted excerpts for CI — not full upstream copies.

| id | upstream | notes |
|----|----------|-------|
| rustup-patterns | https://sh.rustup.rs / rust-lang/rustup | offline patterns from install flow |
| nvm-patterns | nvm-sh/nvm `install.sh` | set -euo, curl, profile append patterns |
| docker-patterns | get.docker.com | tar/curl/sha256 style (offline) |
| hermit-patterns | cashapp/hermit install | curl flags, sed tag parse, mktemp |
| starship-patterns | starship.rs/install.sh | need_* helpers, tar extract patterns |
| generic-posix | synthetic from common business scripts | pipefail, find/xargs, sha256sum -c |

Licenses remain with upstream projects; fixtures here are short test harnesses
exercising the same CLI shapes, not redistributed installers.
