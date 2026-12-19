#!/usr/bin/env python3
"""Write lang/template.json: every English text the module looks up in a translation, for translating
sloperinaGZ.

    python3 tools/lang_template.py [out.json] [--why]

Copy the template to sd:/sloperinaGZ/lang/<code>.json (es, fr, de, it, pt, nl, pl, sv, da, no, fi, cs, hu,
tr, ro, ca, id, or custom), set "language" to the language's own name and fill in the translations.
Strings left "" stay English. Keep every %s / %d / %.2f of a string, in the same order: a translation
whose conversions don't match is ignored (app/lang.cpp translate_fmt). The font has ASCII only: accented
letters are shown without the accent; other scripts can't be shown.

A text is listed when it can reach a lookup. The tool reads every string literal in src/ (C++ and the
generated C; literals next to each other are one string, as the compiler joins them; a pooled table of
"name\\0" strings is cut at each \\0) and follows where it goes:
  - into a lookup: app::tr, trf (its format), translate / translate_fmt, the notices (post_notice,
    post_noticef's format) and the GPU menu's words (ui_tr);
  - into an object's field (a menu item's label or hint, which the menu looks up when it draws it), or
    out through a pointer: kept, so listed;
  - into a function of the tree: followed into it, through its parameter (one that can hold a text:
    std::string_view, const char*, FixedString, auto, a pack);
  - into a variable or a table (a local, a member, a file's or a header's constant), or returned:
    followed to where it's read; a range-for follows its loop variable;
  - into a call this can't follow (a function pointer, a library type's method): kept, so listed.
Not listed: what goes only to the log or to a file (it reaches no lookup), a C library function
(lib/imports.txt: snprintf's format and values are formatted, not looked up), a text compared or looked
for (==, iequals, starts_with ...), what a remote-control script is told (app/remote*, functions named
remote_*: the same in every language), a template argument (a path's name), static_assert and asm, a
text's characters or length, a piece of a text made at run time (its brackets don't pair up), and a
literal on a line marked // not menu text (or /* not menu text */). A literal reads as text if it has
lower-case words and only printable ASCII: with a space in it, it's prose; a single word is left out if
it's an identifier (an '_', a capital: the game's names), a path, a mount ("sd:"), a file name or a
format alone. Placeholders such as {bind_select} are text.

--why prints each literal left out, with where it is and why, to stderr.

A file this can't parse (a bracket that doesn't pair up, a literal or comment that doesn't end, a raw
literal's delimiter it can't read) ends the run with the file and line and exit status 1; no template is
written. So does a text in a file or function left out by its name (SKIP_FILES, a file named remote*, a
function named remote_*) that is passed to a lookup, or to a function of the tree that looks it up: such a
text would be looked up but not listed.
"""
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src"
OUT = ROOT / "lang" / "template.json"
SOURCE_GLOBS = ("**/*.cpp", "**/*.hpp", "game/generated/*.c")
SKIP_DIRS = {"host"}  # the PC preview, not the module
# game_font.cpp: glyph names; lang.*: the loader itself; flagnames.c: the game's field names
SKIP_FILES = {"game_font.cpp", "lang.cpp", "lang.hpp", "flagnames.c"}
REMOTE_PREFIX = "remote"  # app/remote*.cpp and functions remote_*: what a script is told
NOT_TEXT = ("/* not menu text */", "// not menu text")
LIBC = set((ROOT / "lib" / "imports.txt").read_text(encoding="utf-8").split())

# The lookups, and which argument each looks up.
LOOKUPS = {"tr": 0, "trf": 1, "translate": 0, "translate_fmt": 0, "post_notice": 0, "post_noticef": 0, "ui_tr": 0}
ASSIGNING = ("store", "exchange")  # std::atomic's: an assignment to the object they're called on
NOT_A_CALL = {"string_view", "data", "c_str", "view", "to_array"}  # a conversion: the value goes on past it
LOG = {"log", "log_raw", "log_printf"}  # the log (platform/log.hpp, and a test seam's ops->log): read by no lookup
SCRIPT_ONLY = {"feature_verb"}  # a remote verb's name and its docs/REMOTE.md text: English, read by no lookup
PAIRS = {"(": ")", "[": "]", "{": "}"}
ASM = {"static_assert", "__asm__", "asm", "volatile"}
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "alignof", "decltype", "noexcept", "catch",
            "static_assert", "co_return", "case", "else", "do", "new", "delete", "throw", "operator"}

