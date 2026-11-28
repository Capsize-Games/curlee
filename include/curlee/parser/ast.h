// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <curlee/lexer/token.h>
#include <curlee/source/span.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

/**
 * @file ast.h
 * @brief Abstract syntax tree (AST) node types produced by the parser.
 */

namespace curlee::parser
{

/** @brief A (possibly qualified) type name with its source span. */
struct TypeName
{
    curlee::source::Span span;
    bool is_capability = false;
    std::string_view name;
    std::optional<std::string_view> type_arg;

    // For the fixed-size array form `[T; N]`, the compile-time length as a
    // decimal string. When set, `name` holds the element type name
    // (Int/U8/U16/U32/U64) and `type_arg` is unused. N is normally the source
    // literal lexeme, but with `--define` build constants (issue #296) it is
    // the CONSTANT-FOLDED decimal value of an expression over build constants
    // and literals (e.g. `[U32; ASSET_W * ASSET_H]` folds to `"16384"`), so a
    // plain owning string (not a source slice) is required. This is the MVP
    // array form (issue #278): freestanding-local `let` bindings and
    // module-level `static` arrays. Default-initialized so pre-existing
    // designated initializers that omit the new member do not trip
    // -Wmissing-field-initializers.
    std::optional<std::string> array_len = std::nullopt;

    // `&[T; N]`, `&[T]`, and their mutable forms (this ticket): `is_ref`
    // marks a borrowed array/slice parameter (only meaningful together
    // with `is_array()`; a reference to a scalar is out of scope), and
    // `is_mut` distinguishes `&mut` (writable) from `&` (read-only).
    // Never set outside a parameter type — a `let`/`static`/`const`
    // array's own `TypeName` is never a reference.
    bool is_ref = false;
    bool is_mut = false;

    // A length-symbolic slice parameter (`&[T]`), distinct from a fixed // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
    // array whose array_len is present and from a non-array type. Appended
    // to preserve the meaning of existing positional aggregate initializers.
    bool is_slice = false;

    // `Box<[T]>` single-owner heap array (issue #351): `name` is "Box" and
    // `type_arg` holds the element type name. Appended to preserve the
    // meaning of existing positional aggregate initializers.
    bool is_box = false;

    // Typestate arguments (`File<Open>`, issue #263): the state names in
    // angle brackets after a nominal type. Mirrors `type_arg` (which keeps
    // the first argument for the Vec/Phys generic machinery); the type
    // checker consults this list only when the base name declares a `state`
    // machine, so `Vec<Int>` and `Phys<U32>` are unaffected. Empty for
    // every other type.
    std::vector<std::string_view> state_args;

    [[nodiscard]] bool is_array() const { return array_len.has_value() || is_slice; }

