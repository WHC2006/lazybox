#!/bin/sh
# Path sandbox: refuse archive/patch escapes via .. and out-of-root symlinks.
set -eu

bin=${1:-./lazybox}
run=${LB_RUN:-}
case "$bin" in
    /*) ;;
    *) bin=$(pwd)/$bin ;;
esac

root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
cd "$root"

fail() {
    echo "pack_sandbox: $1" >&2
    exit 1
}

# --- tar: symlink sub -> outside + member sub/pwn.txt must not write outside ---
outside="$root/outside"
mkdir -p extract_tar "$outside"
OUTSIDE="$outside" python3 - <<'PY' || fail "python tar craft"
import os, time
outside = os.environ["OUTSIDE"]

def octfield(v, n):
    s = ("%o" % v).encode("ascii")
    return s.rjust(n - 1, b"0") + b"\0"

def header(name, size=0, typ=b"0", link=b"", mode=0o644):
    h = bytearray(512)
    nb = name.encode("utf-8")[:99]
    h[0:len(nb)] = nb
    h[100:108] = octfield(mode, 8)
    h[108:116] = octfield(0, 8)
    h[116:124] = octfield(0, 8)
    h[124:136] = octfield(size, 12)
    h[136:148] = octfield(int(time.time()), 12)
    h[156:157] = typ
    if link:
        lb = link.encode("utf-8")[:99]
        h[157:157 + len(lb)] = lb
    h[257:263] = b"ustar\0"
    h[263:265] = b"00"
    h[148:156] = b" " * 8
    chk = sum(h) & 0o777777
    h[148:156] = (("%06o\0 " % chk).encode("ascii"))
    return bytes(h)

payload = b"pwned\n"
pad = (512 - (len(payload) % 512)) % 512
blob = header("sub", 0, b"2", outside, 0o777)
blob += header("sub/pwn.txt", len(payload), b"0")
blob += payload + (b"\0" * pad)
blob += b"\0" * 1024
open("evil.tar", "wb").write(blob)
PY

(cd extract_tar && $run "$bin" tar -xf ../evil.tar) || true
if [ -e "$outside/pwn.txt" ]; then
    fail "tar symlink escape wrote $outside/pwn.txt"
fi
if [ -L extract_tar/sub ]; then
    tgt=$(readlink extract_tar/sub || true)
    case "$tgt" in
        "$outside"|/*) fail "tar created out-of-root symlink ($tgt)" ;;
    esac
fi

# --- cpio: ../ relative escape ---
mkdir -p extract_cpio
python3 - <<'PY' || fail "python cpio craft"
name = b"../cpio_rel_pwn.txt\0"
data = b"escaped\n"
namesize = len(name)
pad_name = (4 - ((110 + namesize) % 4)) % 4
filesize = len(data)
hdr = b"070701"
fields = [1, 0o100644, 0, 0, 1, 0, filesize, 0, 0, 0, 0, namesize, 0]
body = hdr + "".join("%08X" % f for f in fields).encode("ascii")
assert len(body) == 110
blob = body + name + (b"\0" * pad_name) + data
pad_data = (4 - (filesize % 4)) % 4
blob += b"\0" * pad_data
tname = b"TRAILER!!!\0"
tn = len(tname)
tpad = (4 - ((110 + tn) % 4)) % 4
th = b"070701" + "".join("%08X" % f for f in [0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, tn, 0]).encode("ascii")
blob += th + tname + (b"\0" * tpad)
open("evil.cpio", "wb").write(blob)
PY
(cd extract_cpio && $run "$bin" cpio -i < ../evil.cpio) || true
if [ -e "$root/cpio_rel_pwn.txt" ]; then
    fail "cpio ../ escape wrote $root/cpio_rel_pwn.txt"
fi

# --- patch: +++ ../escaped and absolute path ---
cat > bad_rel.diff <<'EOF'
--- a/x
+++ ../escaped
@@ -0,0 +1 @@
+pwn
EOF
if $run "$bin" patch -i bad_rel.diff; then
    fail "patch accepted ../escaped"
fi
[ -e "$root/escaped" ] && fail "patch wrote ../escaped"

cat > bad_abs.diff <<EOF
--- a/x
+++ $root/abs_escaped
@@ -0,0 +1 @@
+pwn
EOF
if $run "$bin" patch -i bad_abs.diff; then
    fail "patch accepted absolute path"
fi
[ -e "$root/abs_escaped" ] && fail "patch wrote absolute escape"

# Light fuzz: truncate/flip headers must not crash
python3 - <<'PY' || fail "fuzz craft"
raw = open("evil.tar", "rb").read()
open("fuzz_tar_trunc.tar", "wb").write(raw[:80])
flipped = bytearray(raw)
if len(flipped) > 20:
    flipped[20] ^= 0xFF
open("fuzz_tar_flip.tar", "wb").write(flipped)
raw = open("evil.cpio", "rb").read()
open("fuzz_cpio_trunc.cpio", "wb").write(raw[:40])
PY
mkdir -p fuzz_out
(cd fuzz_out && $run "$bin" tar -xf ../fuzz_tar_trunc.tar) || true
(cd fuzz_out && $run "$bin" tar -xf ../fuzz_tar_flip.tar) || true
(cd fuzz_out && $run "$bin" cpio -i < ../fuzz_cpio_trunc.cpio) || true

echo "pack_sandbox: ok"