SPEC = re.compile(r"%[-+ #0]*[0-9*]*(?:\.[0-9*]+)?(?:hh|h|ll|l|z)?[a-zA-Z%]")  # a printf conversion
PLACEHOLDER = re.compile(r"\{[a-z0-9_]+\}")  # {bind_select}: expanded when shown
IDENT = re.compile(r"[A-Za-z_]\w*")
# between a parameter list's ')' and a body's '{'
QUALIFIERS = re.compile(r"(?:\s|noexcept|const|override|final|mutable|constexpr|&|->\s*[\w:<>,\s*&]+)*")
PREFIXES = ("L", "u", "U", "u8")  # a string literal's encoding
RAW_PREFIXES = tuple(p + "R" for p in ("",) + PREFIXES)
ESCAPES = {"n": "\n", "t": "\t", "r": "\r", "0": "\0", "\\": "\\", '"': '"', "'": "'", "?": "?",
           "a": "\a", "b": "\b", "f": "\f", "v": "\v"}


class ParseError(Exception):
    """A place in a file this can't follow: the run ends there."""

    def __init__(self, path, line, message):
        super().__init__(f"{path}:{line}: {message}")


def line_of(code, pos):
    return code.count("\n", 0, pos) + 1


def is_text(text):
    """Does a string literal read as text, rather than an identifier, a path or a format alone? A text
    with a space in it is prose, though it names a file or an actor in it."""
    words = SPEC.sub("", PLACEHOLDER.sub("", text))
    if not text or not re.search(r"[a-z]{2}", words) or not re.fullmatch(r"[ -~]+", text):
        return False
    if " " in text.strip():
        return True
    if re.fullmatch(r"[a-z]+(?:/[a-z]+)+", text):  # words joined by '/' ("import/export"), not a path
        return True
    if "_" in words or "/" in text or text.startswith("%") or ":" in text.rstrip(":"):
        return False  # an identifier, a path, a format alone, a mount ("sd:")
    if re.search(r"[A-Z]", text):  # one word with a capital: the game's name for something
        return False
    return re.fullmatch(r"[\w-]*\.[\w.]+", text) is None  # not a file name or an extension


def brackets_pair(text):
    """Do the text's brackets pair up? A piece of a text made at run time ("missed (at y ") doesn't."""
    depth = {"(": 0, "[": 0}
    for c in text:
        if c in "([":
            depth[c] += 1
        elif c in ")]":
            depth["(" if c == ")" else "["] -= 1
            if min(depth.values()) < 0:
                return False
    return not any(depth.values())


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


