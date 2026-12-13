# Contributing to lazybox

## Applet layout (required)

- Default: **one applet per** `src/applets/<name>.c`.
- Alias names that share one implementation (for example `gzip` / `gunzip` / `zcat`) may share a file; keep it to **at most three** entry points.
- Applets must not depend on each other’s `.c` files. Shared helpers go in `src/common/` and are exported via headers under `src/` or `src/common/`.
- Do **not** add new implementations to legacy aggregates (`*_ops.c`, `align_*.c`). When touching those files, prefer extracting the applet into its own `.c` first.
- Register names in `src/applets/registry.c`. New sources under `src/applets/*.c` and `src/common/*.c` are picked up by the Makefile wildcard automatically.

## Compatibility work

- Prefer real-script corpus failures (`tests/corpus/`) and the heatmap (`tests/corpus/HEATMAP.md`) over adding cold applets.
- Unsupported options must fail with a clear message, not silent ignore.
- Depth belongs in the shell, PAL, and high-heatmap text/file tools. Protocol stacks (TLS, DEFLATE) use vendored libraries.

## Checks

```sh
make check
make check-profiles
# Windows CI builds natively; locally with a cross compiler:
make check-windows   # wine on Linux
```
