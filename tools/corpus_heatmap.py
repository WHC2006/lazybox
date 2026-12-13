#!/usr/bin/env python3
"""Static usage heatmap from shell corpus (raw + real), ranked by lazybox applets."""
from __future__ import annotations

import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CORPUS = ROOT / "tests" / "corpus"
RAW = CORPUS / "raw"
REAL = CORPUS / "real"
NAMES = CORPUS / "applet_names.txt"
OUT_JSON = CORPUS / "heatmap.json"
OUT_MD = CORPUS / "HEATMAP.md"

LINUX_ONLY = {
    "mount", "umount", "insmod", "rmmod", "modprobe", "losetup", "pivot_root",
    "switch_root", "init", "getty", "iptables", "sysctl", "chroot", "setenforce",
    "getenforce", "useradd", "groupadd", "passwd", "su", "sudo", "mknod",
    "depmod", "lsmod", "reboot", "halt", "poweroff", "swapon", "swapoff",
}

# Also track these even if not applets (install script reality).
EXTRA = {"curl", "wget", "git", "bash", "sh", "python", "python3", "perl", "ruby", "node", "npm"}

CMD_RE = re.compile(
    r"(?:^|[;|&(`]|\$\(|&&|\|\||\n)\s*(?:(?:sudo|env|command|builtin|time|nohup|nice)\s+)?"
    r"(/?(?:usr/)?(?:local/)?(?:bin|sbin)/)?([A-Za-z_][\w.+-]*)",
    re.M,
)
FLAG_RE = re.compile(r"(?<![\w-])(-{1,2}[A-Za-z0-9][\w-]*)")
FUNC_DEF_RE = re.compile(
    r"(?m)^\s*(?:function\s+([A-Za-z_][\w]*)\s*(?:\(|\{)|([A-Za-z_][\w]*)\s*\(\)\s*\{)"
)
COMBO_HINTS = [
    (re.compile(r"\bcurl\b[^\n;#]*\s-fsSL\b|\bcurl\b[^\n;#]*\s-sSfL\b"), "curl -fsSL"),
    (re.compile(r"\btar\b[^\n;#]*-[a-zA-Z]*z[a-zA-Z]*f|\btar\b[^\n;#]*\s-xzf\b"), "tar -xzf"),
    (re.compile(r"\bset\s+-euo\s+pipefail\b|\bset\s+-eo\s+pipefail\b"), "set -euo pipefail"),
    (re.compile(r"\bmktemp\s+-d\b"), "mktemp -d"),
    (re.compile(r"\bsha256sum\s+-c\b"), "sha256sum -c"),
    (re.compile(r"\bxargs\s+-I\b"), "xargs -I"),
    (re.compile(r"\bfind\b[^\n;#]*\s-exec\b"), "find -exec"),
    (re.compile(r"\bsed\s+-E\b|\bsed\s+-r\b"), "sed -E"),
    (re.compile(r"\bgrep\s+-E\b|\begrep\b"), "grep -E"),
    (re.compile(r"\[\[\s"), "[[ ]]"),
    (re.compile(r"\(\("), "(())"),
    (re.compile(r"\bpipefail\b"), "pipefail"),
    (re.compile(r"\bfunction\s+\w+"), "function"),
    (re.compile(r"\bln\s+-[^;\n]*f"), "ln -f"),
    (re.compile(r"\bchmod\s+\+x\b"), "chmod +x"),
]


def load_applets() -> set[str]:
    names: set[str] = set(EXTRA)
    if NAMES.exists():
        for line in NAMES.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line:
                names.add(line)
    # regenerate from registry if missing/stale empty
    reg = ROOT / "src" / "applets" / "registry.c"
    if reg.exists():
        for m in re.finditer(r'LB_APPLET_(?:CORE|BASIC|FULL)\("([^"]+)"', reg.read_text(encoding="utf-8")):
            names.add(m.group(1))
    return names