def blank_code(code, path="<code>"):
    """The code with comments, preprocessor lines and the insides of string and character literals blanked
    (its length and lines kept; a literal's encoding prefix too), and each string literal's (start, end,
    decoded text), start at its opening quote. A raw literal (R"delim(...)delim") is read as written. A
    comment or literal that doesn't end, or a raw literal's delimiter that isn't one, raises ParseError."""
    out = list(code)
    literals = []
    i, n, line_start = 0, len(code), True

    def blank(a, b, fill=" "):
        for k in range(a, b):
            if out[k] != "\n":
                out[k] = fill

    while i < n:
        c = code[i]
        if code.startswith("//", i):
            j = code.find("\n", i)
            j = n if j < 0 else j
            blank(i, j)
            i = j
            continue
        if code.startswith("/*", i):
            j = code.find("*/", i + 2)
            if j < 0:
                raise ParseError(path, line_of(code, i), "a comment that doesn't end")
            j += 2
            blank(i, j)
            i = j
            continue
        if c == "#" and line_start:  # a preprocessor line (#include "...")
            j = i
            while j < n and (code[j] != "\n" or code[j - 1] == "\\"):
                j += 1
            blank(i, j)
            i = j
            continue
        if c == '"':
            k = i
            while k and (code[k - 1].isalnum() or code[k - 1] == "_"):
                k -= 1
            prefix = code[k:i]
            if prefix in RAW_PREFIXES:
                m = re.match(r'"([^()\\\s"]{0,16})\(', code[i:i + 19])
                if not m:
                    raise ParseError(path, line_of(code, i), "a raw string literal whose delimiter can't be read")
                close = code.find(")" + m.group(1) + '"', i + m.end())
                if close < 0:
                    raise ParseError(path, line_of(code, i), "a raw string literal that doesn't end")
                j = close + len(m.group(1)) + 1
                literals.append((i, j + 1, code[i + m.end():close]))
                blank(k, i)
                blank(i + 1, j, "s")
                i = j + 1
                line_start = False
                continue
            if prefix in PREFIXES:
                blank(k, i)
            j = i + 1
            while j < n and code[j] != '"' and code[j] != "\n":
                j += 2 if code[j] == "\\" else 1
            if j >= n or code[j] != '"':
                raise ParseError(path, line_of(code, i), "a string literal that doesn't end on its line")
            literals.append((i, j + 1, decode(code[i + 1:j])))
            blank(i + 1, j, "s")
            i = j + 1
            line_start = False
            continue
        if c == "'":
            # A digit separator when the word before it is a number (1'000, 0xFF'FF), else a character
            # literal: after an encoding prefix (u8'(' or L'x', the prefix taken with it), a keyword
            # (case'{') or anything else.
            k = i
            while k and (code[k - 1].isalnum() or code[k - 1] in "_'"):
                k -= 1
            if code[k:i][:1].isdigit():
                i += 1
                line_start = False
                continue
            if code[k:i] not in PREFIXES:
                k = i
            j = i + 1
            while j < n and code[j] != "'" and code[j] != "\n":
                j += 2 if code[j] == "\\" else 1
            if j >= n or code[j] != "'":
                raise ParseError(path, line_of(code, i), "a character literal that doesn't end on its line")
            blank(k, j + 1, "0")
            if k == i and i and (code[i - 1].isalnum() or code[i - 1] == "_"):
                out[i] = " "  # case'{' reads as case 00, not as one word
            i = j + 1
            line_start = False
            continue
        if c == "\n":
            line_start = True
        elif not c.isspace():
            line_start = False
        i += 1
    return "".join(out), literals


def prev_token(code, i):
    """The token before code[i]: a word, a two-character operator, or a character."""
    j = i - 1
    while j >= 0 and code[j].isspace():
        j -= 1
    if j < 0:
        return ""
    if code[j].isalnum() or code[j] == "_":
        k = j
        while k >= 0 and (code[k].isalnum() or code[k] == "_"):
            k -= 1
        return code[k + 1:j + 1]
    if j and code[j - 1:j + 1] in ("==", "!=", "<=", ">=", "->", "::", "&&", "||"):
        return code[j - 1:j + 1]
    return code[j]


def next_token(code, i):
    """The two characters after the white space from code[i]."""
    j = i
    while j < len(code) and code[j].isspace():
        j += 1
    return code[j:j + 2]


def closing(code, i):
    """The bracket that closes the one at code[i] (Source._scan has checked that every bracket pairs up)."""
    depth = 0
    for j in range(i, len(code)):
        if code[j] in "([{":
            depth += 1
        elif code[j] in ")]}":
            depth -= 1
            if depth == 0:
                return j
    raise ValueError(f"no bracket closes the one at {i}")


class Bracket:
    """An open bracket: '(' with the call's name and the argument reached, or '{' / '['; `block` for a
    body or a scope (not an initialiser), `func` for a function's body, `decl` for a variable's
    initialiser in parentheses."""
    __slots__ = ("open", "name", "arg", "block", "decl", "start", "func", "sdk")

    def __init__(self, open_, name="", block=False, decl=False, start=0, func=None, arg=0, sdk=False):
        self.open, self.name, self.block, self.decl, self.start, self.func, self.arg, self.sdk = \
            open_, name, block, decl, start, func, arg, sdk

    def copy(self):
        return Bracket(self.open, self.name, self.block, self.decl, self.start, self.func, self.arg, self.sdk)


class Event:
    """A string literal ("lit", its decoded text) or a word ("id"), at code[pos:end], in `chain` (its
    brackets, innermost first) and the function `func`."""
    __slots__ = ("kind", "pos", "end", "chain", "func", "text")

    def __init__(self, kind, pos, end, chain, func, text):
        self.kind, self.pos, self.end, self.chain, self.func, self.text = kind, pos, end, chain, func, text


