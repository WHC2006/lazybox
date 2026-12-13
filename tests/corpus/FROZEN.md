# Frozen / low-priority applets

Per the depth plan: do **not** deepen applets that never appear in the corpus
heatmap (or only appear under Linux-only privileged paths) unless there is an
explicit product need.

## Prefer deepening (see HEATMAP.md)

Shell constructs, `grep`/`sed`/`curl`/`tar`/`gzip`/`find`/`xargs`, PAL path
behavior, init/scratch.

## Explicitly frozen for now

- Flash / UBI / NAND / SELinux applet families (`align_sys` / `misc_hw` cold names)
- Full `ssl_server` (needs cert material; client HTTPS is mbedTLS)
- Deep xz/bzip2/lzop codecs beyond current best-effort in `pack_ops.c`
- Package managers pretending to be dpkg/rpm beyond smoke paths

When a frozen name is invoked, prefer a clear error over a silent no-op.
New work must land as `src/applets/<name>.c`, never by growing aggregates.
