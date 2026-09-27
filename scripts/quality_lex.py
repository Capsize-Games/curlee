#!/usr/bin/env python3
"""Length-preserving C++ code mask for the size auditor.

`code_mask` blanks every character that is not code -- line/block
comments, string literals, character literals and raw string literals --
replacing it with a space while keeping the newline structure and the
total length unchanged. The auditor counts braces, finds function and
class boundaries and estimates complexity on this mask, so a `{` or `}`
inside a literal or a comment can no longer unbalance the scan.
"""
from __future__ import annotations

_HEX_DIGITS = "0123456789abcdefABCDEF"
_MAX_RAW_DELIM = 16


def _is_digit_separator(text: str, i: int) -> bool:
    """True for a C++14 digit separator `'` (e.g. 1'000'000)."""
    if i == 0 or i + 1 >= len(text):
        return False
    return text[i - 1] in _HEX_DIGITS and text[i + 1] in _HEX_DIGITS


def _line_comment_end(text: str, i: int) -> int:
    """Index of the newline (or EOF) ending a `//` comment at text[i]."""
    n = len(text)
    j = i + 2
    while j < n:
        if text[j] == "\\":
            k = j + 1
            if k < n and text[k] == "\r":
                k += 1
            if k < n and text[k] == "\n":
                j = k + 1
                continue
        if text[j] == "\n":
            return j
        j += 1
    return n


def _quoted_end(text: str, i: int) -> int:
    """Index past a string/char literal whose opening quote is text[i]."""
    quote = text[i]
    n = len(text)
    j = i + 1
    while j < n:
        if text[j] == "\\":
            j += 2
            continue
        if text[j] == quote:
            return j + 1
        j += 1
    return n


def _is_raw_start(text: str, i: int) -> bool:
    """True when text[i] begins a C++ raw string literal `R"delim("`."""
    return text[i] == "R" and i + 1 < len(text) and text[i + 1] == '"'


def _raw_end(text: str, i: int) -> int:
    """Index past a raw string; an inner `)` never ends it early."""
    n = len(text)
    delim_start = i + 2
    paren = delim_start
    while paren < n:
        ch = text[paren]
        if ch == "(":
            break
        if ch in "()\\ \t\r\n" or paren - delim_start > _MAX_RAW_DELIM:
            return i + 2
        paren += 1
    if paren >= n:
        return n
    delim = text[delim_start:paren]
    terminator = ")" + delim + '"'
    end = text.find(terminator, paren + 1)
    return n if end == -1 else end + len(terminator)


def _blank(out: list[str], text: str, start: int, end: int) -> None:
    """Replace text[start:end] with spaces, preserving whitespace."""
    for k in range(start, end):
        if not text[k].isspace():
            out[k] = " "


def code_mask(text: str) -> str:
    """Return a same-length copy of text with non-code spans blanked.

    Newlines and other whitespace survive so that `code_mask(text)
    .splitlines()` aligns one-to-one with `text.splitlines()`; every
    reported line number still points at the real source line.
    """
    out = list(text)
    n = len(text)
    i = 0
    while i < n:
        ch = text[i]
        if text.startswith("//", i):
            end = _line_comment_end(text, i)
        elif text.startswith("/*", i):
            close = text.find("*/", i + 2)
            end = n if close == -1 else close + 2
        elif ch == '"':
            end = _quoted_end(text, i)
        elif ch == "'" and not _is_digit_separator(text, i):
            end = _quoted_end(text, i)
        elif _is_raw_start(text, i):
            end = _raw_end(text, i)
        else:
            i += 1
            continue
        _blank(out, text, i, end)
        i = end
    return "".join(out)