class Source:
    """One file: its functions (name -> [[parameters, body start, body end]]) and its events."""

    def __init__(self, path):
        self.path = path
        self.code = path.read_text(encoding="utf-8", errors="replace")
        self.blank, literals = blank_code(self.code, path.relative_to(ROOT))
        self.by_name = path.name in SKIP_FILES or path.name.startswith(REMOTE_PREFIX)  # left out by its name
        self.listed = not (self.by_name or SKIP_DIRS.intersection(path.relative_to(SRC).parts))
        self.funcs = {}
        self.events = []
        self._scan({start: (end, text) for start, end, text in literals})

    def line(self, pos):
        return line_of(self.code, pos)

    def _scan(self, literal_end):
        code = self.blank
        stack = []
        last_close = None  # the last '(' closed, and the index after its ')'
        open_bodies = {}  # a function body's '{' -> its funcs entry
        i, n = 0, len(code)

        def func_of():
            return next((b.func for b in reversed(stack) if b.func), "")

        def chain():
            return [b.copy() for b in reversed(stack)]

        while i < n:
            c = code[i]
            if i in literal_end:  # a literal, joined with those right after it
                parts, j, end = [], i, i
                while j in literal_end:
                    end, text = literal_end[j]
                    parts.append(text)
                    k = end
                    while k < n and code[k].isspace():
                        k += 1
                    j = k
                self.events.append(Event("lit", i, end, chain(), func_of(), "".join(parts)))
                i = end
                continue
            if c.isalpha() or c == "_":
                m = IDENT.match(code, i)
                self.events.append(Event("id", i, m.end(), chain(), func_of(), m.group(0)))
                i = m.end()
                continue
            if c in "([{":
                b = Bracket(c, start=i)
                if c == "(":
                    window = code[max(0, i - 80):i]
                    m = re.search(r"([A-Za-z_]\w*)\s*(?:<[^<>()]*>\s*)?$", window)
                    if m:
                        b.name = m.group(1)
                        before = prev_token(code, i - (len(window) - m.start(1)))
                        b.decl = b.name not in KEYWORDS and (
                            before == ">" or (IDENT.fullmatch(before) is not None and before not in KEYWORDS))
                        b.sdk = re.search(r"\bnn::[\w:]*$", window[:m.start(1)]) is not None
                elif c == "{":
                    if last_close and QUALIFIERS.fullmatch(code[last_close[1]:i]):
                        b.block = True
                        paren = last_close[0]
                        name = paren.name
                        if not name:  # a lambda given a name: name = [...](...) {
                            lm = re.search(r"([A-Za-z_]\w*)\s*=\s*\[[^\]]*\]\s*$", code[max(0, paren.start - 120):paren.start])
                            name = lm.group(1) if lm else ""
                        if name and name not in KEYWORDS:
                            b.func = name
                            entry = [self._params(paren.start + 1, last_close[1] - 1), i, n]
                            self.funcs.setdefault(name, []).append(entry)
                            open_bodies[i] = entry
                    in_initialiser = stack and (stack[-1].open in "([" or not stack[-1].block)
                    if not b.block and not in_initialiser:
                        before = prev_token(code, i)
                        b.block = before in ("", ";", "{", "}", ":", "else", "do", "try") or (
                            IDENT.fullmatch(before) is not None
                            and re.search(r"\b(?:namespace|struct|class|union|enum)\b[^;{}()]*$", code[max(0, i - 200):i]) is not None)
                stack.append(b)
                i += 1
                continue
            if c in ")]}":
                if not stack:
                    raise ParseError(self.path.relative_to(ROOT), self.line(i), f"a '{c}' that closes nothing")
                b = stack.pop()
                if PAIRS[b.open] != c:
                    raise ParseError(self.path.relative_to(ROOT), self.line(i),
                                     f"a '{c}' that closes the '{b.open}' of line {self.line(b.start)}")
                if c == ")":
                    last_close = (b, i + 1)
                elif b.start in open_bodies:
                    open_bodies.pop(b.start)[2] = i
                i += 1
                continue
            if c == "," and stack:
                stack[-1].arg += 1
            i += 1
        if stack:
            raise ParseError(self.path.relative_to(ROOT), self.line(stack[-1].start),
                             f"a '{stack[-1].open}' that nothing closes")

    def _params(self, start, end):
        """A parameter list: each one's name (None for one that can't hold a text), whether it's a pack, and
        "&" for a reference, "*" for a pointer."""
        params, depth, cur = [], 0, ""
        for ch in self.blank[start:end] + ",":
            if ch in "(<[{":
                depth += 1
            elif ch in ")>]}":
                depth -= 1
            if ch == "," and depth == 0:
                decl = cur.split("=")[0]
                names = IDENT.findall(decl)
                pack = "..." in decl
                text = pack or re.search(r"string_view|\bFixedString\b|\bauto\b|\bchar\s*(?:const\s*)?\*", decl) is not None
                kind = "&" if re.search(r"&\s*[A-Za-z_]\w*\s*$", decl) else "*" if "*" in decl else ""
                params.append((names[-1] if names and text else None, pack, kind))
                cur = ""
            else:
                cur += ch
        return params


