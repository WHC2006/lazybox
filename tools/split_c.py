#!/usr/bin/env python3
"""Mechanical C splitter: cut an aggregate applet source into per-applet files.

A source file is parsed into top-level "blocks" (a declaration/definition plus
its preceding comments).  A spec (python file defining SPEC) then assigns
blocks, by name, to output files.  No code is rewritten except:
  * optional `rename` word substitutions applied to every output of a spec,
  * `export` names lose their leading `static` (for src/common/*.c).

Usage:
  tools/split_c.py dump SRC.c            # list blocks
  tools/split_c.py run SPEC.py [--dry]   # perform a split
SPEC.py defines:
  SRC     = "src/applets/text_ops.c"
  HEADER  = "#include ..."             # default preamble for outputs
  RENAME  = {"old": "new", ...}        # whole-word renames (all outputs)
  OUTPUTS = [ {"path": ..., "names": [...], "header": optional str,
               "export": [names to de-static]} , ... ]
  REMOVE_SRC = True                    # delete SRC if every block is assigned
"""
import re
import sys
import os


def lex_blocks(text):
    """Return list of (start, end) char offsets of top-level blocks."""
    n = len(text)
    i = 0
    depth = 0
    blocks = []
    start = None  # start of current code (after leading comments/blank)
    head_end = None
    paren = 0
    saw_eq = False
    line_start_pending = True
    while i < n:
        c = text[i]
        # comments
        if text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            i = j
            continue
        if text.startswith("//", i):
            j = text.find("\n", i)
            i = n if j < 0 else j
            continue
        if c == "#" and depth == 0 and start is None:
            # preprocessor line (with continuations)
            j = i
            while True:
                k = text.find("\n", j)
                if k < 0:
                    j = n
                    break
                if text[k - 1] == "\\":
                    j = k + 1
                    continue
                j = k
                break
            blocks.append((i, j, "pp"))
            i = j
            continue
        if c in " \t\r\n":
            i += 1
            continue
        if start is None:
            start = i
            head_end = None
            saw_eq = False
            paren = 0
        if c == '"' or c == "'":
            q = c
            i += 1
            while i < n and text[i] != q:
                if text[i] == "\\":
                    i += 1
                i += 1
            i += 1
            continue
        if c == "(":
            paren += 1
        elif c == ")":
            paren -= 1
        elif c == "=" and depth == 0 and paren == 0:
            saw_eq = True
        elif c == "{":
            if depth == 0:
                head_end = i
            depth += 1
        elif c == "}":
            depth -= 1
            if depth == 0:
                head = text[start:head_end]
                is_func = ("(" in head and not saw_eq
                           and not re.match(r"\s*typedef\b", head))
                if is_func:
                    blocks.append((start, i + 1, "code"))
                    start = None
        elif c == ";" and depth == 0 and paren == 0:
            blocks.append((start, i + 1, "code"))
            start = None
        i += 1
    if start is not None:
        raise SystemExit("unterminated block at offset %d" % start)
    return blocks


def block_names(code):
    """Names a block defines."""
    names = []
    m = re.match(r"#\s*(?:define|undef)\s+(\w+)", code)
    if m:
        return [m.group(1)]
    if code.startswith("#"):
        return []
    head_end = code.find("{")
    head = code if head_end < 0 else code[:head_end]
    if re.match(r"\s*typedef\b", code):
        m = re.search(r"\}\s*(\w+)\s*;\s*$", code)
        if m:
            names.append(m.group(1))
        else:
            m = re.search(r"(\w+)\s*;\s*$", code)
            if m:
                names.append(m.group(1))
        # also struct tag
        m = re.match(r"\s*typedef\s+(?:struct|union|enum)\s+(\w+)", code)
        if m:
            names.append(m.group(1))
        # function-pointer typedef
        m = re.search(r"\(\s*\*\s*(\w+)\s*\)", head)
        if m:
            names.append(m.group(1))
        return names
    if re.match(r"\s*(?:struct|union|enum)\s+\w+\s*\{", code):
        m = re.match(r"\s*(?:struct|union|enum)\s+(\w+)", code)
        return [m.group(1)]
    if ("(" in head and "=" not in head.split("(")[0]
            and (code.rstrip().endswith("}") or
                 re.match(r"[^=]*?\b\w+\s*\([^*]", code))):
        m = re.search(r"(\w+)\s*\(", head)
        return [m.group(1)]
    # variable declaration(s): static int a, b = 1, *c[4];
    decl = head.split("=")[0] if "=" in head else head
    if "=" in code and head_end >= 0 and "=" not in head:
        decl = head
    first = code.split(";")[0]
    # split top-level commas of the declaration (ignoring initialisers)
    parts = []
    d = 0
    cur = ""
    for ch in first:
        if ch in "({[":
            d += 1
        elif ch in ")}]":
            d -= 1
        if ch == "," and d == 0:
            parts.append(cur)
            cur = ""
        else:
            cur += ch
    parts.append(cur)
    for idx, p in enumerate(parts):
        p = p.split("=")[0]
        p = re.sub(r"\[[^\]]*\]", "", p)
        ids = re.findall(r"[A-Za-z_]\w*", p)
        if ids:
            names.append(ids[-1])
    return names


