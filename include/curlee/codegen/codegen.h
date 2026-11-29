// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>
#include <curlee/types/type_check.h>
#include <string>
#include <variant>
#include <vector>

/**
 * @file codegen.h
 * @brief Freestanding C code generation from verified Curlee programs.
 *
 * The codegen module emits freestanding C from a fully checked and verified
 * `curlee::parser::Program`. It is the second execution target of the compiler
 * (after the bytecode VM) and is intended for freestanding/kernel
 * environments:
 * the emitted C only depends on the freestanding `<stdint.h>` header and is
 * compiled with `gcc -O2 -fno-strict-aliasing -ffreestanding -fno-builtin
 * -nostdlib -c` (the `curlee build --link` default; see `--opt-level`).
 *
 * The verification gate is identical to the `run` path: callers are expected
 * to run the full lex -> parse -> resolve -> type-check -> verify pipeline
 * before invoking codegen. The codegen module itself re-checks structural
 * invariants and rejects hosted-only builtins with clear diagnostics.
 */

namespace curlee::codegen
{

/** @brief Supported codegen targets (freestanding-c only here). */
enum class Target
{
    FreestandingC,
};

/**
 * @brief Result of code generation: emitted C source or diagnostics.
 *
 * On success the variant holds the complete freestanding C translation unit as
 * a string. On failure it holds a list of diagnostics describing why emission
 * was rejected (e.g. a hosted-only builtin or an unsupported construct).
 */
using CodegenResult =
    std::variant<std::string, std::vector<curlee::diag::Diagnostic>>;

/**
 * @brief A narrowing store codegen must guard at runtime: the verifier
 * could not prove it sound for every loop iteration (mirrors
 * `curlee::verification::UnprovenNarrowingStore` by shape, not by including
 * that header — codegen only depends on `curlee::source::Span` and
 * `curlee::types::TypeKind`, both already-neutral types, the same way it
 * depends on `curlee::source::Span` alone for `unproven_array_accesses`
 * below rather than including the verification headers).
 */
struct UnprovenNarrowingStore
{
    curlee::source::Span span;
    curlee::types::TypeKind elem_kind;
};

/**
 * @brief A scalar `let x: Int` the verifier proved stays in the signed
 * 32-bit range for every value it can hold (mirrors
 * `curlee::verification::ProvenInt32Let` by shape, not by including that
 * header). Codegen narrows the binding's storage to `int32_t`, but only
 * for the i386 freestanding target (see `codegen_freestanding_c`): on
 * x86-64 the entry is ignored and the output is byte-for-byte identical.
 */
struct ProvenInt32Let
{
    std::string function;
    curlee::source::Span span;
};

/**
 * @brief A `/`/`%` site whose operands the verifier proved stay in the
 * signed 32-bit range (mirrors
 * `curlee::verification::ProvenInt32Divmod` by shape, not by including that
 * header). Codegen lowers the site through the `int32_t` divisor-guard
 * variant instead of the `int64_t` one — but, like `ProvenInt32Let`, only
 * for the i386 freestanding target.
 */
struct ProvenInt32Divmod
{
    std::string function;
    curlee::source::Span span;
};

/**
 * @brief Emit freestanding C from a verified Program.
 *
 * @param program The fully checked and verified program AST.
 * @return Emitted C source text or diagnostics on rejection.
 *
 * Emitted C conventions:
 *  - Every top-level internal name is prefixed with `curlee_` to avoid
 *    collisions with the runtime/ABI.
 *  - `main` is emitted as `int64_t curlee_main(void)`.
 *  - `Phys<T>` read/write lower to volatile dereferences of embedded literal
 *    addresses, e.g. `(*(volatile uint32_t*)(0xFD000000))`. A `Phys<T>`
 *    function parameter becomes a `uintN_t*` parameter and read()/write() on
 *    it dereference the pointer; forwarding a Phys parameter to another
 *    function passes the pointer as-is. The runtime-address builtins
 *    (`phys_read_u8/u16/u32/u64`, issue #279, and `phys_write_u8/u16/u32/u64`,
 *    issue #285) lower to volatile derefs of a general address expression,
 *    e.g. `(*(volatile uint32_t*)(uintptr_t)(p))` and
 *    `(*(volatile uint32_t*)(uintptr_t)(p)) = (v)`.
 *  - Hosted-only builtins (`print`, `__read_line`, `__fs_*`, `__tty_*`,
 *    `__rng_*`, vec/set ops, python_ffi) are rejected with the diagnostic
 *    "builtin X is not supported in freestanding target". The builtin surface
 *    is the resolver's public `is_builtin_call_name`.
 *  - Structs/enums are forward-declared first so definitions may reference
 *    each other in any order (the type checker allows forward references);
 *    definitions are emitted in dependency order so by-value members are
 *    complete.
 *  - `Box<[T]>` owners (issues #353/#354) lower to a descriptor over a
 *    bounded static arena (1 MiB, 64 live slots, 8-byte budget unit per
 *    element) emitted into the prologue; failed allocations are
 *    consumable descriptors with `box_ok == false` and length 0, and
 *    element accesses validate slot/generation and bounds at runtime.
 *  - A trailing fallback `return 0;` is emitted only when the function body
 *    does not provably terminate in a return (the verifier proves
 *    reachability of explicit final returns).
 *  - The emitted C is strict C11 (compiled with `-std=c11 -pedantic`): no
 *    GNU extensions such as empty structs/unions or `void` members.
 *  - Types with no storable C representation are rejected with a clear
 *    diagnostic in every storage position:
 *      - function parameters: `Unit`, `String`, `Vec`, `Set` (capabilities are
 *        dropped, `Phys<T>` becomes `uintN_t*`);
 *      - function return types: `Phys<T>`, `Unit` (they lower to `void`, so a
 *        `return <value>;` would be invalid C);
 *      - struct fields and enum payloads: `Phys<T>`, `Unit`, capabilities,
 *        `String`, `Vec`, `Set`;
 *      - locals: `Unit`, `String`, `Vec`, `Set` (Phys locals are opaque
 *        bindings with no storage).
 *  - Diagnostics are emitted against the owning source file: the CLI records
 *    which file each (possibly imported) function came from and renders spans
 *    against that file.
 */
/**
 * @param type_info Optional expression types from the type checker. Used
 *   to type a float literal as F32 or F64 (issue #305 phase F2): an F32
 *   must carry the `f` suffix, otherwise C would double-round it.
 * @param freestanding_i386 True for `--arch i386` freestanding target. F32/
 *   F64 are rejected there with the §5.5 reasoned diagnostic (x87 excess
 *   precision breaks the single-rounding model; `runtime/libgcc32_helpers.c`
 *   ships no soft-float helpers); only x86_64 emits float C. The x86_64
 *   `curlee build --link` kernel target also emits float C: since issue #314
 *   the boot stub enables SSE (`CR4.OSFXSR`) and the kernel compiles with
 *   SSE2 plus `-ffp-contract=off`, so it agrees with the verified VM.
 * @param unproven_array_accesses Spans of array accesses the verifier could
 *   not prove sound for every loop iteration
 *   (curlee::verification::verify's matching out-parameter, matched here by
 *   source span — the caller runs verification and codegen over the SAME
 *   Program, so spans identify the same AST node). Each listed access gets
 *   a runtime bounds guard emitted before it (calling the runtime's
 *   `curlee_panic`, runtime/rt.h) instead of the plain unguarded C index;
 *   every other access is unaffected. Null (the default) emits no guards,
 *   matching the pre-existing output byte-for-byte.
 * @param unproven_narrowing_stores Same idea as `unproven_array_accesses`,
 *   for a store into an unsigned array element (`U8`/`U16`/`U32`/`U64`)
 *   the verifier could not prove fits that element's width for every loop
 *   iteration. Each listed store gets a runtime range guard instead of the
 *   plain unguarded C assignment.
 * @param proven_int32_lets Scalar `let x: Int` bindings the verifier proved
 *   stay in the signed 32-bit range for every value they can hold (see
 *   `ProvenInt32Let`). Each listed binding is emitted as `int32_t` instead
 *   of `int64_t`, but ONLY for the i386 freestanding target, where 64-bit
 *   multiply/divide/modulo lower to libgcc-ABI helper calls: on x86-64 the
 *   list is ignored and the output is unchanged. A binding narrows only
 *   when the (function, span) pair matches the declaration being emitted,
 *   so span collisions across imported files can never narrow the wrong
 *   binding. Null (the default) narrows nothing, matching the pre-existing
 *   output byte-for-byte.
 * @param proven_int32_divmods `/`/`%` sites whose operands were proved in
 *   range (see `ProvenInt32Divmod`). Each listed site lowers through the
 *   `int32_t` divisor-guard variant, so a fully narrowed loop performs no
 *   64-bit division at all. Same i386-only, same (function, span) identity,
 *   same null default as `proven_int32_lets`.
 */
[[nodiscard]] CodegenResult codegen_freestanding_c(
    const curlee::parser::Program& program,
    const curlee::types::TypeInfo* type_info = nullptr,
    bool freestanding_i386 = false,
    const std::vector<curlee::source::Span>* unproven_array_accesses = nullptr,
    const std::vector<UnprovenNarrowingStore>* unproven_narrowing_stores =
        nullptr,
    const std::vector<ProvenInt32Let>* proven_int32_lets = nullptr,
    const std::vector<ProvenInt32Divmod>* proven_int32_divmods = nullptr);

} // namespace curlee::codegen
