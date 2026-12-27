#!/usr/bin/env python3
"""Deterministic `.npy` fixture generator for constant-array ingestion.

Issue #306 track 1 (implemented as issue #311, phase I-A, integer element kinds
only). This script is the *producer-side exporter* of the test plan
(`plans/issues/11-constant-array-ingestion.md` §8 item 1).

Default mode is **stdlib-only** (`struct`), so CI needs no Python packages:
`.github/workflows/ci.yml` installs neither numpy nor PyTorch. `--numpy` mode
additionally cross-checks every *accepted* blob against `numpy.save` and
asserts the two are **byte-identical**, which is how the "export a known array
from Python" step stays honest about real-numpy compatibility without making
numpy a build dependency.

Regenerate (from the repository root):

    python3 scripts/make_npy_fixture.py --write-all
    python3 scripts/make_npy_fixture.py --write-all --numpy   # + byte-identity check

Ordering note: the oversized / shape-mismatch / kind-mismatch fixtures are
written **header-only on purpose**. The reader validates the preamble first, the
ingestion pass compares the declared `[T; N]` (element kind, then shape) and
then enforces the element/byte ceilings *before* the payload length is
verified, so those inputs are rejected without the payload ever being read.
Writing a 1 MiB blob to prove that would be pure repository bloat.
"""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

MAGIC = b"\x93NUMPY"

# descr -> (struct code, item size, signed)
DTYPES: dict[str, tuple[str, int, bool]] = {
    "|u1": ("<B", 1, False),
    "<u2": ("<H", 2, False),
    "<u4": ("<I", 4, False),
    "<u8": ("<Q", 8, False),
    "<i8": ("<q", 8, True),
    # IEEE-754 float kinds (phase I-B); values must be finite (the reader
    # rejects NaN/Inf payloads, so no non-finite fixture is accepted here).
    "<f4": ("<f", 4, False),
    "<f8": ("<d", 8, False),
}

ALIGNMENT = 64


def shape_repr(shape: tuple[int, ...]) -> str:
    """The `repr` NumPy writes into the header for a shape tuple."""
    if not shape:
        return "()"
    if len(shape) == 1:
        return f"({shape[0]},)"
    return "(" + ", ".join(str(dim) for dim in shape) + ")"


def header_bytes(
    descr: str, shape: tuple[int, ...], *, fortran_order: bool = False, eol: bytes = b"\n"
) -> bytes:
    """The `.npy` v1.0 header block: dict text, space padding, terminator.

    The padding makes `10 + len(header)` a multiple of 64, exactly as NumPy's
    `_write_array_header` does. `eol` normally `b"\\n"`; `b"\\r\\n"` injects the
    CRLF-terminated header the strict accepted subset rejects. The dict text is
    `latin-1` encoded so a malformed raw descriptor byte can be injected.
    """
    dict_text = (
        "{'descr': '%s', 'fortran_order': %s, 'shape': %s, }"
        % (descr, "True" if fortran_order else "False", shape_repr(shape))
    )
    total_without_padding = 10 + len(dict_text) + len(eol)
    padding = (ALIGNMENT - total_without_padding % ALIGNMENT) % ALIGNMENT
    header = dict_text.encode("latin-1") + b" " * padding + eol
    if (10 + len(header)) % ALIGNMENT != 0:
        raise AssertionError("header block is not 64-byte aligned")
    return header


def pack_values(descr: str, values: list[int]) -> bytes:
    code, _, _ = DTYPES[descr]
    return b"".join(struct.pack(code, value) for value in values)


def build_npy(
    descr: str,
    shape: tuple[int, ...],
    values: list[int],
    *,
    version: tuple[int, int] = (1, 0),
    fortran_order: bool = False,
    magic: bytes = MAGIC,
    payload: bytes | None = None,
    trailer: bytes = b"",
    eol: bytes = b"\n",
) -> bytes:
    """Assemble a `.npy` file; `payload`/`trailer`/`magic` inject malformations."""
    header = header_bytes(descr, shape, fortran_order=fortran_order, eol=eol)
    body = pack_values(descr, values) if payload is None else payload
    if version == (1, 0):
        prefix = magic + b"\x01\x00" + struct.pack("<H", len(header))
    elif version == (2, 0):
        prefix = magic + b"\x02\x00" + struct.pack("<I", len(header))
    else:
        raise ValueError(f"unsupported fixture version {version}")
    return prefix + header + body + trailer


# --------------------------------------------------------------------------
# The fixtures. `values` is authoritative for every accepted blob; those are
# the ones `--numpy` cross-checks byte-for-byte against `numpy.save`.
# --------------------------------------------------------------------------