def parse(path):
    text = open(path, encoding="utf-8").read()
    raw = lex_blocks(text)
    blocks = []
    prev_end = 0
    for (s, e, kind) in raw:
        # attach preceding comments / blank lines back to previous end
        pre = text[prev_end:s]
        # keep comments immediately above (strip leading blank lines)
        pre = pre.lstrip("\n")
        # strip whitespace-only head, keep comment text
        body = text[s:e]
        full = (pre + body).strip("\n")
        blocks.append({
            "text": full, "code": body, "names": block_names(body),
            "kind": kind,
        })
        prev_end = e
    tail = text[prev_end:].strip()
    if tail:
        print("WARNING: trailing text:", tail[:60], file=sys.stderr)
    return blocks


def cmd_dump(path):
    for i, b in enumerate(parse(path)):
        nlines = b["text"].count("\n") + 1
        print("%4d %-5s %4dL %s" % (i, b["kind"], nlines, ",".join(b["names"])))


def destatic(text):
    """Drop the first top-level `static` so the symbol is exported."""
    text, k = re.subn(r"^static\s+", "", text, count=1, flags=re.M)
    if k == 0:
        raise SystemExit("cannot de-static: " + text[:60])
    return text


def apply_rename(text, rename):
    if not rename:
        return text
    pat = re.compile(r"\b(" + "|".join(map(re.escape, rename)) + r")\b")
    return pat.sub(lambda m: rename[m.group(1)], text)


def cmd_run(specpath, dry):
    ns = {}
    exec(open(specpath).read(), ns)
    src = ns["SRC"]
    blocks = parse(src)
    owner = {}
    for oi, out in enumerate(ns["OUTPUTS"]):
        for nm in out["names"]:
            if nm in owner:
                raise SystemExit("name %s assigned twice" % nm)
            owner[nm] = oi
    used = [[] for _ in ns["OUTPUTS"]]
    unassigned = []
    drop = set(ns.get("DROP", []))
    for bi, b in enumerate(blocks):
        if b["kind"] == "pp" and b["text"].lstrip().startswith("#include"):
            continue  # includes come from HEADER
        if any(nm in drop for nm in b["names"]):
            continue  # replaced by a common/ implementation
        oi = None
        for nm in b["names"]:
            if nm in owner:
                if oi is not None and owner[nm] != oi:
                    raise SystemExit("block %s split across outputs" % b["names"])
                oi = owner[nm]
        if oi is None:
            unassigned.append(b)
        else:
            used[oi].append(b)
    for nm in owner:
        if not any(nm in b["names"] for b in blocks):
            raise SystemExit("name %s not found in %s" % (nm, src))
    rename = ns.get("RENAME", {})
    for oi, out in enumerate(ns["OUTPUTS"]):
        hdr = out.get("header", ns.get("HEADER", '#include "internal.h"\n'))
        body = "\n\n".join(
            (destatic(b["text"])
             if any(n in out.get("export", []) for n in b["names"])
             else b["text"])
            for b in used[oi])
        text = apply_rename(hdr.rstrip("\n") + "\n\n" + body + "\n"
                            + out.get("footer", ""), rename)
        if dry:
            print("%s: %d blocks" % (out["path"], len(used[oi])))
        else:
            os.makedirs(os.path.dirname(out["path"]), exist_ok=True)
            open(out["path"], "w", encoding="utf-8").write(text)
            print("wrote", out["path"])
    if unassigned:
        print("UNASSIGNED blocks (stay in %s):" % src, file=sys.stderr)
        for b in unassigned:
            print("  ", b["names"], file=sys.stderr)
    if not dry:
        if unassigned:
            incs = "\n".join(b["text"] for b in blocks
                             if b["kind"] == "pp"
                             and b["text"].lstrip().startswith("#include"))
            rest = (ns.get("REM_HEADER", incs).rstrip("\n") + "\n\n" + "\n\n".join(
                b["text"] for b in unassigned) + "\n")
            rest = apply_rename(rest, rename)
            open(src, "w", encoding="utf-8").write(rest)
            print("shrunk", src)
        elif ns.get("REMOVE_SRC", True):
            os.remove(src)
            print("removed", src)


if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "dump":
        cmd_dump(sys.argv[2])
    elif len(sys.argv) >= 3 and sys.argv[1] == "run":
        cmd_run(sys.argv[2], "--dry" in sys.argv)
    else:
        print(__doc__)
        sys.exit(2)
