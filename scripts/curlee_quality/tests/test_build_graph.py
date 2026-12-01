"""Issue #334: the shared compiler builds once per configuration.

Every test executable whose sources sit mostly inside the shared
compiler set must reuse ``curlee_compiler_objects`` instead of
recompiling those translation units. Fuzz targets, the ``curlee_lsp``
product binary and ``*internal*`` unit tests keep their own source
arrangements by design.
"""
import re

from .helpers import REPO_ROOT

OBJECT_LIBRARY = "curlee_compiler_objects"
SHARED_REFERENCE = "${CURLEE_COMPILER_SOURCES}"
MAX_DIRECT_SHARED_SOURCES = 4


def cmake_text() -> str:
    """The top-level build description under test."""
    return (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")


def set_bodies(text: str) -> dict[str, list[str]]:
    """Map each ``set(NAME ...)`` to its raw bodies in file order."""
    bodies: dict[str, list[str]] = {}
    pattern = re.compile(r"set\((CURLEE_[A-Z_]+)(.*?)\)", re.S)
    for match in pattern.finditer(text):
        bodies.setdefault(match.group(1), []).append(match.group(2))
    return bodies


def expand(
    bodies: dict[str, list[str]],
    var: str,
    seen: tuple[str, ...] = (),
) -> frozenset[str]:
    """Transitively expand a ``CURLEE_*`` source list variable."""
    if var in seen:
        raise ValueError(f"variable cycle at {var}")
    candidates = bodies[var]
    body = next((b for b in candidates if "src/" in b), candidates[0])
    found: set[str] = set()
    for token in body.split():
        if token.startswith("${"):
            found |= expand(bodies, token[2:-1], seen + (var,))
        elif token.endswith(".cpp"):
            found.add(token)
    return frozenset(found)


def executables(text: str) -> list[tuple[str, str]]:
    """Yield ``(name, body)`` for every ``add_executable`` block."""
    pattern = re.compile(r"add_executable\((\S+)(.*?)\)", re.S)
    return [(m.group(1), m.group(2)) for m in pattern.finditer(text)]


def is_exempt(name: str) -> bool:
    """Targets that keep a separate source arrangement by design."""
    return (
        "fuzz" in name
        or name == "curlee_lsp"
        or "internal" in name
        or name in TEXTUAL_INCLUDE_TARGETS
    )


TEXTUAL_INCLUDE_TARGETS = frozenset(
    {
        # These test sources textually #include shared implementation
        # files (e.g. ../src/verification/checker.cpp) to test internals.
        # Linking the prebuilt objects as well would duplicate symbols,
        # so they must keep compiling those sources directly.
        "curlee_checker_cluster_cov_tests",
        "curlee_checker_cov3b_tests",
        "curlee_coverage_r6_functions_tests",
        "curlee_coverage_r11_checker_tests",
        "curlee_coverage_r11_compiler_codegen_tests",
        "curlee_coverage_r12_bottom_tests",
        "curlee_coverage_r12_checker_tests",
        "curlee_coverage_r13_bottom_tests",
        "curlee_coverage_r13_middle_tests",
        "curlee_coverage_r13_top_tests",
        "curlee_coverage_r14_top_tests",
        "curlee_coverage_r14b_b_tests",
        "curlee_coverage_r15_tests",
    }
)


def direct_shared_count(
    bodies: dict[str, list[str]],
    shared: frozenset[str],
    body: str,
) -> int:
    """Count body sources that also live in the shared set."""
    count = 0
    tokens = re.findall(r"(?:src/\S+\.cpp|\$\{CURLEE_[A-Z_]+\})", body)
    for token in tokens:
        if token.startswith("${"):
            count += len(expand(bodies, token[2:-1]) & shared)
        elif token in shared:
            count += 1
    return count


def uses_shared_objects(body: str) -> bool:
    """Whether the block links the prebuilt shared implementation."""
    return SHARED_REFERENCE in body


def test_shared_implementation_builds_once_as_object_library() -> None:
    """The shared set compiles once; consumers reference its objects."""
    text = cmake_text()
    assert re.search(
        rf"^add_library\({OBJECT_LIBRARY} OBJECT", text, re.M
    ), "shared compiler object library is missing"
    assert re.search(
        r"^set\(CURLEE_COMPILER_SOURCES "
        r"\$<TARGET_OBJECTS:curlee_compiler_objects>\)",
        text,
        re.M,
    ), "shared list must resolve to the prebuilt objects"


def test_no_target_recompiles_a_large_shared_subset() -> None:
    """Non-exempt targets compile at most a small shared fragment."""
    text = cmake_text()
    bodies = set_bodies(text)
    shared = expand(bodies, "CURLEE_COMPILER_SOURCES")
    assert len(shared) > 30, "shared set failed to expand"
    offenders: list[str] = []
    for name, body in executables(text):
        if is_exempt(name) or uses_shared_objects(body):
            continue
        count = direct_shared_count(bodies, shared, body)
        if count > MAX_DIRECT_SHARED_SOURCES:
            offenders.append(f"{name} recompiles {count} shared files")
    assert offenders == [], "; ".join(offenders)


def test_shared_consumers_link_z3_and_carry_build_info() -> None:
    """Object consumers resolve Z3 and keep the version definitions."""
    text = cmake_text()
    missing: list[str] = []
    for name, body in executables(text):
        if not uses_shared_objects(body):
            continue
        link = re.search(
            rf"^target_link_libraries\({re.escape(name)}[\s)].*?\)",
            text,
            re.M | re.S,
        )
        if link is None or "Z3::Z3" not in link.group(0):
            missing.append(f"{name} lacks its Z3 linkage")
        info = re.search(
            rf"^curlee_add_build_info\({re.escape(name)}\)$", text, re.M
        )
        if info is None:
            missing.append(f"{name} lacks its build info")
    assert missing == [], "; ".join(missing)