ACCEPTED: dict[str, tuple[str, tuple[int, ...], list[int]]] = {
    # The round-trip fixture: values 0..15 (trivially checkable).
    "w_u8_16.npy": ("|u1", (16,), list(range(16))),
    # `<u2` including the max U16.
    "w_u2_4.npy": ("<u2", (4,), [1000, 2000, 30000, 65535]),
    # `<u4` including the max U32.
    "w_u4_8.npy": ("<u4", (8,), [1, 2, 3, 4, 5, 6, 7, 4294967295]),
    # `<u8` at the top of the *accepted* value domain (see the note below):
    # 4294967295 is the largest value the `Int` -> `U64` gate admits
    # (0 <= value < 2^32), so it is also the largest ingestible `U64` element.
    "w_u8_8.npy": ("<u8", (8,), [1, 2, 3, 4, 5, 6, 7, 4294967295]),
    # `<i8` with negative values (two's complement survives the copy).
    "w_i8_4.npy": ("<i8", (4,), [-1, -2, 3, 4]),
    # Rank-2 `|u1`: locks the row-major flattening rule (2 x 8 -> [U8; 16]).
    "m_u8_2x8.npy": ("|u1", (2, 8), list(range(16))),
    # 5000 elements: ingestion is NOT subject to the 4096-element repeat-list
    # cap (`codegen.cpp`), so this blob must load and run.
    "w_u8_5000.npy": ("|u1", (5000,), [i % 256 for i in range(5000)]),
    # 40000 elements: above the VM's u16 constant-index ceiling (32766) but
    # inside the 65536-element ingestion cap, so the VM must report the ceiling
    # rather than silently wrapping the constant index.
    "w_u8_40000.npy": ("|u1", (40000,), [i % 256 for i in range(40000)]),
    # Range-fact fixtures: max element exactly 63 (fits a 64-element index
    # target with no guard) and exactly 64 (does not).
    "w_u8_max63.npy": ("|u1", (8,), [0, 1, 2, 3, 4, 5, 6, 63]),
    "w_u8_max64.npy": ("|u1", (8,), [0, 1, 2, 3, 4, 5, 6, 64]),
    # `<f4` finite values, including a negative and -0.0-adjacent small value.
    "w_f4_4.npy": ("<f4", (4,), [0.5, -1.25, 2.0, 0.25]),
    # `<f8` finite values (the R2 example's exact weights).
    "w_f64_4.npy": ("<f8", (4,), [1.5, -0.5, 3.25, 0.0]),
    # Rank-2 `<f8`: row-major flattening to [F64; 4].
    "w_f64_2x2.npy": ("<f8", (2, 2), [1.5, -0.5, 3.25, 0.0]),
}

MALFORMED: dict[str, bytes] = {
    # Magic: first byte 0x93 -> 0x94.
    "bad_magic.npy": build_npy("|u1", (16,), list(range(16)), magic=b"\x94NUMPY"),
    # `.npy` 2.0 (u32 header length) is rejected with a version diagnostic.
    "v2.npy": build_npy("|u1", (16,), list(range(16)), version=(2, 0)),
    # Column-major is rejected outright: a silent misinterpretation would
    # corrupt an entire matrix.
    "fortran.npy": build_npy("|u1", (16,), list(range(16)), fortran_order=True),
    # Rank 3 has no Curlee mapping (only `[T; N]` exists).
    "rank3.npy": build_npy("|u1", (2, 2, 2), list(range(8))),
    # Big-endian: rejected as an unsupported descriptor (never byte-swapped).
    "big_endian.npy": build_npy("|u1", (4,), [1, 2, 3, 4]).replace(b"'|u1'", b"'>u2'"),
    # A CRLF-terminated header is outside the accepted subset (space-padded
    # ASCII terminated by a single `\n`), so it is a hard error.
    "crlf_header.npy": build_npy("|u1", (16,), list(range(16)), eol=b"\r\n"),
    # A raw non-ASCII descriptor (0xff 0xfe) must be escaped, never echoed
    # verbatim, in the diagnostic (header-only).
    "bad_descriptor_bytes.npy": build_npy(
        "|u\xff\xfe", (4,), [0], payload=b"\x00\x00\x00\x00"
    ),
    # Truncated payload: 32768 expected bytes, 32760 present (spec §4.3 example).
    "truncated.npy": build_npy("<u8", (4096,), [0] * 4096, payload=b"\x00" * (32768 - 8)),
    # 128 unexpected trailing bytes.
    "trailing.npy": build_npy("|u1", (16,), list(range(16)), trailer=b"\x00" * 128),
    # Shape mismatch: 65537 elements vs a declared [U8; 65536] (header-only).
    "shape_mismatch.npy": build_npy("|u1", (65537,), [0], payload=b""),
    # Kind mismatch: '<u4' vs a declared [U64; 8] (header-only).
    "kind_mismatch.npy": build_npy("<u4", (8,), [0], payload=b""),
    # Element cap: 131072 > 65536 (131072 payload bytes are inside the byte
    # cap, so this isolates the element cap). Header-only.
    "too_many_elements.npy": build_npy("|u1", (131072,), [0], payload=b""),
    # Byte cap: 131072 x 8 == 1048576 payload bytes > 524288 (spec §4.3
    # example). Header-only.
    "too_many_bytes.npy": build_npy("<u8", (131072,), [0], payload=b""),
    # `[U64; N]` value domain: 2^32 is outside the `Int` -> `U64` gate.
    "u64_over_2_32.npy": build_npy("<u8", (8,), [1, 2, 3, 2**32, 5, 6, 7, 8]),
    # `[U64; N]` value domain: 2^63 is outside the VM's int64 element storage.
    "u64_over_2_63.npy": build_npy("<u8", (8,), [1, 2, 3, 4, 5, 6, 7, 2**63]),
}

