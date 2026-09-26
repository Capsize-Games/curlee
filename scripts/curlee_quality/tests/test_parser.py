"""The contract parser: signatures, contracts, comments and strings."""
from pathlib import Path

import pytest
from curlee_quality.contracts.parser import (
    mask,
    parse_curlee_file,
    parse_source,
)

WITH = "fn a(x: Int) -> Int [ requires x >= 0; ensures result >= 0; ] {}\n"
WITHOUT = "fn b(x: Int) -> Int { return x; }\n"


def clauses(source: str, index: int = 0) -> list[tuple[str, str]]:
    return [(c.kind, c.text) for c in parse_source(source)[index].clauses]


def test_a_signature_and_contract_across_lines() -> None:
    source = (
        "fn f(a: Int,\n     b: Int) -> Int\n"
        "  [ requires a >= 0;\n    ensures result >= a; ]\n{ return a; }\n"
    )
    assert clauses(source) == [
        ("requires", "a >= 0"),
        ("ensures", "result >= a"),
    ]


def test_nested_brackets_and_array_parameters() -> None:
    source = "fn f(p: &mut [U8; 16], i: Int) [ requires (i + 1) >= 0; ] {}\n"
    assert clauses(source) == [("requires", "(i + 1) >= 0")]


def test_comments_and_strings_do_not_declare_or_close_anything() -> None:
    source = (
        '// fn ghost(x: Int) [ requires true; ] {}\n'
        'fn f() -> Int [ ensures result >= 0; ] { // ] fn g(\n'
        '  let s: Int = "fn h() [ requires true; ]"; return 0; }\n'
    )
    functions = parse_source(source)
    assert [f.name for f in functions] == ["f"]
    assert clauses(source) == [("ensures", "result >= 0")]


def test_a_contract_never_reaches_into_the_next_function() -> None:
    functions = parse_source(WITHOUT + WITH)
    assert [(f.name, f.has_contract) for f in functions] == [
        ("b", False),
        ("a", True),
    ]


def test_extern_and_ghost_declarations_and_array_return_types() -> None:
    source = (
        "extern fn out(a: Int) -> Unit [ fuel 10; ];\n"
        "extern fn in_() -> Int;\n"
        "ghost fn g(x: Int) -> Bool [ ensures result == true; ] { }\n"
        "fn arr() -> [Int; 4] [ ensures a[0] >= 0; ] { }\n"
    )
    found = parse_source(source)
    assert [(f.name, f.is_extern, f.has_contract) for f in found] == [
        ("out", True, True),
        ("in_", True, False),
        ("g", False, True),
        ("arr", False, True),
    ]


def test_line_numbers_and_unknown_clause_kinds() -> None:
    source = "\n\nfn f() [ invariant x; requires y; ] {}\n"
    (func,) = parse_source(source)
    assert func.line == 3
    assert [c.kind for c in func.clauses] == ["requires"]


def test_masking_keeps_every_offset() -> None:
    text = 'a "b" // c\nd'
    assert len(mask(text)) == len(text)
    assert mask(text).count("\n") == 1


def test_an_unclosed_brace_names_the_file(tmp_path: Path) -> None:
    path = tmp_path / "bad.curlee"
    path.write_text("fn f() {\n", encoding="utf-8")
    with pytest.raises(ValueError, match="bad.curlee"):
        parse_curlee_file(path)
