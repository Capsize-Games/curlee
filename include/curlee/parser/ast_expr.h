// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/lexer/token.h>
#include <curlee/source/span.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

/**
 * @file ast_expr.h
 * @brief Expression AST nodes and builtin-name predicates.
 */

namespace curlee::parser
{

/** Forward declaration for expression nodes. */
struct Expr;

/** @brief Integer literal expression. */
struct IntExpr
{
    // The integer literal lexeme (decimal, underscores preserved), or — with
    // `--define` build constants (issue #296) — the constant-folded decimal
    // value of a build-constant reference (a define name substituted in
    // primary-expression position resolves to this). Owning so synthesized
    // values (which do not alias the source buffer) have stable storage.
    std::string lexeme;
};

/**
 * @brief Floating-point literal expression (issue #305). The lexeme is
 * preserved verbatim, like IntExpr's; `FloatExpr` is contextually typed
 * (F32/F64 from the position it appears in, else F64). F1 has no float
 * codegen.
 */
struct FloatExpr
{
    std::string lexeme;
};

/** @brief Boolean literal expression. */
struct BoolExpr
{
    bool value = false;
};

/** @brief String literal expression (lexeme includes quotes). */
struct StringExpr
{
    std::string_view lexeme; // includes quotes, preserves escapes
};

/** @brief Simple name expression (identifier). */
struct NameExpr
{
    std::string_view name;
};

/** @brief Scoped name expression (e.g. module::name). */
struct ScopedNameExpr
{
    std::string_view lhs;
    std::string_view rhs;
};

/** @brief Member access expression (base.member). */
struct MemberExpr
{
    std::unique_ptr<Expr> base;
    std::string_view member;
};

/**
 * @brief Indexed array or slice element read: `arr[i]`.
 *
 * The base must resolve to an array binding or a borrowed slice parameter.
 * The index is a general Int expression; the verifier discharges a bounds
 * obligation (`0 <= i && i < len(arr)`) on every access. Multi-dimensional
 * indexing (`q[i][j]`) is out of the MVP scope and rejected by the type
 * checker.
 */
struct IndexExpr
{
    std::unique_ptr<Expr> base;
    std::unique_ptr<Expr> index;
};

/**
 * @brief Fixed-size array literal: the repeat form `[v; N]`, the ingested
 * form, or the element-wise list form `[e0, e1, ..., eN]`.
 *
 * The repeat form builds an array of length `N` (a compile-time literal)
 * whose every element is `v`. It is only valid as a `let` initializer for a
 * `[T; N]` binding or as a module-level `static`/`const` array initializer.
 *
 * **Ingested form (issue #306 track 1 / #311, phase I-A).** `ingest("p.npy")`
 * is legal only as a module-level `static` array initializer. The parser
 * produces this node with `is_ingest == true`, `ingest_path` holding the
 * literal path and a placeholder `"0"` repeat value, so the existing
 * type-checker adaptation (`[v; N]` with an Int literal `v` adapts to any
 * unsigned array element kind) accepts the declared element type as
 * authoritative. The resolver-level ingestion pass then reads and validates
 * the blob and fills `ingest_elements` and `count_lexeme` — replacing the
 * placeholder. No partial ingest: the pass either fills the node completely
 * or the compilation fails.
 *
 * **List form.** `[e0, e1, ..., eN]` (`is_list == true`, elements in
 * `list_elements`, one per slot): legal as a `let` initializer or a
 * module-level `static`/`const` array initializer. A `let` element may be
 * any expression; a `static`/`const` element must be a compile-time
 * constant (enforced downstream, not by the parser). The literal's length
 * must equal the declared array length exactly — no repeat/fill semantics.
 */
struct ArrayLiteralExpr
{
    std::unique_ptr<Expr> value;
    // The count as a decimal string: the source literal lexeme, or — with
    // `--define` build constants (issue #296) — the constant-folded value of
    // an expression over build constants and literals (e.g. `[0; W * H]`
    // folds to `"16384"`). Owning, like IntExpr::lexeme, because synthesized
    // folded values do not alias the source buffer. Unused (empty) for the
    // list form, whose length is `list_elements.size()`.
    std::string count_lexeme;