    // True when this names a value in a particular typestate (`File<Open>`).
    [[nodiscard]] bool has_state() const { return !state_args.empty(); }
};

/** Forward declaration for predicate nodes. */
struct Pred;

/**
 * @brief Integer literal predicate (lexeme preserved). Owning, like
 * IntExpr::lexeme, because a `--define`/`const` reference (this ticket)
 * folds to this node with a SYNTHESIZED decimal string that does not
 * alias the source buffer — a `std::string_view` here would dangle the
 * moment the temporary that built it is destroyed.
 */
struct PredInt
{
    std::string lexeme;
};

/**
 * @brief Decimal float literal predicate (lexeme preserved, issue #305 F3).
 *
 * The verifier lowers it to the `(r, e)` carrier of
 * `verification/predicate_lowering.h`: `r` the exact decimal value, `e` the
 * exact rounding residual in the target format. It is contextually typed — the
 * sibling operand's format decides F32 vs F64, defaulting to F64.
 */
struct PredFloat
{
    std::string_view lexeme;
};

/** @brief Boolean literal predicate. */
struct PredBool
{
    bool value = false;
};

/** @brief String literal predicate (lexeme includes quotes, like StringExpr). */
struct PredString
{
    std::string_view lexeme;
};

/** @brief Named predicate (identifier). */
struct PredName
{
    std::string_view name;
};

/**
 * @brief Function call predicate (e.g. `old_sum(v)`).
 *
 * Calls in predicates are restricted to ghost functions (verification-only).
 * They are lowered to uninterpreted function applications by the verifier,
 * mirroring the phys_read machinery.
 */
struct PredCall
{
    std::string_view callee;
    std::vector<Pred> args;
};

/** @brief Unary predicate (e.g. `!p`). */
struct PredUnary
{
    curlee::lexer::TokenKind op;
    std::unique_ptr<Pred> rhs;
};

/** @brief Binary predicate (e.g. `a == b`). */
struct PredBinary
{
    curlee::lexer::TokenKind op;
    std::unique_ptr<Pred> lhs;
    std::unique_ptr<Pred> rhs;
};

/** @brief Parenthesized predicate. */
struct PredGroup
{
    std::unique_ptr<Pred> inner;
};

/**
 * @brief Struct field access inside a predicate (e.g. `p.x`, `result.x`).
 *
 * `base` must lower to a struct-typed value: a parameter, or `result` when
 * the enclosing function's return type is a struct. The verifier tracks a
 * struct value as one Z3 symbol per scalar field (see
 * LoweringContext::struct_field_vars), so this looks up the field's own
 * symbol rather than modeling the struct as a single opaque term.
 */
struct PredMember
{
    std::unique_ptr<Pred> base;
    std::string_view field;
};

/**
 * @brief Array element read inside a predicate (e.g. `level[i]`).
 *
 * `array` names a static array or a `&[T; N]` parameter. The verifier proves
 * `0 <= index < N` wherever the read is evaluated, under the conditions of
 * the `&&`/`||` operands that guard it.
 */
struct PredIndex
{
    std::string_view array;
    std::unique_ptr<Pred> index;
};

/**
 * @brief `old(e)` inside an `ensures` clause: `e` evaluated in the state the
 * function was entered in. Only array elements can differ between entry and
 * exit (parameters cannot be assigned), so this is how a postcondition
 * compares a static array with its earlier contents.
 */
struct PredOld
{
    std::unique_ptr<Pred> inner;
};

/**
 * @brief `forall v in lo..hi: body`: `body` holds for every integer `v` with
 * `lo <= v < hi`. `v` is visible only in `body`.
 */
struct PredForall
{
    std::string_view var;
    std::unique_ptr<Pred> lo;
    std::unique_ptr<Pred> hi;
    std::unique_ptr<Pred> body;
};

/**
 * @brief A predicate node with source span and concrete variant.
 */
struct Pred
{
    curlee::source::Span span;
    std::variant<PredInt, PredBool, PredFloat, PredString, PredName, PredCall,
                 PredUnary, PredBinary, PredGroup, PredMember, PredIndex,
                 PredOld, PredForall>
        node;
};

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
 * preserved verbatim, like IntExpr's; `FloatExpr` is contextually typed (F32/F64
 * from the position it appears in, else F64). F1 has no float codegen.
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
 * indexing (`q[i][j]`) is out of the MVP scope and rejected by the type checker.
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
    // Builtin name as spelled in source (port_inb/port_outb/port_inw/port_outw/
    // port_inl/port_outl).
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
 * Single source of truth for the port I/O builtin surface, shared by the // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * parser, resolver, type checker, verifier, codegen and VM emitter. // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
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
 * (`phys_read_u8`/`phys_read_u16`/`phys_read_u32`/`phys_read_u64`). // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 *
 * Single source of truth for the runtime phys read builtin surface, shared by // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * the parser, resolver, type checker, verifier, codegen and VM emitter. // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 */
[[nodiscard]] inline bool is_runtime_phys_read_builtin_name(std::string_view name)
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
 * (`phys_write_u8`/`phys_write_u16`/`phys_write_u32`/`phys_write_u64`). // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 *
 * Single source of truth for the runtime phys write builtin surface, shared by // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * the parser, resolver, type checker, verifier, codegen and VM emitter. // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 */
[[nodiscard]] inline bool is_runtime_phys_write_builtin_name(std::string_view name)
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
 * @brief True if `name` is the address-of builtin (`addr_of`). // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 *
 * Single source of truth for the address-of builtin surface, shared by the // GCOVR_EXCL_LINE: non-code line (round 6 artifact)
 * parser, resolver, type checker, verifier, codegen and VM emitter.
 */
[[nodiscard]] inline bool is_addr_of_builtin_name(std::string_view name)
{
    return name == "addr_of";
}

/** @brief True if `name` is a Box builtin (`box_ok`/`box_free`, issue #351). */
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

