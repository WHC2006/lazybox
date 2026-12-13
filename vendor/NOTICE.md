# Third-party notices

## zlib (vendor/zlib)

Copyright (C) 1995-2024 Jean-loup Gailly and Mark Adler.
zlib License. See headers in `vendor/zlib/zlib.h`.

## mbedTLS (vendor/mbedtls228)

Apache-2.0. Copyright ARM Limited and contributors.
**Linked by the Makefile** for TLS/HTTPS (`src/applets/tls_ops.c`).
See `vendor/mbedtls228/include/mbedtls/`.

`vendor/mbedtls/` may contain an unused newer tree; do not add it to the link
line unless migrating deliberately.

## TRE (vendor/tre-regex)

Existing vendored regex library; see its own notices.
