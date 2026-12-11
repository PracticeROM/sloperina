#!/usr/bin/env python3
"""Write lang/template.json: every English string the menu can show, for translating sloperinaGZ.

    python3 tools/lang_template.py [out.json]

Copy the template to sd:/sloperinaGZ/lang/<code>.json (es, fr, de, it, pt, nl, pl, sv, da, no, fi, cs, hu,
tr, ro, ca, id, or custom), set "language" to the language's own name and fill in the translations.
Strings left "" stay English. Keep every %s / %d / %.2f of a string, in the same order: a translation
whose conversions don't match is ignored (app/lang.cpp translate_fmt). The font has ASCII only: accented letters are
shown without the accent; other scripts can't be shown.

The strings are the string literals in src/ (C++ and the generated C) that read as text (lower case words, spaces,
punctuation), not identifiers or the game's names (Weapon_Sword_Kokiri, Dm_SY_BancChangeGo ...). Literals
next to each other are one string, as the compiler joins them (a hint wrapped over two lines); a pooled table
of "name\\0" strings (game/generated/data.c) is cut at each \\0. Placeholders such as {bind_select} are text.
Skipped: what only goes to the log (log_printf, log_raw, a reloader's log), static_assert, preprocessor lines,
and a line marked // not menu text (or /* not menu text */): words looked for in the text, the game's
names, reasons that only go to the log.
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
OUT = ROOT / "lang" / "template.json"
SOURCE_GLOBS = ("**/*.cpp", "**/*.hpp", "game/generated/*.c")

# game_font.cpp: glyph names; lang.cpp: the loader itself; flagnames.c: the game's field names; app/remote*:
# what a script is told (out.txt), the same in every language; host/: the PC preview, not the menu
SKIP_FILES = {"game_font.cpp", "lang.cpp", "lang.hpp", "flagnames.c"}
SKIP_PREFIXES = ("remote",)
SKIP_DIRS = {"host"}
SPEC = re.compile(r"%[-+ #0]*[0-9*]*(?:\.[0-9*]+)?(?:hh|h|ll|l|z)?[a-zA-Z%]")  # a printf conversion
PLACEHOLDER = re.compile(r"\{[a-z0-9_]+\}")  # {bind_select}: expanded when shown
# a statement that only logs or checks: its strings aren't shown in the menu
NOT_SHOWN = re.compile(r"\b(?:log_printf|log_raw|static_assert|__asm__(?:\s+volatile)?)\s*\(|->log\s*\(")
NOT_TEXT = ("/* not menu text */", "// not menu text")
ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "0": "\0", "\\": "\\", '"': '"', "'": "'", "?": "?",
           "a": "\a", "b": "\b", "f": "\f", "v": "\v"}


def is_text(text):
    """Does a string literal read as menu text, rather than an identifier, a path or a format alone?"""
    if not text or not re.search(r"[a-z]{2}", SPEC.sub("", PLACEHOLDER.sub("", text))):  # words, not %s / %d
        return False
    if "_" in PLACEHOLDER.sub("", text):  # an identifier
        return False
    if re.fullmatch(r"[a-z]+(?:/[a-z]+)+", text):  # words joined by '/' ("import/export"), not a path
        return True
    if " " not in text and ("/" in text or text.startswith("%")):  # a path, or a bare format
        return False
    if re.fullmatch(r"[A-Za-z0-9]+", text) and re.search(r"[A-Z]", text) and re.search(r"[a-z]", text):
        return False  # CamelCase: an identifier
    if re.search(r"[A-Z][a-z]+[A-Z]", text):
        return False
    if ":/" in text or text.endswith((".json", ".ini", ".c", ".h", ".cpp", ".hpp")):
        return False
    if " " not in text and re.fullmatch(r"[\w.-]+\.[a-z]+", text):  # a file name
        return False
    return bool(re.fullmatch(r"[ -~]+", text))  # printable: no raw bytes


def decode(body):
    """A C string literal's contents, its escapes decoded."""
    out, i = [], 0
    while i < len(body):
        c = body[i]
        if c != "\\" or i + 1 == len(body):
            out.append(c)
            i += 1
            continue
        e = body[i + 1]
        if e == "x":
            m = re.match(r"[0-9a-fA-F]+", body[i + 2:])
            out.append(chr(int(m.group(0), 16) & 0xFF) if m else "x")
            i += 2 + (len(m.group(0)) if m else 0)
        elif e in "01234567":
            m = re.match(r"[0-7]{1,3}", body[i + 1:])
            out.append(chr(int(m.group(0), 8)))
            i += 1 + len(m.group(0))
        else:
            out.append(ESCAPES.get(e, e))
            i += 2
    return "".join(out)


def literal_runs(code):
    """Each run of adjacent string literals (only white space between): its joined contents, and the
    code of its statement before it."""
    runs, context, run, i, n = [], [], None, 0, len(code)
    line_start = True
    while i < n:
        c = code[i]
        if code.startswith("//", i):
            i = code.find("\n", i)
            i = n if i < 0 else i
            continue
        if code.startswith("/*", i):
            i = code.find("*/", i + 2)
            i = n if i < 0 else i + 2
            continue
        if c == "#" and line_start:  # a preprocessor line (#include "...")
            while i < n and (code[i] != "\n" or code[i - 1] == "\\"):
                i += 1
            continue
        if c == '"' and (i == 0 or code[i - 1] != "R"):
            j = i + 1
            while j < n and code[j] != '"':
                j += 2 if code[j] == "\\" else 1
            text = decode(code[i + 1:j])
            if run is None:
                run = [text, "".join(context)]
            else:
                run[0] += text
            i = j + 1
            line_start = False
            continue
        if c == "'" and not (i and code[i - 1].isalnum()):  # a character (not a digit separator)
            j = i + 1
            while j < n and code[j] != "'":
                j += 2 if code[j] == "\\" else 1
            c, i = "0", j + 1
        else:
            i += 1
        if not c.isspace() and run is not None:
            runs.append(tuple(run))
            run = None
        if c in ";{}":
            context = []
        else:
            context.append(c)
        if c == "\n":
            line_start = True
        elif not c.isspace():
            line_start = False
    if run is not None:
        runs.append(tuple(run))
    return runs


def main():
    found = {}  # string -> the first file it was found in
    paths = sorted({p for g in SOURCE_GLOBS for p in SRC.glob(g)})
    for path in paths:
        if (path.name in SKIP_FILES or path.name.startswith(SKIP_PREFIXES)
                or SKIP_DIRS.intersection(path.relative_to(SRC).parts)):
            continue
        code = path.read_text(encoding="utf-8", errors="replace")
        code = "\n".join(line for line in code.splitlines() if not any(m in line for m in NOT_TEXT))
        for text, context in literal_runs(code):
            if NOT_SHOWN.search(context):
                continue
            for piece in text.split("\0"):  # a pooled table: one string after another
                if is_text(piece):
                    found.setdefault(piece, path.name)
    template = {"language": "the language's own name", "strings": {text: "" for text in sorted(found)}}
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else OUT
    out.parent.mkdir(exist_ok=True)
    out.write_text(json.dumps(template, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"{out}: {len(found)} strings", file=sys.stderr)


if __name__ == "__main__":
    main()
