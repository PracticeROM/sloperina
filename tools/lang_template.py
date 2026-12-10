#!/usr/bin/env python3
"""Write lang/template.json: every English string the menu can show, for translating sloperinaGZ.

    python3 tools/lang_template.py [out.json]

Copy the template to sd:/sloperinaGZ/lang/<code>.json (es, fr, de, it, pt, nl, pl, sv, da, no, fi, cs, hu,
tr, ro, ca, id, or custom), set "language" to the language's own name and fill in the translations.
Strings left "" stay English. Keep every %s / %d / %.2f of a string, in the same order: a translation
whose conversions don't match is ignored (app/lang.cpp translate_fmt). The font has ASCII only: accented letters are
shown without the accent; other scripts can't be shown.

The strings are the string literals in src/ (C++ and the generated C) that read as text (lower case words, spaces,
punctuation), not identifiers or the game's names (Weapon_Sword_Kokiri, Dm_SY_BancChangeGo ...). A line
marked /* not menu text */ is skipped: reasons that only go to the log, words looked for in the text.
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
OUT = ROOT / "lang" / "template.json"
SOURCE_GLOBS = ("**/*.cpp", "**/*.hpp", "game/generated/*.c")

LITERAL = re.compile(r'"((?:[^"\\\n]|\\.)*)"')  # a C string literal, with escapes
# game_font.cpp: glyph names; lang.cpp: the loader itself; flagnames.c: the game's field names; remote.cpp:
# what a script is told (out.txt), the same in every language; host/: the PC preview, not the menu
SKIP_FILES = {"game_font.cpp", "lang.cpp", "lang.hpp", "flagnames.c", "remote.cpp", "remote.hpp"}
SKIP_DIRS = {"host"}
SPEC = re.compile(r"%[-+ #0]*[0-9*]*(?:\.[0-9*]+)?(?:hh|h|ll|l|z)?[a-zA-Z%]")  # a printf conversion
SKIP_LINE_STARTS = ("#include", "#pragma", "static_assert", "log_printf", "__asm__")  # not translated
NOT_TEXT = "/* not menu text */"


def is_text(text):
    """Does a string literal read as menu text, rather than an identifier, a path or a format alone?"""
    if not text or not re.search(r"[a-z]{2}", SPEC.sub("", text)):  # words, not just %s / %d
        return False
    if "_" in text or "\\x" in text:  # an identifier, or raw bytes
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
    return bool(re.fullmatch(r"[ -~]+", text))


def is_skipped_line(line):
    return line.lstrip().startswith(SKIP_LINE_STARTS) or "__asm__(" in line or "log_printf(" in line


def main():
    found = {}  # string -> the first file it was found in
    paths = sorted({p for g in SOURCE_GLOBS for p in SRC.glob(g)})
    for path in paths:
        if path.name in SKIP_FILES or SKIP_DIRS.intersection(path.relative_to(SRC).parts):
            continue
        code = path.read_text(encoding="utf-8", errors="replace")
        code = "\n".join(line for line in code.splitlines() if NOT_TEXT not in line)
        code = re.sub(r"/\*.*?\*/", "", code, flags=re.S)  # drop comments
        code = re.sub(r"//[^\n]*", "", code)
        for line in code.splitlines():
            if is_skipped_line(line):
                continue
            for match in LITERAL.finditer(line):
                text = bytes(match.group(1), "utf-8").decode("unicode_escape")
                if is_text(text):
                    found.setdefault(text, path.name)
    template = {"language": "the language's own name", "strings": {text: "" for text in sorted(found)}}
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else OUT
    out.parent.mkdir(exist_ok=True)
    out.write_text(json.dumps(template, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"{out}: {len(found)} strings", file=sys.stderr)


if __name__ == "__main__":
    main()