def carries_text(code, end, indexed_ok):
    """Is a name's text used here, not one of its characters (`indexed_ok`: a table's element is a text)
    or its length?"""
    if not indexed_ok and re.match(r"\s*\[", code[end:end + 4]):
        return False
    return re.match(r"(?:\s*(?:\.|->)\s*\w+)*?\s*(?:\.|->)\s*(?:size|empty|length|starts_with|ends_with|find|front|back)\b",
                    code[end:end + 60]) is None


def is_read(code, ev):
    """Is the name at `ev` read here, rather than written (x = ..., x[] = {...}) or declared (u32 x;, a
    range-for's loop variables, x{...})?"""
    after = re.sub(r"^\s*\[[^\]]*\]", "", code[ev.end:ev.end + 80]).lstrip()
    if (after[:1] == "=" and after[:2] != "==") or after[:1] == "{":
        return False
    before = prev_token(code, ev.pos)
    if after[:1] in (";", ",", ")", "(") and (before in (">", "*", "&") or (IDENT.fullmatch(before) and before not in KEYWORDS)):
        return False  # declared (u32 glyph, other;), or a function declared
    first = ev.chain[0] if ev.chain else None
    if first and first.open == "(" and first.name == "for":
        head = code[ev.end:closing(code, first.start)]
        return re.search(r"(?<!:):(?!:)", head) is None  # (after the ':' is the table read)
    return True


def call_of(chain):
    """The call a value is an argument of, as (name, argument, whether it's the game's SDK's (nn::)), or
    None outside any call."""
    for b in chain:
        if b.block:
            break
        if b.open != "(":
            continue
        if b.sdk:
            return b.name, b.arg, True
        if not b.name or b.name in KEYWORDS or b.decl or b.name[0].isupper() or b.name in NOT_A_CALL:
            continue
        if b.name in ASSIGNING:
            return None
        return b.name, b.arg, b.sdk
    return None