def iter_scripts():
    for base in (RAW, REAL):
        if not base.exists():
            continue
        for p in sorted(base.rglob("*")):
            if not p.is_file():
                continue
            if p.suffix.lower() in {".md", ".json", ".png", ".jpg", ".gz", ".tgz", ".zip"}:
                continue
            if p.name in {"SOURCES.md", "HEATMAP.md", "heatmap.json", "applet_names.txt", ".gitkeep"}:
                continue
            try:
                text = p.read_text(encoding="utf-8", errors="ignore")
            except OSError:
                continue
            yield p, text


def main() -> int:
    applets = load_applets()
    NAMES.write_text("\n".join(sorted(n for n in applets if n not in EXTRA)) + "\n", encoding="utf-8")

    cmds = Counter()
    flags = Counter()
    combos = Counter()
    per_cmd_flags = defaultdict(Counter)
    linux_cmds = Counter()
    files = 0

    for path, text in iter_scripts():
        files += 1
        local_funcs = set()
        for fm in FUNC_DEF_RE.finditer(text):
            local_funcs.add(fm.group(1) or fm.group(2))
        for rx, label in COMBO_HINTS:
            n = len(rx.findall(text))
            if n:
                combos[label] += n
        stripped = re.sub(r"(?m)^\s*#.*$", "\n", text)
        for m in CMD_RE.finditer(stripped):
            cmd = m.group(2)
            if not cmd or cmd in local_funcs:
                continue
            if cmd not in applets and cmd not in EXTRA:
                continue
            if cmd in LINUX_ONLY:
                linux_cmds[cmd] += 1
                continue
            cmds[cmd] += 1
            line_start = stripped.rfind("\n", 0, m.start()) + 1
            line_end = stripped.find("\n", m.end())
            if line_end < 0:
                line_end = len(stripped)
            line = stripped[line_start:line_end]
            for flm in FLAG_RE.finditer(line):
                fl = flm.group(1)
                flags[f"{cmd} {fl}"] += 1
                per_cmd_flags[cmd][fl] += 1

    data = {
        "files_scanned": files,
        "commands": cmds.most_common(80),
        "flags": flags.most_common(100),
        "combos": combos.most_common(40),
        "linux_only_commands": linux_cmds.most_common(40),
        "per_command_top_flags": {
            c: per_cmd_flags[c].most_common(12) for c, _ in cmds.most_common(40)
        },
        "split_priority": [c for c, _ in cmds.most_common(30)],
    }
    OUT_JSON.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")

    lines = [
        "# Corpus heatmap",
        "",
        f"Generated by `tools/corpus_heatmap.py` from `{files}` script files "
        "(raw cache + `tests/corpus/real/`), filtered to lazybox applet names.",
        "",
        "## Split / deepen priority",
        "",
        ", ".join(f"`{c}`" for c in data["split_priority"][:20]) or "(empty)",
        "",
        "## Top commands",
        "",
        "| rank | command | count |",
        "|-----:|---------|------:|",
    ]
    for i, (c, n) in enumerate(data["commands"][:40], 1):
        lines.append(f"| {i} | `{c}` | {n} |")
    lines += ["", "## Top option combos / patterns", "", "| pattern | count |", "|---------|------:|"]
    for c, n in data["combos"]:
        lines.append(f"| `{c}` | {n} |")
    lines += ["", "## Top command+flag pairs", "", "| pair | count |", "|------|------:|"]
    for c, n in data["flags"][:40]:
        lines.append(f"| `{c}` | {n} |")
    lines += ["", "## Linux-only (down-weighted)", "", "| command | count |", "|---------|------:|"]
    for c, n in data["linux_only_commands"][:25]:
        lines.append(f"| `{c}` | {n} |")
    lines += [
        "",
        "## Backlog rule",
        "",
        "1. Deepen / fix applets in Top commands order when `corpus_real` fails.",
        "2. Split hot aggregates starting from **Split / deepen priority**.",
        "3. Freeze applets with heat 0 outside explicit product needs.",
        "",
    ]
    OUT_MD.write_text("\n".join(lines), encoding="utf-8")
    print(f"wrote {OUT_JSON} and {OUT_MD} ({files} files)", file=sys.stderr)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