# Accepted files whose *leniency* is worth pinning explicitly: the header dict
# ends with `, }`, exactly as NumPy v1.0 (and `header_bytes`) emits. The reader
# TOLERATES the trailing comma by design (see wiki/Modules-and-Imports.md), so
# this blob must ingest cleanly. Kept out of ACCEPTED so the optional `--numpy`
# byte-identity cross-check stays about real dtype/shape coverage.
LENIENT: dict[str, bytes] = {
    "trailing_comma.npy": build_npy("|u1", (8,), list(range(8))),
}

# Duplicated blob copies for the harnesses whose fixtures must sit next to the
# blob (ingestion paths are relative to the declaring source file's directory
# and `..` is rejected by design).
COPIES: dict[str, list[str]] = {
    "w_u8_16.npy": [
        "tests/codegen/ingest_u8_16.npy",
        "tests/run/ingest_u8_16.npy",
    ],
}

DEFAULT_ROOT = Path("tests/fixtures/ingest")


def all_bytes() -> dict[str, bytes]:
    out: dict[str, bytes] = {}
    for name, (descr, shape, values) in ACCEPTED.items():
        out[name] = build_npy(descr, shape, values)
    out.update(LENIENT)
    out.update(MALFORMED)
    return out


def numpy_reference(name: str) -> bytes:
    import io

    import numpy as np  # noqa: PLC0415 - optional dependency by design

    descr, shape, values = ACCEPTED[name]
    array = np.array(values, dtype=descr).reshape(shape)
    # `order="C"` is the only accepted order.
    buffer = io.BytesIO()
    np.save(buffer, array, allow_pickle=False)
    return buffer.getvalue()


def write_all(root: Path, check_numpy: bool) -> int:
    blobs = all_bytes()

    if check_numpy:
        try:
            import numpy  # noqa: F401,PLC0415 - presence probe only
        except ImportError:
            print("numpy is not available; skipping the byte-identity cross-check", file=sys.stderr)
            return 3
        for name in sorted(ACCEPTED):
            expected = numpy_reference(name)
            if blobs[name] != expected:
                print(
                    f"BYTE-IDENTITY FAILURE: {name} differs from numpy.save\n"
                    f"  stdlib: {blobs[name][:80]!r}\n"
                    f"  numpy : {expected[:80]!r}",
                    file=sys.stderr,
                )
                return 1
        print(f"numpy cross-check OK: {len(ACCEPTED)} accepted blobs are byte-identical")

    root.mkdir(parents=True, exist_ok=True)
    for name, data in sorted(blobs.items()):
        (root / name).write_bytes(data)

    for name, destinations in sorted(COPIES.items()):
        for destination in destinations:
            path = Path(destination)
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(blobs[name])

    print(f"wrote {len(blobs)} blobs to {root} (and {sum(map(len, COPIES.values()))} copies)")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--write-all", action="store_true", help="write every fixture")
    parser.add_argument(
        "--numpy",
        action="store_true",
        help="assert stdlib output is byte-identical to numpy.save (needs numpy)",
    )
    parser.add_argument("--root", default=str(DEFAULT_ROOT), help="canonical fixture directory")
    parser.add_argument("--out", help="write a single --fixture to this path instead")
    parser.add_argument("--fixture", help="fixture name for --out (see --list)")
    parser.add_argument("--list", action="store_true", help="list fixture names and exit")
    args = parser.parse_args(argv)

    if args.list:
        for name in sorted(all_bytes()):
            print(name)
        return 0

    if args.out:
        if not args.fixture:
            parser.error("--out requires --fixture NAME")
        blobs = all_bytes()
        if args.fixture not in blobs:
            parser.error(f"unknown fixture '{args.fixture}'")
        if args.numpy and args.fixture in ACCEPTED:
            if blobs[args.fixture] != numpy_reference(args.fixture):
                print(f"BYTE-IDENTITY FAILURE: {args.fixture}", file=sys.stderr)
                return 1
        Path(args.out).parent.mkdir(parents=True, exist_ok=True)
        Path(args.out).write_bytes(blobs[args.fixture])
        print(f"wrote {args.out}")
        return 0

    if args.write_all:
        return write_all(Path(args.root), args.numpy)

    parser.print_help()
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