class Tree:
    """Where the tree's values go."""

    def __init__(self, sources):
        self.sources = sources
        self.defs = {}
        for src in sources:
            for name, entries in src.funcs.items():
                self.defs.setdefault(name, []).extend((src, params, s, e) for params, s, e in entries)
        self.memo = {}
        self.fields = {}  # a field's name -> whether a text is kept in it
        self.busy = set()
        self.cycle = False

    def cached(self, key, compute):
        """compute(), remembered. A question met again while it's being answered is "no" for now, and an
        answer that leant on such a "no" isn't remembered."""
        if key in self.memo:
            return self.memo[key]
        if key in self.busy:
            self.cycle = True
            return False
        self.busy.add(key)
        outer, self.cycle = self.cycle, False
        result = compute()
        self.busy.discard(key)
        if result or not self.cycle:
            self.memo[key] = result
        self.cycle = outer or (self.cycle and not result)
        return result

    def reaches(self, name, arg):
        """Does argument `arg` of a call of `name` reach a lookup?"""
        if name in LOOKUPS:
            return LOOKUPS[name] == arg
        if name in LOG or name in SCRIPT_ONLY:
            return False
        return self.cached(("call", name, arg), lambda: self._reaches(name, arg))

    def _reaches(self, name, arg):
        for src, params, start, end in self.defs.get(name, []):
            param = next((p for k, (p, pack, _) in enumerate(params) if k == arg or (pack and k <= arg)), None)
            if not param:
                continue
            for ev in src.events:
                if (ev.kind == "id" and ev.text == param and start < ev.pos < end and is_read(src.blank, ev)
                        and carries_text(src.blank, ev.end, False) and self.flows(src, ev)):
                    return True
        return False

    def flows(self, src, ev, literal=False):
        """Does the value at `ev` reach a lookup, or get kept for one? (`literal`: a literal in a place this
        can't follow is kept.)"""
        code = src.blank
        before, after = prev_token(code, ev.pos), next_token(code, ev.end)
        if before in ("==", "!=") or after in ("==", "!="):
            return False
        if before == "=":
            lhs = code[max(0, ev.pos - 120):ev.pos].rstrip()[:-1].rstrip()
            m = re.search(r"(\.|->)?\s*([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?$", lhs)
            if m and m.group(1):
                return True  # kept in an object's field (a menu item's text, looked up when it's drawn)
            out = self.out_param(src, ev, m.group(2)) if m else None
            if out is not None:
                return self.out_flows(ev.func, out)
            if m:
                return self.name_flows(src, m.group(2), ev)
        call = call_of(ev.chain)
        if call:
            return not call[2] and self.reaches(call[0], call[1])
        first = ev.chain[0] if ev.chain else None
        if before == ":" and first and first.open == "(" and first.name == "for":  # for (x : table)
            head = code[first.start:ev.pos]
            m = re.search(r"\[([^\]]*)\]\s*:\s*$", head) or re.search(r"([A-Za-z_]\w*)\s*:\s*$", head)
            return not m or any(self.name_flows(src, n, ev) for n in IDENT.findall(m.group(1)))
        target = self.target(src, ev)
        if target is None:
            # a condition (if (x), x && y, !x) only tests it; anything else this can't follow keeps it
            tested = (first and first.open == "(" and first.name in ("if", "while", "switch")) or \
                before in ("!", "&&", "||") or after in ("&&", "||") or after[:1] == "?"
            return literal or not tested
        if target == "return":
            return self.returned_flows(ev.func) if ev.func else True
        return self.name_flows(src, target, ev)

    @staticmethod
    def target(src, ev):
        """What a value outside any call initialises or is assigned to: a name, "return", or None."""
        start = ev.pos
        for b in ev.chain:
            if b.block:
                break
            start = b.start
        code = src.blank
        k = start
        while k > 0 and code[k - 1] not in ";{}":
            k -= 1
        statement = " ".join(code[k:start].split())
        m = re.search(r"([A-Za-z_]\w*)\s*(?:\.|->)\s*(?:" + "|".join(ASSIGNING) + r")\s*\($", statement)
        if m:
            return m.group(1)
        if statement.startswith(("return", "case ")):
            return "return"
        eq, depth = None, 0
        for i, ch in enumerate(statement):
            if ch in "([<":
                depth += 1
            elif ch in ")]>" and depth:
                depth -= 1
            elif (ch == "=" and depth == 0 and statement[i - 1:i] not in ("=", "!", "<", ">")
                  and statement[i + 1:i + 2] != "="):
                eq = i
                break
        lhs = re.sub(r"\[[^\]]*\]\s*$", "", (statement[:eq] if eq is not None else statement).strip())
        names = IDENT.findall(lhs)
        if not names or (eq is None and len(names) < 2):  # (a declaration has a type and a name)
            return None
        return names[-1]

    @staticmethod
    def out_param(src, ev, name):
        """The index of the parameter `name` of the function `ev` is in, if it's one that a value goes out
        through (a reference, or a pointer written through), else None."""
        body = next((b for b in ev.chain if b.func), None)
        if body is None:
            return None
        entry = next((e for e in src.funcs.get(body.func, []) if e[1] == body.start), None)
        if entry is None:
            return None
        through = re.search(r"\*\s*$", src.blank[max(0, ev.pos - 120):ev.pos].rstrip()[:-1].rstrip()[:-len(name)])
        for k, (param, _, kind) in enumerate(entry[0]):
            if param == name and (kind == "&" or (kind == "*" and through)):
                return k
        return None

    def out_flows(self, func, arg):
        """Does what `func` writes to its parameter `arg` reach a lookup in its callers?"""
        return self.cached(("out", func, arg), lambda: self._out_flows(func, arg))

    def _out_flows(self, func, arg):
        for src, ev, start, end in self.calls(func):
            args, depth, at = [], 0, start + 1
            for i in range(start + 1, end):
                c = src.blank[i]
                if c in "([{":
                    depth += 1
                elif c in ")]}":
                    depth -= 1
                elif c == "," and depth == 0:
                    args.append((at, i))
                    at = i + 1
            args.append((at, end))
            if arg >= len(args):
                continue
            m = re.fullmatch(r"\s*&?\s*([A-Za-z_]\w*)\s*", src.blank[args[arg][0]:args[arg][1]])
            if not m:
                return True  # somewhere this can't follow: kept
            var = next((v for v in src.events if v.kind == "id" and v.pos == args[arg][0] + m.start(1)), None)
            if var is not None and self.name_flows(src, m.group(1), var):
                return True
        return False

    def calls(self, func):
        """Each call of `func`: its source, its name's event, and its '(' and ')'."""
        for src in self.sources:
            for ev in src.events:
                if ev.kind != "id" or ev.text != func or next_token(src.blank, ev.end)[:1] != "(":
                    continue
                start = src.blank.index("(", ev.end)
                end = closing(src.blank, start)
                before = prev_token(src.blank, ev.pos)
                typed = before in ("*", "&") and IDENT.fullmatch(prev_token(src.blank, src.blank.rindex(before, 0, ev.pos)))
                body = re.match(QUALIFIERS.pattern + r"\{", src.blank[end + 1:end + 200])
                if before == ">" or (IDENT.fullmatch(before) and before not in KEYWORDS) or typed or body:
                    continue  # a declaration or the definition, not a call
                yield src, ev, start, end

    def returned_flows(self, func):
        """Does what `func` returns reach a lookup where it's called?"""
        return self.cached(("return", func), lambda: self._returned_flows(func))

    def _returned_flows(self, func):
        for src, ev, start, end in self.calls(func):
            if self.flows(src, Event("id", ev.pos, end + 1, ev.chain, ev.func, ev.text)):
                return True
        return False

    @staticmethod
    def is_local(src, name, ev):
        """Is `name` declared in the function `ev` is in (a parameter or a variable)?"""
        body = next((b for b in ev.chain if b.func), None)
        if body is None:
            return False
        params = src.blank.rfind("(", 0, body.start)
        text = src.blank[max(0, params - 400):ev.pos]
        return re.search(r"[\w>&*\]]\s+" + re.escape(name) + r"\s*(?:[=;,)({\[\]]|:(?!:)|$)", text) is not None

    def name_flows(self, src, name, ev):
        """Does the variable `name` (as seen from `ev`) reach a lookup where it's read? A local is read in
        its function, a file's own in the file, a header's or a member (name_) anywhere."""
        body = next((b for b in ev.chain if b.func), None) if self.is_local(src, name, ev) else None
        if body:
            end = next((e for _, s, e in src.funcs.get(body.func, []) if s == body.start), len(src.blank))
            scope = [(src, body.start, end)]
            key = ("var", str(src.path), body.start, name)
        elif src.path.suffix == ".hpp" or name.endswith("_"):  # (not where a file has its own of that name)
            own = re.compile(r"\b(?:constexpr|constinit|const|static)\b[^;=(){}]*\b" + re.escape(name) + r"\s*[=\[{]")
            scope = [(s, 0, len(s.blank)) for s in self.sources if s is src or not own.search(s.blank)]
            key = ("var", "", 0, name)
        else:
            scope = [(src, 0, len(src.blank))]
            key = ("var", str(src.path), 0, name)
        return self.cached(key, lambda: self._name_flows(scope, name))

    def _name_flows(self, scope, name):
        read = False
        for src, start, end in scope:
            for ev in src.events:
                if ev.kind != "id" or ev.text != name or not start <= ev.pos < end or not is_read(src.blank, ev):
                    continue
                read = True
                if carries_text(src.blank, ev.end, True) and self.field_text(src, ev) and self.flows(src, ev):
                    return True
        return not read  # read nowhere this can see (in a macro, through offsets): kept

    def field_text(self, src, ev):
        """Can a name read here as name.field (a table's element's field) hold a text? A field that structs
        declare only as a number (u32 glyph, bool on) can't."""
        m = re.match(r"\s*(?:\[[^\]]*\])?\s*(?:\.|->)\s*([A-Za-z_]\w*)\s*(\(?)", src.blank[ev.end:ev.end + 80])
        if not m or m.group(2):
            return True
        field = m.group(1)
        if field not in self.fields:
            types = []
            for other in self.sources:
                for d in other.events:
                    if d.kind != "id" or d.text != field:
                        continue
                    scope = d.chain[0] if d.chain else None
                    if not (scope and scope.open == "{" and re.search(
                            r"\b(?:struct|class|union)\b[^;{}()]*$", other.blank[max(0, scope.start - 200):scope.start])):
                        continue  # not a member of a struct
                    before, after = prev_token(other.blank, d.pos), next_token(other.blank, d.end)
                    if after[:1] in (";", ",", "=", "[", "{") and after != "==" and (
                            before in (">", "*", "&", ",") or (IDENT.fullmatch(before) and before not in KEYWORDS)):
                        k = d.pos
                        while k > 0 and other.blank[k - 1] not in ";{}":
                            k -= 1
                        types.append(other.blank[k:d.pos])
            scalar = re.compile(r"\b(?:[ui](?:8|16|32|64)|usize|uptr|f32|f64|int|unsigned|bool|float|double)\b(?![\s\w:<>]*\*)")
            self.fields[field] = not types or not all(scalar.search(t) for t in types)
        return self.fields[field]

    def looked_up_unlisted(self, src, ev):
        """The call that looks up a text literal left out by its file's or function's name, else None."""
        if not (src.by_name or ev.func.startswith(REMOTE_PREFIX + "_")):
            return None
        if not any(is_text(t) for t in ev.text.split("\0")) or any(b.open == "(" and b.name in ASM for b in ev.chain):
            return None
        call = call_of(ev.chain)
        return call[0] if call and not call[2] and self.reaches(call[0], call[1]) else None

    def verdict(self, src, ev):
        """"" for a literal that's listed, else why it isn't."""
        first = src.code.rfind("\n", 0, ev.pos) + 1
        last = src.code.find("\n", ev.end)
        if any(m in src.code[first:last if last >= 0 else len(src.code)] for m in NOT_TEXT):
            return "marked not menu text"
        if any(b.open == "(" and b.name in ASM for b in ev.chain):
            return "static_assert or asm"
        if ev.func.startswith(REMOTE_PREFIX + "_"):
            return "a remote-control reply"
        before, after = prev_token(src.blank, ev.pos), next_token(src.blank, ev.end)
        if before in ("==", "!=") or after in ("==", "!="):
            return "compared"
        if before == "<" and after[:1] == ">":
            return "a template argument"
        call = call_of(ev.chain)
        if call is None:
            return "" if self.flows(src, ev, literal=True) else "read nowhere it's looked up"
        name, arg, sdk = call
        if sdk:
            return f"nn::{name}(): the game's SDK"
        if name in LOG:
            return "the log"
        if self.reaches(name, arg):
            return ""
        if name in self.defs:
            return f"{name}() doesn't look it up"
        if name in LIBC:
            return f"{name}(): a C library function"
        return ""  # a call this can't follow: kept


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    why = "--why" in sys.argv[1:]
    try:
        sources = [Source(p) for p in sorted({p for g in SOURCE_GLOBS for p in SRC.glob(g)})]
    except ParseError as e:
        sys.exit(f"lang_template: {e}; no template written")
    tree = Tree(sources)
    found = {}  # text -> the file it was first found in
    unlisted = [f"{src.path.relative_to(ROOT)}:{src.line(ev.pos)}: {ev.text!r} is passed to {call}() and looked up, "
                f"but its {'file' if src.by_name else 'function'} is left out of the template"
                for src in sources for ev in src.events if ev.kind == "lit"
                for call in [tree.looked_up_unlisted(src, ev)] if call]
    if unlisted:
        sys.exit("\n".join(f"lang_template: {u}" for u in unlisted) + "\nlang_template: no template written")
    for src in sources:
        if not src.listed:
            continue
        for ev in src.events:
            if ev.kind != "lit":
                continue
            pieces = [t for t in ev.text.split("\0") if is_text(t)]  # a pooled table: one after another
            if not pieces:
                continue
            reason = tree.verdict(src, ev)
            for text in pieces:
                left_out = reason or ("" if brackets_pair(text) else "a piece of a text made at run time")
                if not left_out:
                    found.setdefault(text, src.path.name)
                elif why:
                    print(f"{src.path.relative_to(SRC)}:{src.line(ev.pos)}: {text!r}: {left_out}", file=sys.stderr)
    template = {"language": "the language's own name", "strings": {text: "" for text in sorted(found)}}
    out = Path(args[0]) if args else OUT
    out.parent.mkdir(exist_ok=True)
    out.write_text(json.dumps(template, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"{out}: {len(found)} strings")


if __name__ == "__main__":
    main()