struct Expr
{
    std::size_t id = 0;
    curlee::source::Span span;
    std::variant<IntExpr, FloatExpr, BoolExpr, StringExpr, NameExpr, UnaryExpr, BinaryExpr,
                 CallExpr, MemberExpr, GroupExpr, ScopedNameExpr, StructLiteralExpr, PhysExpr,
                 PhysReadExpr, PhysWriteExpr, PortIOExpr, RuntimePhysReadExpr,
                 RuntimePhysWriteExpr, AddrOfExpr, IndexExpr, ArrayLiteralExpr,
                 RefArgExpr, BoxNewExpr>
        node;
};

/** @brief Let statement (local binding). */
struct LetStmt
{
    std::string_view name;
    TypeName type;
    std::optional<Pred> refinement;
    Expr value;
};

/**
 * @brief Ghost let statement (verification-only snapshot binding).
 *
 * `ghost let x = e;` freezes the current value of `e` into a fresh name `x`.
 * The binding is visible to verification (so later mutation of the source
 * binding does not affect the snapshot) but produces no runtime code: it is
 * erased from the emitted bytecode and freestanding C. The type annotation is
 * optional; when omitted it is inferred from the initializer expression.
 */
struct GhostLetStmt
{
    std::string_view name;
    std::optional<TypeName> type;
    Expr value;
};

/**
 * @brief Assignment statement (reassignment of an existing binding).
 *
 * `x = expr;` mutates the value of an already-declared binding `x` inside a
 * function body. The target must be an in-scope binding (a fresh declaration
 * is still a `let`); the binding's type is unchanged. The verifier rebinds
 * `x` to a fresh solver symbol so pre- and post-mutation values can be
 * reasoned about separately (loop `decreases` variants, invariant
 * preservation). This is the mechanism that makes loop-carried mutation
 * expressible (bounded sums, driver state machines).
 */
struct AssignStmt
{
    std::string_view name;
    Expr value;
};

/**
 * @brief Indexed element assignment: `arr[i] = expr;`, or, when `field` is
 * set, a struct array element's field: `arr[i].x = expr;`.
 *
 * Mutates one element of a fixed-size array binding (or one scalar field of
 * one element, for an array of structs). The target name must be an
 * in-scope array `let` binding; the index is an Int expression with the
 * same bounds obligation as `IndexExpr`; the value must match the element
 * (or field) type (Int literals adapt to unsigned element widths, mirroring
 * `port_outb(0x3F8, 0x48)`). `field` is empty for a plain `arr[i] = expr;`
 * on a scalar-element array.
 */
struct IndexAssignStmt
{
    std::string_view name;
    Expr index;
    Expr value;
    std::string_view field{};
};

/** @brief Return statement (optional return value). */
struct ReturnStmt
{
    std::optional<Expr> value;
};

/** @brief Expression statement. */
struct ExprStmt
{
    Expr expr;
};

/** Forward declaration for block nodes. */
struct Block;

/** @brief If statement with optional else block. */
struct IfStmt
{
    Expr cond;
    std::unique_ptr<Block> then_block;
    std::unique_ptr<Block> else_block;
};

/**
 * @brief While loop statement with optional loop contract clauses.
 *
 * A loop with an explicit contract block carries:
 *  - `invariants`: predicates that must hold at loop entry, be preserved by
 *    every iteration (under `invariant && cond`), and hold after the loop
 *    (alongside `!cond`).
 *  - `decreases`: an integer variant expression that must be non-negative at
 *    entry and strictly decrease each iteration, proving termination.
 *
 * Syntax:
 * @code
 * while (i < len)
 *   [ invariant 0 <= i && i <= len;
 *     decreases len - i; ]
 * { ... }
 * @endcode
 *
 * Loops without a contract block keep the legacy single-pass semantics (body
 * checked once with the condition assumed, everything after discarded).
 */
struct WhileStmt
{
    Expr cond;
    std::unique_ptr<Block> body;
    std::vector<Pred> invariants;
    std::optional<Pred> decreases;

    // Non-null only for a `for (i in a..b)` loop's desugared `while`
    // (see the parser's build_for_while): the induction variable's
    // generated `i = i + 1;` step, which a `continue` inside `body` must
    // still run before the condition is re-checked — unlike a
    // hand-written `while`'s `continue`, which re-checks `cond`
    // directly. Null for a hand-written `while`. Codegen emits a
    // `for (; cond; step)` in C (native `continue` already runs the
    // step) when this is set, instead of a plain `while (cond) { ... }`;
    // the bytecode emitter and the verifier's `continue` handling
    // likewise treat it as running after `body`. See
    // docs/loop-contracts.md's "`for` loops" section.
    std::unique_ptr<Block> continue_step;
};

