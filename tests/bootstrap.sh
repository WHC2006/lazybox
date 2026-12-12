#!/bin/sh
# Phase E: Docker rootfs + hermit curl|sh bootstrap gate.
set -eu

image=${DOCKER_IMAGE:-lazybox:local}
hermit_url=${HERMIT_INSTALL_URL:-https://raw.githubusercontent.com/WHC2006/hermit/main/scripts/install_linux.sh}

fail() {
    echo "bootstrap: $1" >&2
    exit 1
}

if ! command -v docker >/dev/null 2>&1; then
    echo "bootstrap skip: docker not installed"
    exit 0
fi

if ! docker info >/dev/null 2>&1; then
    echo "bootstrap skip: daemon not reachable"
    exit 0
fi

src_id=$(cksum src/applets/boot_ops.c src/shell/builtin.c src/applets/admin_ops.c \
    Dockerfile docker/rootfs/etc/init.d/rcS 2>/dev/null | cksum | awk '{print $1}')
docker build --build-arg PROFILE=full --build-arg LB_SRC_ID="$src_id" -t "$image" . || fail "build"

# Shell aliases + installer tools present.
for t in bash ash hush sh curl sha256sum mktemp; do
    docker run --rm --entrypoint /bin/sh "$image" -c "command -v $t" >/dev/null 2>&1 \
        || fail "missing $t"
done

# set -euo pipefail must not leave pipefail as $1.
out=$(docker run --rm --entrypoint /bin/sh "$image" -c 'set -euo pipefail; echo $#:$1' | tr -d '\r')
[ "$out" = "0:" ] || fail "set -euo pipefail [$out]"

# Hermit installer pipe: must not die with usage from mistaken $1=pipefail.
set +e
pipe_out=$(docker run --rm --network=host --entrypoint /bin/sh "$image" -c \
    "curl -fsSL '$hermit_url' | sh -s -- --prefix /tmp/hermit-e2e" 2>&1)
pipe_rc=$?
set -e
pipe_out=$(printf '%s' "$pipe_out" | tr -d '\r')
echo "$pipe_out" | grep -q 'usage: sh \[--prefix' && fail "hermit usage bug still present [$pipe_out]"

if echo "$pipe_out" | grep -q 'sha256 ok'; then
    echo "bootstrap: hermit download+checksum ok"
elif echo "$pipe_out" | grep -Eq 'installed in|download https://'; then
    echo "bootstrap: hermit reached download stage"
elif echo "$pipe_out" | grep -Eq 'latest release|tag_name'; then
    echo "bootstrap: hermit passed arg parse / release lookup"
elif [ "$pipe_rc" -eq 0 ]; then
    echo "bootstrap: hermit pipe exited 0"
else
    # Offline / TLS / DNS failures are acceptable for the gate; usage bug is not.
    echo "bootstrap: hermit pipe soft-fail rc=$pipe_rc (network/TLS may be unavailable)"
    echo "$pipe_out" | tail -5
fi

echo "bootstrap ok"