    // True for the `ingest("…")` form (issue #311). The parser sets this and
    // `ingest_path`; the ingestion pass fills `ingest_elements` (and rewrites
    // `count_lexeme` to the declared length) or fails the compilation.
    bool is_ingest = false;
    // The literal path as written in the source (surrounding quotes removed),
    // resolved relative to the declaring source file's directory.
    std::string ingest_path;
    // The ingested payload, one entry per element, in row-major order. Each
    // entry is a raw little-endian bit pattern in the low bits of the value:
    // an unsigned magnitude for `|u1`/`<u2`/`<u4`/`<u8`, and a two's
    // complement `int64_t` bit pattern for `<i8` (which is why the emitters
    // reinterpret rather than reformat). Empty when `is_ingest` is false.
    std::vector<std::uint64_t> ingest_elements;

    // True for the element-wise list form `[e0, e1, ..., eN]`. Mutually
    // exclusive with `is_ingest` and with the repeat form (`value` is null
    // and `count_lexeme` is empty when this is set).
    bool is_list = false;
    // One expression per element, in source order. Empty unless `is_list`.
    std::vector<Expr> list_elements;
};

/** @brief Unary expression (e.g. `-x`). */
struct UnaryExpr
{
    curlee::lexer::TokenKind op;
    std::unique_ptr<Expr> rhs;
};

/** @brief Binary expression (e.g. `a + b`). */
struct BinaryExpr
{
    curlee::lexer::TokenKind op;
    std::unique_ptr<Expr> lhs;
    std::unique_ptr<Expr> rhs;
};

/** @brief Function call expression. */
struct CallExpr
{
    std::unique_ptr<Expr> callee;
    std::vector<Expr> args;
};

/** @brief Field in a struct literal with source span. */
struct StructLiteralExprField
{
    curlee::source::Span span;
    std::string_view name;
    std::unique_ptr<Expr> value;
};

/** @brief Struct literal expression (e.g. `T { a: 1 }`). */
struct StructLiteralExpr
{
    std::string_view type_name;
    std::vector<StructLiteralExprField> fields;
};

/** @brief Parenthesized or grouped expression. */
struct GroupExpr
{
    std::unique_ptr<Expr> inner;
};

/** @brief Physical memory address literal expression: `phys<U>(literal)`. */
struct PhysExpr
{
    // Element kind as spelled in source (e.g. "U32").
    std::string_view element_kind;
    // The address literal lexeme (decimal or hex, underscores preserved).
    std::string_view lexeme;
};

/** @brief Typed physical memory read: `phys_value.read()`. */
struct PhysReadExpr
{
    std::unique_ptr<Expr> base;
};

/** @brief Typed physical memory write: `phys_value.write(v)`. */
struct PhysWriteExpr
{
    std::unique_ptr<Expr> base;
    std::unique_ptr<Expr> value;
};

/**
 * @brief x86 port I/O builtin: `port_inb(0x3FD)`, `port_outb(0x3F8, v)`.
 *
 * The port argument is a general Int expression (issue #276): a compile-time
 * constant literal (hex or decimal, underscores preserved), a `let`-bound
 * base, or a `let`-bound base plus a constant offset (the virtio_net.c
 * pattern). Constant ports lower/emit exactly as before; runtime ports are
 * lowered as an opaque extra argument to the uninterpreted read/write
 * functions and emitted with the port in the DX register (the `Nd` asm
 * constraint falls back to DX for non-immediates). The optional value
 * expression (out* variants only) may be any expression of the matching
 * width, mirroring `PhysWriteExpr`. Reads (`port_in*`) are trusted/opaque to
 * the verifier, exactly like `Phys<T>` reads: no axioms constrain the
 * returned value.
 */
struct PortIOExpr
{
    // Builtin name as spelled in source (port_inb/port_outb/port_inw/
    // port_outw/port_inl/port_outl).
    std::string_view op;
    // The port expression: a constant literal IntExpr or a runtime Int
    // expression (let-bound base, optional constant offset).
    std::unique_ptr<Expr> port;
    // The value expression for out* variants; null for in* variants.
    std::unique_ptr<Expr> value;
};

/**
 * @brief True if `name` is an x86 port I/O builtin (`port_inb`/`port_outb`/
 * `port_inw`/`port_outw`/`port_inl`/`port_outl`). // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 *
 * Single source of truth for the port I/O builtin surface,
 * shared by parser, resolver, the type checker, verifier, // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * codegen and VM emitter.
 */
[[nodiscard]] inline bool is_port_io_builtin_name(std::string_view name)
{
    return name == "port_inb" || name == "port_outb" || name == "port_inw" ||
           name == "port_outw" || name == "port_inl" || name == "port_outl";
}

/**
 * @brief Runtime-address physical memory read builtin: `phys_read_u8(addr)`,
 * `phys_read_u16(addr)`, `phys_read_u32(addr)`, `phys_read_u64(addr)`.
 *
 * Unlike `Phys<T>` (whose address must be a compile-time literal), the
 * address is a general Int/U64 expression (issue #279): a runtime value such
 * as the multiboot2 info base the 32-bit boot stub captures into a global
 * (`mb2_info_addr`), possibly plus a mutable byte cursor advanced by
 * assignment (#268). The read is trusted/opaque to the verifier exactly like
 * `Phys<T>.read()` and `port_in*`: no axioms constrain the returned value.
 */
struct RuntimePhysReadExpr
{
    // Builtin name as spelled in source (phys_read_u8/.../phys_read_u64).
    std::string_view op;
    // The address expression: a general Int/U64 expression (runtime allowed).
    std::unique_ptr<Expr> addr;
};

/**
 * @brief True if `name` is a runtime-address physical memory read builtin
 * (`phys_read_u8`/`phys_read_u16`/`phys_read_u32`/`phys_read_u64`).
 * // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 *
 * Single source of truth for the runtime phys read builtin surface,
 * shared by parser, resolver, the type checker, verifier, // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * codegen and VM emitter.
 */
[[nodiscard]] inline bool is_runtime_phys_read_builtin_name(
    std::string_view name)
{
    return name == "phys_read_u8" || name == "phys_read_u16" ||
           name == "phys_read_u32" || name == "phys_read_u64";
}

/**
 * @brief Runtime-address physical memory write builtin: `phys_write_u8(addr,
 * value)`, `phys_write_u16(addr, value)`, `phys_write_u32(addr, value)`,
 * `phys_write_u64(addr, value)`.
 *
 * The write counterpart of `RuntimePhysReadExpr` (issue #285): the address is
 * a general Int/U64 expression (a runtime value such as the framebuffer base
 * `fb_addr` discovered at boot via a multiboot2 tag or a VBE probe, possibly
 * plus a mutable pixel cursor advanced by assignment (#268)) and the value is
 * the corresponding unsigned width (mirroring `Phys<T>.write()`'s
 * literal-adaptation rule for compile-time-literal addresses). The write is a
 * trusted/opaque side effect to the verifier exactly like `Phys<T>.write()`
 * and `port_out*`: nothing to prove, no axioms constrain it.
 */
struct RuntimePhysWriteExpr
{
    // Builtin name as spelled in source (phys_write_u8/.../phys_write_u64).
    std::string_view op;
    // The address expression: a general Int/U64 expression (runtime allowed).
    std::unique_ptr<Expr> addr;
    // The value expression: the unsigned width named by the builtin (an Int
    // value is accepted for unsigned widths, mirroring Phys<T>.write()).
    std::unique_ptr<Expr> value;
};

/**
 * @brief True if `name` is a runtime-address physical memory write builtin
 * (`phys_write_u8`/`phys_write_u16`/`phys_write_u32`/`phys_write_u64`).
 * // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 *
 * Single source of truth for the runtime phys write builtin surface,
 * shared by parser, resolver, the type checker, verifier, // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * codegen and VM emitter.
 */
[[nodiscard]] inline bool is_runtime_phys_write_builtin_name(
    std::string_view name)
{
    return name == "phys_write_u8" || name == "phys_write_u16" ||
           name == "phys_write_u32" || name == "phys_write_u64";
}

/**
 * @brief Address-of a Curlee-owned fixed-size array: `addr_of(arr)`.
 *
 * Returns the physical address of the storage of a freestanding-local or
 * module-level `static` fixed-size array binding (`let q: [T; N] = ...;` or
 * `static q: [T; N] = ...;`, issue #278/#287) as an `Int`. This is the DMA
 * descriptor-filling primitive for virtio_net.c: the vring descriptor's
 * 64-bit `addr` field is filled with the address of the driver's own RX/TX
 * byte buffer, and the legacy virtqueue PFN register is programmed with
 * `base >> 12` for a 4096-aligned driver-owned scratch region (over-allocate
 * + round-up, now expressible with Int address arithmetic).
 *
 * Unlike `phys_read_*`/`phys_write_*` (which dereference an address the
 * kernel does not necessarily own), `addr_of` asks the compiler for the
 * address OF memory the kernel already owns, to hand to a device for DMA. It
 * is still gated like the other unsafe primitives (`unsafe` + `cap
 * phys.mem`) and is trusted/opaque to the verifier: the value lowers to a
 * stable per-array opaque constant (same array -> same address), so it can
 * be compared/stored, but its numeric value is never assumed. General
 * pointer arithmetic / pointer types remain out of scope — this is exactly
 * "the address of ONE array I already own".
 */
struct AddrOfExpr
{
    // The target expression: a bare array binding name (a freestanding-local
    // `let` or a module-level `static`). The type checker requires it to
    // resolve to an Array-typed binding; indexed elements (`addr_of(q[0])`)
    // and scalars are rejected.
    std::unique_ptr<Expr> target;
};

/**
 * @brief `&a` / `&mut a` (this ticket): a by-reference argument to a
 * `&[T; N]` / `&mut [T; N]` parameter. `name` is a bare array binding
 * (local, static, `const`, or ingested) — never an indexed element, and
 * never a general expression, matching the ticket's exact grammar. Valid
 * only in call-argument position; the parser accepts `&`/`&mut` nowhere
 * else (there is no general reference-expression grammar in the MVP).
 */
struct RefArgExpr
{
    std::string_view name;
    bool is_mut = false;
};

/**
 * @brief True if `name` is the address-of builtin (`addr_of`).
 * // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 *
 * Single source of truth for the address-of builtin surface,
 * shared by parser, resolver, the type checker, verifier, // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * codegen and VM emitter.
 */
[[nodiscard]] inline bool is_addr_of_builtin_name(std::string_view name)
{
    return name == "addr_of";
}

/**
 * @brief Checked pointer construction: `ptr_of(arr)` (issue #340).
 *
 * Returns a `Ptr<T>` provenance-carrying pointer to the storage of a
 * Curlee-owned fixed-size array binding (`let q: [T; N]` or `static q:
 * [T; N]`), where `T` is one of U8/U16/U32/U64/Int. Unlike `addr_of`
 * (which returns a trusted opaque `Int`), the result tracks its object
 * identity through `+`/`-` offset arithmetic, and every `ptr_read`
 * through it must prove `0 <= offset < len`. Gated like `addr_of`
 * (`unsafe` + `cap phys.mem`); freestanding-only like every other
 * physical-address primitive.
 */
struct PtrOfExpr
{
    // The target expression: a bare array binding name (a freestanding-local
    // `let` or a module-level `static`). The type checker requires it to
    // resolve to a fixed-size Array binding with a supported element kind;
    // indexed elements, scalars, borrowed slices and Box arrays are rejected.
    std::unique_ptr<Expr> target;
};

/**
 * @brief Checked pointer read: `ptr_read(p)` (issue #340).
 *
 * Reads one element through a `Ptr<T>` value. The verifier must prove
 * `0 <= offset < len` for the pointer's (object, offset) provenance; an
 * unprovable or violated bound is a span-precise error. Lowers to the same
 * opaque volatile load the runtime phys reads use.
 */
struct PtrReadExpr
{
    // The pointer expression: a `Ptr<T>`-typed value (name, `ptr_of`, or
    // `+`/`-` offset chain over one). The type checker requires `Ptr<T>`;
    // anything else is rejected.
    std::unique_ptr<Expr> base;
};

/**
 * @brief Explicit trusted raw-address conversion: `ptr_addr(p)` (issue #340).
 *
 * Returns the numeric address of a `Ptr<T>` value as a plain trusted `Int`,
 * exactly like `addr_of`'s result: provenance is erased and the value can
 * feed ordinary `Int` arithmetic or `phys_read_*`/`phys_write_*` (which
 * then stay trusted, as before). There is no `Int`-to-`Ptr` conversion, so
 * provenance can never be reconstructed from the integer.
 */
struct PtrAddrExpr
{
    // The pointer expression, as for `PtrReadExpr`.
    std::unique_ptr<Expr> base;
};

/** @brief True if `name` is a checked-pointer builtin (`ptr_of`,
 * `ptr_read`, `ptr_addr`; issue #340).
 *
 * Single source of truth for the checked-pointer builtin surface,
 * shared by parser, resolver, the type checker, verifier, codegen and
 * VM emitter.
 */
[[nodiscard]] inline bool is_ptr_builtin_name(std::string_view name)
{
    return name == "ptr_of" || name == "ptr_read" || name == "ptr_addr";
}

/** @brief True if `name` is a Box builtin (`box_ok`/`box_free`, issue
 * #351). */
[[nodiscard]] inline bool is_box_builtin_name(std::string_view name)
{
    return name == "box_ok" || name == "box_free";
}

/**
 * @brief A general expression node with id, span and variant payload.
 */
struct BoxNewExpr
{
    // Element type name as spelled in source ("Int"/"U8"/"U16"/"U32"/"U64").
    std::string_view element_name;
    std::unique_ptr<Expr> length;
    std::unique_ptr<Expr> initial;
};

/** @brief Postfix error propagation: `operand?` (issue #390).
 *
 * Unwraps an `Option<T>`/`Result<T>` operand to `T`, early-returning the
 * `None`/`Err` payload from the enclosing function (which must return a
 * compatible `Option`/`Result`). Parsed as the tightest postfix operator in
 * `parse_call`, so `f(x)?` and chains like `v?` work but `a + b?` groups as
 * `a + (b?)`.
 */
struct TryExpr
{
    std::unique_ptr<Expr> operand;
};

struct Expr
{
    std::size_t id = 0;
    curlee::source::Span span;
    std::variant<IntExpr, FloatExpr, BoolExpr, StringExpr, NameExpr,
                 UnaryExpr, BinaryExpr, CallExpr, MemberExpr, GroupExpr,
                 ScopedNameExpr, StructLiteralExpr, PhysExpr,
                 PhysReadExpr, PhysWriteExpr, PortIOExpr, RuntimePhysReadExpr,
                 RuntimePhysWriteExpr, AddrOfExpr, IndexExpr, ArrayLiteralExpr,
                 RefArgExpr, BoxNewExpr, PtrOfExpr, PtrReadExpr, PtrAddrExpr,
                 TryExpr>
        node;
};

} // namespace curlee::parser