/** @brief `break;` — exits the innermost enclosing loop. */
struct BreakStmt
{
};

/** @brief `continue;` — skips to the next iteration of the innermost
 *  enclosing loop (running its `continue_step`, if any, first). */
struct ContinueStmt
{
};

/** @brief Match arm pattern: `Enum::Variant` or `Enum::Variant(payload)`. */
struct MatchArmPattern
{
    curlee::source::Span span;
    std::string_view enum_name;
    std::string_view variant_name;
    std::optional<std::string_view> payload_name;
};

/** @brief One `match` arm with a variant pattern and block body. */
struct MatchArm
{
    curlee::source::Span span;
    MatchArmPattern pattern;
    std::unique_ptr<Block> body;
};

/** @brief Match statement over an enum value. */
struct MatchStmt
{
    Expr value;
    std::vector<MatchArm> arms;
};

/** @brief Unsafe block statement (MVP semantics for capabilities). */
struct UnsafeStmt
{
    std::unique_ptr<Block> body;
};

/** @brief Block statement wrapper. */
struct BlockStmt
{
    std::unique_ptr<Block> block;
};

/**
 * @brief General statement node with span and variant payload.
 */
struct Stmt
{
    curlee::source::Span span;
    std::variant<LetStmt, GhostLetStmt, AssignStmt, ReturnStmt, ExprStmt,
                 BlockStmt, IfStmt, WhileStmt, MatchStmt, UnsafeStmt,
                 IndexAssignStmt, BreakStmt, ContinueStmt>
        node;
};

/** @brief A sequence of statements with a source span. */
struct Block
{
    curlee::source::Span span;
    std::vector<Stmt> stmts;
};

/** @brief One name in a `modifies` clause. */
struct ModifiesName
{
    curlee::source::Span span;
    std::string_view name;
};

/**
 * @brief One `phys[START..END]` range in a `modifies` clause (issue #341).
 *
 * A half-open byte interval `[start, end)`: a physical write at address `a`
 * with access width `w` is covered exactly when some listed range has
 * `start <= a` and `a + w <= end`. The lexemes preserve the source spelling
 * (`len_lexeme` is empty unless the `START..BASE+LEN` form was used) so the
 * dumper round-trips; `end` is already the exclusive bound in both forms.
 */
struct ModifiesPhysRange
{
    curlee::source::Span span;
    std::string_view start_lexeme;
    std::string_view end_lexeme;
    std::string_view len_lexeme;
    std::uint64_t start = 0;
    std::uint64_t end = 0;
};

/** @brief One entry in a `modifies` clause: a static name or a phys range. */
using ModifiesEntry = std::variant<ModifiesName, ModifiesPhysRange>;

/**
 * @brief Top-level function definition with parameters, body and contracts.
 */
struct Function
{
    curlee::source::Span span;
    std::string_view name;
    Block body;

    // True when this is an `extern fn` declaration (no body; the implementation
    // is provided at link time by a host stub/runtime). Extern functions are a
    // trusted boundary: their contracts are assumed, not verified, and the VM
    // cannot execute them (freestanding build --link only).
    bool is_extern = false;

    // True when this is a `ghost fn` (verification-only). Ghost functions are
    // type-checked and verified like normal functions, but their bodies are
    // erased from codegen: they are never emitted to VM bytecode or freestanding
    // C, and they cannot be `main`.
    bool is_ghost = false;

    struct Param
    {
        curlee::source::Span span;
        std::string_view name;
        TypeName type;
        std::optional<Pred> refinement;
        // True for an `@linear` parameter (issue #263 M4): the value must
        // be consumed exactly once on every control-flow path. Double-use
        // and non-consumption are type errors. Erased after checking.
        // Set only by `parse_param`.
        bool is_linear = false;
    };

    std::vector<Param> params;
    std::vector<Pred> requires_clauses;
    std::vector<Pred> ensures;

    // Contract-block ghost snapshots: `ghost let name[: Type] = expr;` clauses
    // written inside the `[...]` contract block, before the body. Each snapshot
    // freezes the pre-state value of `expr` into `name` so the function's own
    // `ensures` (and, via call-site post-state inheritance, its callers) can
    // reference it. Like all ghost code, snapshots are verification-only and
    // erased from codegen.
    std::vector<GhostLetStmt> ghost_lets;

    // Optional static fuel bound (WCET) contract clause: `fuel <pred>;` inside
    // the contract block. `<pred>` is an Int-valued expression over the
    // function's inputs that bounds the worst-case execution cost (in abstract
    // fuel units). For extern functions the bound is a *trusted* annotation of
    // the opaque body's cost. When absent, a function is not subject to a
    // static fuel obligation (backward-compatible).
    std::optional<Pred> fuel_bound;

    // Optional frame clause `modifies a, b;`: the module-level statics this
    // function may write, directly or through the functions it calls. Entries
    // may also be `phys[START..END]` (or `phys[START..BASE+LEN]`) physical
    // byte ranges covering `phys` writes (issue #341). Present (possibly
    // empty) when the clause appears. The verifier rejects a body that
    // writes anything else, and callers treat every other static as
    // unchanged by a call. For an `extern fn` the list is a *trusted*
    // annotation of the opaque body's effect.
    std::optional<std::vector<ModifiesEntry>> modifies;

    // Optional `strict_overflow;` marker (issue #338): every executed
    // `Int` expression in the function body (`+`, `-`, `*`, `/`, `%`,
    // unary `-`, including conditions, indices, arguments, and return
    // values) carries an overflow obligation proved in Z3 against the
    // 64-bit range. Contracts are specifications, not executed code,
    // and keep the unbounded model. Absent, arithmetic keeps the
    // default unbounded-`Int` model and overflow is unchecked.
    bool strict_overflow = false;

    // Optional return type (MVP: identifier only). Present when `->` appears.
    std::optional<TypeName> return_type;
};

/** @brief Import declaration (module path and optional alias). */
struct ImportDecl
{
    curlee::source::Span span;
    std::vector<std::string_view> path;
    std::optional<std::string_view> alias;
};

/**
 * @brief Explicit contract interface for an imported module (issue #265).
 *
 * `interface std.vec { fn get_int(v: Vec, i: Int) -> Int [ requires ...; ]; }`
 * states the contracts the importer relies on. Entries are body-less
 * `Function` declarations (parsed exactly like `extern fn` signatures, with
 * an empty body and `is_extern` set): downstream passes treat them uniformly
 * as signatures plus contracts. The verifier proves each entry against the
 * merged implementation (requires-contravariance, ensures-covariance), so
 * boundary correctness composes across modules.
 */
struct InterfaceDecl
{
    curlee::source::Span span;
    std::vector<std::string_view> path;
    std::vector<Function> entries;
};

/** @brief Field declaration inside a struct. */
struct StructDeclField
{
    curlee::source::Span span;
    std::string_view name;
    TypeName type;
};

/** @brief Struct declaration with fields. */
struct StructDecl
{
    curlee::source::Span span;
    std::string_view name;
    std::vector<StructDeclField> fields;
};

/** @brief Variant of an enum type, optionally carrying a payload type. */
struct EnumDeclVariant
{
    curlee::source::Span span;
    std::string_view name;
    std::optional<TypeName> payload;
};

/** @brief Enum declaration with named variants. */
struct EnumDecl
{
    curlee::source::Span span;
    std::string_view name;
    std::vector<EnumDeclVariant> variants;
};

/**
 * @brief Typestate declaration: `state File { Open, Closed }` (issue #263 M4).
 *
 * Declares a state-tracked nominal type. `File<Open>` and `File<Closed>`
 * are distinct compile-time types: the type checker resolves the `<State>`
 * argument (parsed into `TypeName::type_arg`) against this declaration,
 * and use-in-the-wrong-state is a type error raised before verification.
 * Codegen and the VM never see states (erased, like ghost code).
 */
struct StateDecl
{
    curlee::source::Span span;
    std::string_view name;
    std::vector<std::string_view> states;
    std::vector<curlee::source::Span> state_spans{};
};

/**
 * @brief Module-level mutable state declaration: `static name: Type = expr;`.
 *
 * Declares a file-scope mutable binding initialized exactly once, readable and
 * assignable (via #268's assignment mechanism) from any function in the module,
 * and persisting across separate top-level calls into the module (issue #287 —
 * the C `static`/global-variable equivalent). MVP types are the storable
 * scalars (Int/Bool/U8/U16/U32/U64) and fixed-size arrays `[T; N]` (#278), so
 * the joeos driver patterns (`vbe_state.c`'s four scalar framebuffer globals,
 * `net_stack.c`'s phase/seq/port scalars + 256-byte response body) are
 * expressible. The initializer must be a compile-time literal (an Int/Bool
 * literal for scalars, an `[v; N]` repeat literal for arrays), mirroring C
 * `static` initializers. Module-private: there is no cross-module extern
 * mechanism in the MVP.
 *
 * `extern static name: Type = expr;` (issue #297) is the same binding with
 * EXTERNAL linkage: the codegen emits a plain file-scope C global (no
 * `static` keyword) under the identifier verbatim (no `curlee_` mangle), so
 * hand-written boot assembly or C linked into the same final image can write
 * it before `curlee_main` runs and Curlee reads it back via a normal name
 * reference — the external-linkage handoff for boot-time values like the
 * multiboot2 info pointer captured by boot.S. The initializer is the default
 * value (e.g. 0 for builds without a boot stub). Extern statics are
 * freestanding-only: the VM has no external code/linker, so `curlee run`
 * rejects them (mirroring extern functions).
 */
struct StaticVarDecl
{
    curlee::source::Span span;
    std::string_view name;
    TypeName type;
    Expr value;

    // True for the `extern static name: Type = expr;` form (issue #297):
    // external linkage in the emitted C (no `static`, verbatim symbol name).
    // False for the module-private `static` form.
    bool is_extern = false;

    // True for a module-level `const name: Type = expr;` array (this
    // ticket) — the same binding shape as `static`, but immutable: a
    // store into it is a hard error, and the verifier may assume its
    // element values (or at least their minimum and maximum) exactly as
    // it does for an ingested array. Never true together with
    // `is_extern`. A SCALAR const does not use this struct at all — it
    // is evaluated by the parser and folds at every reference site, so
    // it never reaches the Program (see parser.cpp's `consts_`).
    bool is_const = false;

    // `static a: [T; N] = init invariant <pred> ...;`: predicates that
    // hold for the initial value, are preserved by every function that
    // writes `a`, and may be assumed by every function that reads it. Each is
    // usually `forall i in 0..N: ...`, and may read only `a` itself. Empty
    // when the static declares none. For an `extern static` they are a
    // trusted annotation of what the host code leaves in it.
    std::vector<Pred> invariants{};
};

/**
 * @brief Relational equivalence declaration (issue #264, M5).
 *
 * `equiv lhs == rhs forall x, y where guard;` (the `==` may also be
 * written `≡`) claims the two named functions are behaviorally
 * equivalent on every shared input: a compile-time replacement for a
 * regression test. `bound_vars` positionally covers both parameter
 * lists (entry `i` stands for parameter `i` of each side); `guard`
 * (after `where`) is assumed on both sides. The verifier discharges
 * the claim by product construction and reports a span-precise
 * counterexample input when the bodies differ.
 */
/**
 * @brief One bound variable of an `equiv` declaration.
 *
 * Bare `forall x` (issue #264) binds by position with no annotation;
 * `forall v: Int` (issue #266) additionally records the admitted type,
 * checked for consistency against both sides' signatures.
 */
struct EquivBoundVar
{
    curlee::source::Span span;
    std::string_view name;
    std::optional<TypeName> type;
};

struct EquivDecl
{
    curlee::source::Span span;
    curlee::source::Span lhs_span;
    std::string_view lhs;
    std::string_view rhs;
    std::vector<EquivBoundVar> bound_vars;
    std::optional<Pred> guard;
};

/** @brief Full parsed program (imports, types, module state and functions). */
struct Program
{
    std::vector<ImportDecl> imports;
    std::vector<StructDecl> structs;
    std::vector<EnumDecl> enums;
    // Typestate machines (`state File { Open, Closed }`, issue #263), in
    // declaration order. Ignored by stages that do not track states.
    std::vector<StateDecl> states;
    // Module-level mutable state (`static name: Type = expr;`), in declaration
    // order (initializers are emitted in this order in the freestanding C
    // output).
    std::vector<StaticVarDecl> statics;
    std::vector<Function> functions;
    // Relational equivalence claims (issue #264): checked by the
    // verifier, erased before codegen like ghost functions.
    std::vector<EquivDecl> equivs;
    // Explicit imported-module contract interfaces (issue #265). Kept
    // separate from `functions` so signature collection, codegen and the
    // verifier's per-function passes only see real definitions; the
    // verifier's interface-conformance pass consumes these.
    std::vector<InterfaceDecl> interfaces;
};

} // namespace curlee::parser
