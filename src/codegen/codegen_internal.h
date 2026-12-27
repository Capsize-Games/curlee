// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal declaration of the freestanding C emitter (see codegen.cpp).
// The CEmitter class used to be defined entirely inside src/codegen/
// codegen.cpp. Its member definitions now live across family translation
// units (codegen_emit_*.cpp, codegen_ast_scan_*.cpp); this header carries
// the single class declaration they share, plus the AST-scan entry points
// used across those units. Not a public interface: include
// <curlee/codegen/codegen.h> for codegen_freestanding_c.
#include "codegen_control_flow.h"
#include "codegen_helpers.h"
#include <curlee/base/float_format.h>
#include <curlee/codegen/codegen.h>
#include <curlee/interop/npy_reader.h>
#include <curlee/lexer/token.h>
#include <curlee/parser/ast_walk.h>
#include <curlee/resolver/resolver.h>
#include <curlee/types/type.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace curlee::codegen
{

using curlee::diag::Diagnostic;
using curlee::diag::Severity;
using curlee::parser::AddrOfExpr;
using curlee::parser::ArrayLiteralExpr;
using curlee::parser::AssignStmt;
using curlee::parser::BinaryExpr;
using curlee::parser::Block;
using curlee::parser::BlockStmt;
using curlee::parser::BoolExpr;
using curlee::parser::BoxNewExpr;
using curlee::parser::BreakStmt;
using curlee::parser::ContinueStmt;
using curlee::parser::CallExpr;
using curlee::parser::EnumDecl;
using curlee::parser::Expr;
using curlee::parser::ExprStmt;
using curlee::parser::Function;
using curlee::parser::GroupExpr;
using curlee::parser::GhostLetStmt;
using curlee::parser::IfStmt;
using curlee::parser::IndexAssignStmt;
using curlee::parser::IndexExpr;
using curlee::parser::FloatExpr;
using curlee::parser::IntExpr;
using curlee::parser::LetStmt;
using curlee::parser::MatchStmt;
using curlee::parser::MemberExpr;
using curlee::parser::NameExpr;
using curlee::parser::PhysExpr;
using curlee::parser::PhysReadExpr;
using curlee::parser::PhysWriteExpr;
using curlee::parser::PortIOExpr;
using curlee::parser::Program;
using curlee::parser::PtrAddrExpr;
using curlee::parser::PtrOfExpr;
using curlee::parser::PtrReadExpr;
using curlee::parser::RefArgExpr;
using curlee::parser::RuntimePhysReadExpr;
using curlee::parser::RuntimePhysWriteExpr;
using curlee::parser::ReturnStmt;
using curlee::parser::ScopedNameExpr;
using curlee::parser::Stmt;
using curlee::parser::StaticVarDecl;
using curlee::parser::StringExpr;
using curlee::parser::StructDecl;
using curlee::parser::TryExpr;
using curlee::parser::StructLiteralExpr;
using curlee::parser::UnaryExpr;
using curlee::parser::UnsafeStmt;
using curlee::parser::WhileStmt;
using curlee::source::Span;
using codegen_detail::body_terminates_in_return;
using codegen_detail::c_call_prefix;
using codegen_detail::c_type_for_core;
using codegen_detail::c_type_for_phys_element;
using codegen_detail::c_type_for_ptr_element;
using codegen_detail::c_type_for_ptr_element;
using codegen_detail::divmod_guard_message;
using codegen_detail::divmod_guard_text;
using codegen_detail::error_at;
using codegen_detail::escape_c_string;
using codegen_detail::error_at_function;
using codegen_detail::index_base_name;
using codegen_detail::mangle_name;
using codegen_detail::mangle_type_name;
using codegen_detail::mangle_variant_name;
using codegen_detail::narrowing_bound_literal;
using codegen_detail::strip_underscores;

bool program_uses_port_io(const curlee::parser::Program& program);

bool program_uses_slice_params(const curlee::parser::Program& program);

bool collect_member_chain(const Expr& expr,
                          std::vector<std::string_view>& parts);

void collect_block_identifiers(const Block& block,
                               std::unordered_set<std::string_view>& names);

bool expr_uses_box(const Expr& e);

bool block_uses_box(const Block& b);

// Output buffer with indentation.
class CWriter
{
  public:
    void newline() { out_.push_back('\n'); }

    void line(const std::string& text)
    {
        indent();
        out_.append(text);
        out_.push_back('\n');
    }

    void open_brace()
    {
        indent();
        out_.append("{\n");
        ++depth_;
    }

    void close_brace()
    {
        --depth_;
        indent();
        out_.append("}\n");
    }

    void indent()
    {
        for (int i = 0; i < depth_; ++i)
        {
            out_.append("    ");
        }
    }

    [[nodiscard]] const std::string& str() const { return out_; }

    void append_raw(const std::string& text) { out_.append(text); }

  private:
    std::string out_;
    int depth_ = 0;
};

class CEmitter
{
  public:
    void set_type_info(const curlee::types::TypeInfo* type_info);
    void set_freestanding_i386(bool i386);

    // Records which array accesses need a runtime bounds guard (see
    // codegen.h). Keyed by raw (start, end) pairs rather than `Span` itself:
    // `Span` has no ordering operator, and adding one would be a shared-header
    // change well outside this parameter's own scope.
    void set_unproven_array_accesses(const std::vector<Span>* spans);

    // Same idea as set_unproven_array_accesses, for a narrowing store's
    // range guard (see codegen.h). The element kind travels with the span
    // because the guard's bound depends on it.
    void set_unproven_narrowing_stores(
        const std::vector<UnprovenNarrowingStore>* stores);

    // Int32 narrowing proofs (issue #358): (function, span) keys of scalar
    // `let x: Int` bindings the verifier proved stay in int32 range. Only
    // consulted for the i386 target (see is_narrowed_int32); empty unless
    // the caller supplied them, so pre-existing callers (and their golden
    // output) are unaffected.
    void set_proven_int32_lets(const std::vector<ProvenInt32Let>* lets);

    // True when the `let` at `span` in the function currently being emitted
    // narrows to `int32_t`: the i386 target is active and the verifier
    // proved this exact (function, span) binding in range. The function
    // name is part of the key because spans are per-file byte offsets that
    // collide across imported files.
    [[nodiscard]] bool is_narrowed_int32(Span span) const;

    // Int32 divisor-guard sites (issue #358): (function, span) keys of
    // `/`/`%` sites whose operands the verifier proved stay in int32 range
    // (see set_proven_int32_divmods). Only consulted for the i386 target.
    void set_proven_int32_divmods(
        const std::vector<ProvenInt32Divmod>* sites);

    // True when the `/`/`%` at `span` in the function currently being
    // emitted lowers through the `int32_t` divisor-guard variant: the i386
    // target is active and the verifier proved this exact (function, span)
    // site's operands in range.
    [[nodiscard]] bool is_narrowed_divmod(Span span) const;

    void set_hosted_mode(bool hosted);

    void set_baked_caps(const std::set<std::string>& caps);

    void set_baked_seed(std::optional<std::uint64_t> seed);

    // "hosted target" for the hosted emitter, "freestanding target"
    // otherwise: shared rejection messages name the active target.
    [[nodiscard]] std::string_view target_label() const;

    // Box<[T]> (issues #353/#354): true when runnable code needs the
    // bounded arena runtime emitted into the prologue. Ghost functions
    // are erased, so their Box surface needs no runtime.
    [[nodiscard]] bool program_uses_box(const Program& program);

    void reject_builtin_function_decls(const Program& program);

    void emit_nominal_forward_decls(const Program& program);

    void emit_function_definitions(const Program& program);

    CodegenResult run(const Program& program);

  private:
    const Program* program_ = nullptr;
    CWriter writer_;
    std::vector<Diagnostic> diags_;

    // Expression types recorded by the type checker; used to type a float
    // literal as F32 or F64 (issue #305 phase F2). Null when the caller had no
    // type information, in which case an untyped float literal is F64 (the
    // type checker's defaulting rule).
    const curlee::types::TypeInfo* type_info_ = nullptr;

    // Id of the Expr currently being emitted; its node types do not carry the
    // id themselves, but TypeInfo is keyed by it.
    std::size_t current_expr_id_ = 0;

    // True for `--arch i386`: F32/F64 are rejected before emission (§5.5).
    // The x86_64 `curlee build --link` kernel target used to reject floats
    // the same way (its boot flag set was -mno-sse -mno-sse2); since issue
    // #314 the boot stub enables SSE (CR4.OSFXSR), so x86_64 link kernels
    // compile with SSE2 and agree with the verified VM.
    bool i386_target_ = false;
    // Latch: report the no-SSE float rejection exactly once, at the first
    // float use (a precise span), rather than once per lowering site.
    bool float_reject_reported_ = false;

    // Set while emitting bodies (see run's two-pass tail): whether any
    // integer `/`/`%` was wrapped with the divisor guard, and so whether
    // the prologue must declare curlee_panic and define the helper.
    bool uses_divmod_guard_ = false;

    // Same idea as uses_divmod_guard_, for `/`/`%` sites whose operands
    // proved in int32 range (see is_narrowed_divmod): the prologue defines
    // the `int32_t` guard variant instead for those sites.
    bool uses_divmod_guard32_ = false;

    // (start, end) byte-span keys of array accesses that need a runtime
    // bounds guard (set_unproven_array_accesses); empty unless the caller
    // supplied them, so pre-existing callers (and their golden output) are
    // unaffected.
    std::set<std::pair<std::size_t, std::size_t>> unproven_spans_;

    [[nodiscard]] bool is_unproven_access(Span span) const;

    // Same idea as unproven_spans_, for a narrowing store's range guard
    // (set_unproven_narrowing_stores); the element kind is the value, since
    // the guard's bound depends on it.
    std::map<std::pair<std::size_t, std::size_t>, curlee::types::TypeKind>
        unproven_narrowing_spans_;

    // (function, start, end) keys of Int lets the verifier proved stay in
    // int32 range (set_proven_int32_lets); consulted only for the i386
    // target, so the x86-64 output never changes.
    std::set<std::tuple<std::string, std::size_t, std::size_t>>
        narrowed_int32_lets_;

    // Same idea as narrowed_int32_lets_, for `/`/`%` sites lowered through
    // the `int32_t` divisor-guard variant (set_proven_int32_divmods).
    std::set<std::tuple<std::string, std::size_t, std::size_t>>
        narrowed_int32_divmods_;

    [[nodiscard]] std::optional<curlee::types::TypeKind>
    unproven_narrowing_kind(Span span) const;

    // True when any unproven narrowing store targets U8/U16/U32: those
    // reuse curlee_bounds_guard (its bound fits int64_t for all three).
    [[nodiscard]] bool has_narrowing_bound_guard() const;

    // True when any unproven narrowing store targets U64: its bound
    // (2^64 - 1) does not fit int64_t, so it needs its own nonneg-only
    // guard (curlee_nonneg_guard) instead of curlee_bounds_guard.
    [[nodiscard]] bool has_narrowing_nonneg_guard() const;

    /** @brief True when this target compiles the emitted C without SSE. */
    [[nodiscard]] bool float_rejected() const;

    std::unordered_map<std::string_view, const StructDecl*> structs_;
    std::unordered_map<std::string_view, const EnumDecl*> enums_;
    // Typestate machines (issue #263): nominal types introduced by `state`
    // declarations. They lower to opaque placeholder structs (the state is
    // compile-time only; the value is an uninterpreted handle at runtime).
    std::unordered_set<std::string_view> state_machines_;
    std::unordered_set<std::string_view> function_names_;

    // Phys<T> variables in the current function: name -> element kind.
    // A Phys value is either a literal (phys<U32>(0xADDR)) whose address is
    // embedded at the read()/write() site, or a parameter (`uintN_t*`) whose
    // read()/write() dereferences the pointer parameter.
    struct PhysVar
    {
        std::string_view element_kind;
        // Literal address text when bound from phys<U>(addr); empty when the
        // value is a Phys parameter (dereference the parameter pointer).
        std::string addr_text;
    };

    std::unordered_map<std::string_view, PhysVar> phys_vars_;

    // Ref-array parameter lengths, keyed by parameter name. A value beginning
    // with `__curlee_slice_len_` is the hidden runtime length parameter for a
    // slice; fixed arrays retain their compile-time literal length.
    // guard_index's usual `sizeof(base)/sizeof(base[0])` trick only works
    // for a genuine C array — a ref parameter lowers to a POINTER
    // (params_c_list), so `sizeof` would give the pointer's own size, not
    // the array's length. Consulted there instead for any name in this map.
    std::unordered_map<std::string_view, std::string> ref_array_param_lens_;

    // Box<[T]> bindings in scope: name -> element type name as spelled
    // ("Int"/"U8"/"U16"/"U32"/"U64"). Saved/restored per block like
    // ref_array_param_lens_ so shadowing keeps the lexical element kind.
    std::unordered_map<std::string_view, std::string_view> box_vars_;

    // C return type of the function currently being emitted ("" outside a
    // function). Used to guard against emitting `return <expr>;` from a
    // void-mapped return type.
    std::string current_return_c_type_;

    // Name of the function currently being emitted ("" outside a function).
    // Attached to diagnostics so the CLI can resolve the owning source file
    // for spans that collide across imported files.
    std::string current_function_name_;

    // Hosted mode (`curlee build --target hosted-c`): String is
    // storable, the hosted IO builtins lower to runtime/rt_hosted.h
    // calls, and every gated builtin use must carry its capability
    // in baked_caps_ (the `--cap` set), or the build fails.
    bool hosted_ = false;
    std::set<std::string> baked_caps_;
    std::optional<std::uint64_t> baked_seed_ = std::nullopt;

    // True when the hosted build baked `cap`.
    [[nodiscard]] bool baked_cap_granted(std::string_view cap) const;

    // Push "capability not granted: <cap>" when the hosted build did
    // not bake it (mirrors the `run` gate message).
    bool require_baked_cap(std::string_view cap, Span span);

    // True when the type checker typed the expression as String.
    [[nodiscard]] bool is_string_expr(const Expr& expr) const;

    // Hosted `String + String`: the type checker types the Plus node
    // itself as String, so one check on the result suffices (mixed
    // shapes never reach codegen). Returns the concatenation call,
    // or nullopt for anything else.
    std::optional<std::string> try_emit_hosted_string_add(
        const Expr& expr);

    // Shared arity gate for the hosted builtins below (the type
    // checker enforces arities before codegen; this is defense in
    // depth for directly-constructed programs).
    bool check_hosted_arity(const CallExpr& expr, Span span,
                            const std::string& name, std::size_t want);

    // One small emitter per hosted builtin family (see
    // emit_hosted_builtin_call): keeps each within the size budget.
    std::optional<std::string> emit_hosted_print(const CallExpr& expr,
                                                 Span span);
    std::optional<std::string> emit_hosted_read_line(const CallExpr& expr,
                                                     Span span);
    std::optional<std::string> emit_hosted_fs_read(const CallExpr& expr,
                                                   Span span);
    std::optional<std::string> emit_hosted_fs_write(const CallExpr& expr,
                                                     Span span);
    std::optional<std::string> emit_hosted_tty(const CallExpr& expr,
                                                Span span,
                                                const NameExpr& callee_name);
    std::optional<std::string> emit_hosted_rng(const CallExpr& expr,
                                               Span span);

    // Hosted IO builtins (`print`, `__read_line`, `__fs_*`,
    // `__tty_*`, `__rng_next_int`) lower to runtime/rt_hosted.h
    // calls with the capability argument dropped. Returns the call
    // text, or nullopt when the callee is not a capability-gated
    // hosted builtin (shared builtins lower exactly as on the
    // freestanding target; anything else hosted-rejected is
    // diagnosed here).
    std::optional<std::string> emit_hosted_builtin_call(
        const CallExpr& expr, Span span, const NameExpr& callee_name);

    // A type is storable in C if it lowers to a real C type (not `void`).
    // Capabilities, Phys<T>, Unit, String, Vec, Set all lower to `void` and
    // cannot appear in a storage position (struct field / enum payload /
    // let). The hosted target is the one exception: String lowers to
    // `curlee_str` there (see type_is_storable).
    // Fixed-size arrays (`[T; N]`) are storable ONLY as local `let` bindings
    // (issue #278), while slices are parameter-only. Struct fields, enum
    // payloads and return types reject both (type_is_storable returns false
    // for arrays and slices so those call
    // sites emit the standard rejection diagnostic with the array-specific
    // note below).
    bool type_is_storable(const curlee::parser::TypeName& type_name) const;

    // Silently falling through to void would emit invalid C
    // (e.g. a String parameter becomes `void s`; a Unit struct field
    // becomes an empty struct). We collect a diagnostic instead.
    void reject_unsupported_type(const curlee::parser::TypeName& type_name,
                                 Span span,
                                 std::string_view context);

    // Push a diagnostic tagged with the function currently being emitted, so
    // the CLI can resolve the owning source file for spans that collide across
    // imported files (spans are per-file byte offsets).
    void push_error(Span span, std::string message);

    /**
     * @brief Reject F32/F64 on a freestanding target without SSE.
     *
     * Reported once, at the first float use, with that use's span.
     *
     * i386 (issue #305 §5.5) has two independently sufficient reasons: (1) the
     * boot path disables SSE (scripts/freestanding_ci.sh) and x87 evaluates
     * float/double at 80-bit excess precision, which invalidates the
     * single-rounding error model; (2) int64_t <-> double conversions need
     * libgcc soft-float helpers that runtime/libgcc32_helpers.c does not ship.
     * Lifting this is phase F5.
     *
     * The x86_64 `build --link` target used to reject here too (same
     * single-rounding problem: the boot flag set was `-mno-sse -mno-sse2`,
     * measured on an F32 chain as 0x…e254d851 under x87 vs 0x…e254d850 for
     * the VM and an SSE compile). Issue #314 enabled SSE on the boot path
     * (crt0.S sets CR4.OSFXSR), so x86_64 link kernels compile with SSE2
     * and no longer reject.
     */
    void reject_float_for_no_sse(Span span);

    void collect_decls();

    bool
    is_import_qualifier(const std::vector<std::string_view>& qual) const;

    // Reject function signatures whose parameter or return types have no valid
    // C representation on the freestanding target. Runs before ANY emission so
    // no partial/malformed C is produced.
    void validate_function_params(const Function& f);

    void validate_function_return(const Function& f);

    void validate_signatures(const Program& program);

    void emit_prologue(bool uses_port_io, bool uses_bounds_guard,
                       bool uses_nonneg_guard, bool uses_box);

    // Bounded Box arena (issues #353/#354): 1 MiB of storage, at most
    // 64 live slots, and an 8-byte budget unit per element matching the
    // VM budget in src/vm/vm.cpp (131072 elements). Allocation is
    // first-fit over byte offsets aligned to 8 bytes, with slot reuse
    // after free. A failed allocation (negative/over-budget length, no
    // slot, no budget, or no contiguous extent) yields a consumable
    // descriptor with ok == 0 and length 0, exactly like the VM; it
    // never traps. Element access validates the descriptor's slot and
    // generation and bounds-checks the index before a byte-wise
    // representation copy, mirroring the VM's ArrayGet/ArraySet checks.
    void emit_box_runtime();

    void emit_box_alloc_placement_scan();

    void emit_box_alloc_raw();

    void emit_box_accessors();

    void emit_box_kind(const char* suffix, const char* c_type,
                       const char* size, const char* max_text);

    // A `while` loop with no invariant/decreases contract is checked against
    // its entry state only (docs/loop-contracts.md), so an index — or,
    // reused for a narrowing store into U8/U16/U32 (whose upper bound fits
    // int64_t: 256/65536/4294967296), a value — the verifier could not
    // prove sound for every iteration gets a runtime guard here instead of
    // a compile-time-only proof.
    void emit_bounds_guard_helper();

    // A narrowing store into a U64 array element needs only `v >= 0`: its
    // upper bound (2^64 - 1) exceeds int64_t, so curlee_bounds_guard's
    // `len` parameter cannot express it (int64_t's own max already fits
    // U64's range, hence no upper check is needed at all).
    void emit_nonneg_guard_helper();

    // The integer divisor guard (issue #326): a zero divisor traps the
    // freestanding target with SIGFPE, as does `INT64_MIN / -1` (and
    // `%`), which is undefined behavior in C. Every emitted `/`/`%`
    // goes through this helper, so neither case can reach the raw
    // operator. One helper covers both operators via `is_mod`; a call
    // evaluates each operand exactly once.
    void emit_divmod_guard_helper();

    // The `int32_t` divisor-guard variant (issue #358): same contract as
    // emit_divmod_guard_helper, with the overflow case at `INT32_MIN / -1`
    // instead. Emitted only when a proven-in-range site selected it (see
    // uses_divmod_guard32_).
    void emit_divmod_guard32_helper();

    // Emit the x86 port I/O builtins as `static inline` helpers wrapping the
    // `in`/`out` instructions. Helpers (rather than raw `__asm__` at each call
    // site) keep the emitted C valid under -std=c11: a value-returning `in`
    // cannot be expressed as an inline-asm expression without GNU statement
    // expressions. The "Nd" constraint uses an 8-bit immediate for ports in
    // 0..255 and the DX register otherwise, so constant ports stay constant
    // while the emitted call sites remain plain C function calls.
    void emit_port_io_helpers();

    // Emit forward declarations for every internal function so calls can
    // reference functions defined later in the translation unit (C requires a
    // declaration before use; no implicit declarations in strict C).
    void emit_forward_decls();

    // -----------------------------------------------------------------------
    // Type resolution
    // -----------------------------------------------------------------------

    static std::string box_suffix_for_elem(std::string_view elem);

    std::string c_type_for_type_name(
        const curlee::parser::TypeName& type_name);

    // -----------------------------------------------------------------------
    // Type declarations
    // -----------------------------------------------------------------------

    // Emit a complete placeholder definition for a nominal type whose
    // fields/payloads were all rejected. The `int _unused;` member keeps the
    // struct non-empty (C forbids empty structs) and makes the type complete,
    // so other definitions referencing it by value stay well-formed. The
    // accompanying diagnostics are what actually fail the build; this only
    // keeps the (discarded) text from leaking invalid C.
    void emit_placeholder_struct(std::string_view name);

    void emit_struct_decl(const StructDecl& s);

    // Enums are lowered to a struct with a tag field and, when any variant
    // carries a payload, a payload union. Variant tags are emitted as enum
    // constants. When no variant has a payload the union is omitted entirely
    // (an empty union is invalid C).
    void emit_enum_decl(const EnumDecl& e);

    // Nominal types referenced by value by a struct field or enum payload.
    // Returns the set of nominal type names `type_name` depends on (those it
    // must come after in the emitted C so its fields/payloads are complete).
    std::unordered_set<std::string> nominal_dependencies(
        const curlee::parser::TypeName& type_name) const;

    // Emit struct/enum definitions in dependency order so that a by-value
    // field/payload referencing another nominal type is always complete at the
    // point of use. The forward typedefs only make tag names usable for
    // pointers; C requires complete types for by-value members.
    void collect_nominal_dependency_graph(
        std::vector<std::string>& names,
        std::unordered_map<std::string,
                           std::unordered_set<std::string>>& deps_of);

    bool report_nominal_dependency_cycle(
        const std::vector<std::string>& names,
        const std::unordered_set<std::string>& emitted);

    bool emit_nominal_types_in_order(const std::vector<std::string>& order);

    bool emit_types_in_dependency_order();

    // -----------------------------------------------------------------------
    // Functions
    // -----------------------------------------------------------------------

    // Module-level mutable state (issue #287): each `static name: T = expr;`
    // lowers to a file-scope C `static` variable — `static <C type> name =
    // <init>;` for scalars, `static <elem> name[N] = { ... };` for arrays.
    // File-scope `static` is exactly the linkage model Curlee models: the
    // storage is initialized once, is private to this translation unit (the
    // MVP has no cross-module extern mechanism), and persists across separate
    // calls into the module. A local `let` shadowing a static emits the same
    // raw name, which C resolves to the local (shadowing semantics match).
    //
    // `extern static name: T = expr;` (issue #297) is the EXTERNAL-linkage
    // form: the emitted C drops `static` entirely (plain file-scope
    // global, default external linkage) and keeps the identifier verbatim, so
    // hand-written boot assembly or C linked into the same final image can
    // write the symbol before `curlee_main` runs and Curlee reads it back via
    // a normal name reference. The initializer is the default value (e.g. 0
    // for the PVH build that has no boot.S).
    // Issue #311: an ingested module-level static array emits a REAL braced
    // initializer list (`static uint8_t w[16] = {1, 2, 3};`) instead of the
    // `[v; N]` repeat form. Ingestion is deliberately NOT subject to the
    // 4096-element repeat-list cap above: its own documented ceilings (65536
    // elements / 512 KiB payload, enforced by the reader) are the limit. Note
    // PVH load-size risk: a literal list lands in `.data`/`.rodata`, unlike
    // the `{0}` zero-fill the freestanding CI exercises (spec §4.5, §10).
    [[nodiscard]] std::string
    braced_initializer_from_ingest(const ArrayLiteralExpr& arr,
                                  const curlee::parser::TypeName& type) const;

    // List-literal counterpart of braced_initializer_from_ingest: each
    // element is a compiled expression, not a decoded constant (this
    // ticket). Not `const`: emit_expr_as_text can push a diagnostic.
    [[nodiscard]] std::string
    braced_initializer_from_list(const ArrayLiteralExpr& arr);

    // The C linkage/mutability qualifier for a module-level static: no
    // keyword for `extern static` (external linkage), `static const` for
    // an immutable `const` array (this ticket), `static` otherwise.
    [[nodiscard]] static std::string static_qualifier(const StaticVarDecl& s);

    bool emit_static_ingest_array(const StaticVarDecl& s,
                                      const std::string& elem_c,
                                      const std::string& len,
                                      const ArrayLiteralExpr& arr);

    bool emit_static_list_array(const StaticVarDecl& s,
                                const std::string& elem_c,
                                const std::string& len,
                                const ArrayLiteralExpr& arr);

    bool emit_static_repeat_array(const StaticVarDecl& s,
                                  const std::string& elem_c,
                                  const std::string& len,
                                  const ArrayLiteralExpr* arr);

    bool emit_static_array(const StaticVarDecl& s);

    bool emit_static_scalar(const StaticVarDecl& s);

    void emit_statics();

    void recheck_param_types(const Function& fn);

    void track_special_params(const Function& fn);

    void track_ref_array_param_lens(const Function& fn);

    void emit_slice_param_guards(const Function& fn);

    void emit_function(const Function& fn, bool is_main);

    std::string return_c_type(const Function& fn);

    static std::string slice_length_param_name(const Function& fn,
                                               std::size_t parameter_index);

    // Capability parameters are dropped from the C parameter list (they carry
    // no runtime value on the freestanding target; the host gates authority at
    // the entry boundary). Phys<T> parameters become `uintN_t*` pointer
    // parameters; read()/write() on such a parameter dereference the pointer.
    std::string params_c_list(const Function& fn);

    // -----------------------------------------------------------------------
    // Statements
    // -----------------------------------------------------------------------

    void emit_block_stmts(const curlee::parser::Block& block);

    void emit_stmt(const Stmt& stmt);

    void emit_stmt_node(const GhostLetStmt&, Span);

    void track_let_array_length(const LetStmt& stmt, Span span);

    void emit_box_let(const LetStmt& stmt, Span span);

    void emit_let_ingest_array(const LetStmt& stmt, Span span);

    void emit_let_list_array(const LetStmt& stmt, Span span,
                             const std::string& elem_c,
                             const std::string& len,
                             const ArrayLiteralExpr& arr);

    void emit_let_repeat_array(const LetStmt& stmt, Span span,
                              const std::string& elem_c,
                              const std::string& len,
                              const ArrayLiteralExpr* arr);

    void emit_let_array(const LetStmt& stmt, Span span);
    void emit_let_scalar(const LetStmt& stmt, Span span);

    void emit_stmt_node(const LetStmt& stmt, Span span);

    void emit_stmt_node(const ReturnStmt& stmt, Span span);

    void emit_stmt_node(const ExprStmt& stmt, Span span);

    void emit_stmt_node(const AssignStmt& stmt, Span span);

    // codegen has no SourceFile/line-map (codegen.h documents the emitted
    // C's only dependency as <stdint.h>, and a freestanding kernel has no
    // source text to consult at run time either), so this names the
    // enclosing function and the access's byte offset in its source file
    // instead of a file:line:col; `curlee check --strict-loops` reports the
    // same access at its exact location.
    std::string bounds_guard_message(std::string_view array_name,
                                     Span span) const;

    // Wraps an already-emitted index expression with the runtime bounds
    // guard when the verifier could not prove it sound for every loop
    // iteration; otherwise returns it unchanged. `base` is the emitted
    // array text, reused for the guard's `len` argument
    // (`sizeof(base)/sizeof(base[0])` — the array's own declared C size, so
    // the guard can never disagree with the actual storage) — EXCEPT for a
    // `&[T; N]` / `&mut [T; N]` parameter (this ticket), which lowers to a
    // POINTER: `sizeof` there would give the pointer's own size, not the
    // array's length, so ref_array_param_lens_ supplies the declared N as
    // a literal instead.
    std::string guard_index(Span span, const std::string& base,
                            const std::string& index,
                            std::string_view array_name);

    // Same rationale as bounds_guard_message, for a narrowing store's
    // range guard instead of an array index's bounds guard.
    std::string narrowing_guard_message(std::string_view array_name, Span span,
                                        curlee::types::TypeKind kind) const;

    // Wraps an already-emitted value expression with the runtime range
    // guard when the verifier could not prove it fits the target array's
    // unsigned element width for every loop iteration; otherwise returns
    // it unchanged. U8/U16/U32 reuse curlee_bounds_guard (their upper bound
    // fits int64_t); U64's (2^64 - 1) does not, so it uses the dedicated
    // curlee_nonneg_guard instead (see emit_nonneg_guard_helper).
    std::string guard_narrowing_value(Span span, const std::string& value,
                                      std::string_view array_name);

    // Wraps an already-emitted `/`/`%` operand pair with the runtime
    // divisor guard (issue #326), recording that the prologue must
    // define the helper. Float division is untouched (see
    // is_float_divmod).
    std::string guard_divmod(Span span, const std::string& lhs,
                             const std::string& rhs, bool is_mod,
                             std::size_t expr_id);

    // `arr[i] = v;` is a plain C array element write: the array binding
    // lowered to `T arr[N];` and the index/value are ordinary
    // expressions. `arr[i].field = v;` (an array of structs) is the same
    // C, plus a field access C already supports natively on an indexed
    // struct array element — the bounds guard is unaffected, since it
    // only ever depends on the index and the array's length.
    void emit_stmt_node(const IndexAssignStmt& stmt, Span span);

    // A Curlee `{ ... }` block is a lexical scope (the resolver, type checker
    // and verifier all push a scope for it), so the emitted C must be a
    // compound statement — NOT inlined into the enclosing scope. Inlining
    // flattened two same-named shadowed declarations (e.g. `let q: [T; N]` in
    // a nested block shadowing an outer `q`) into one C scope and produced
    // `redefinition of 'q'` (issue #286 review round 1, inherited from #278).
    void emit_stmt_node(const BlockStmt& stmt, Span span);

    // `unsafe { ... }` is likewise a lexical scope in Curlee (the verifier
    // checks its body in a pushed scope), so emit a C compound statement to
    // preserve shadowing semantics in the generated C (issue #286 review
    // round 1).
    void emit_stmt_node(const UnsafeStmt& stmt, Span span);

    void emit_stmt_node(const IfStmt& stmt, Span span);

    // Renders a `for`-desugared loop's `continue_step` (exactly one
    // `AssignStmt`, e.g. `i = i + 1`) as a bare C expression with no
    // trailing ';' — the third clause of a C `for (; cond; step)`.
    [[nodiscard]] std::string emit_continue_step_expr(
        const Block& continue_step);

    void emit_stmt_node(const WhileStmt& stmt, Span span);

    void emit_stmt_node(const BreakStmt&, Span span);

    void emit_stmt_node(const ContinueStmt&, Span span);

    void emit_stmt_node(const MatchStmt& stmt, Span span);

    curlee::parser::TypeName payload_type(
        const curlee::parser::MatchArmPattern& pattern);

    // -----------------------------------------------------------------------
    // Expressions
    // -----------------------------------------------------------------------

    std::string emit_expr_as_text(const Expr& expr);

    std::string emit_expr_node(const IntExpr& expr, Span span);

    // Float literal (issue #305 phase F2). Emitted in the shortest decimal
    // spelling that round-trips through the C compiler at the literal's
    // contextually inferred width: an F32 literal carries the `f` suffix (and
    // is parsed as a float first, so C never double-rounds it through a double
    // literal). A literal that is not finite is a hard error rather than an
    // `inf` spelling the front-end never accepted.
    std::string emit_expr_node(const FloatExpr& expr, Span span);

    std::string emit_expr_node(const BoolExpr& expr, Span span);

    std::string emit_expr_node(const StringExpr&, Span span);

    std::string emit_expr_node(const NameExpr& expr, Span span);

    std::string emit_expr_node(const GroupExpr& expr, Span span);

    std::string emit_expr_node(const UnaryExpr& expr, Span span);

    std::string emit_expr_node(const BinaryExpr& expr, Span span);

    std::string emit_expr_node(const MemberExpr& expr, Span span);

    // Enum variant value: `Enum::Variant` -> `((curlee_Enum){ .tag =
    // curlee_Enum_Variant })`. When used in a tag comparison context the
    // callers (variant_is / match) compare `.tag` against the raw constant.
    std::string emit_expr_node(const ScopedNameExpr& expr, Span span);

    // The bare tag constant for an enum variant (used in `.tag` comparisons).
    std::string emit_variant_tag_ref(const ScopedNameExpr& expr);

    // `.name = value` for one field of a struct literal, or nullopt after
    // a diagnostic when the field is missing or fails to emit.
    std::optional<std::string> emit_struct_field_init(
        const StructLiteralExpr& expr, std::string_view field_name, Span span);

    // Every field's init, in declaration order, comma separated.
    std::optional<std::string> emit_struct_field_inits(
        const StructLiteralExpr& expr, const StructDecl& decl, Span span);

    // `{ .x = ..., .y = ... }`: the brace form of a struct literal, used
    // inside a compound literal and, on its own, as a constant static
    // initializer. nullopt after a diagnostic.
    std::optional<std::string> emit_struct_literal_braces(
        const StructLiteralExpr& expr, Span span);

    std::string emit_expr_node(const StructLiteralExpr& expr, Span span);

    // The repeat value of a static array initializer as C text. A struct
    // literal is written as a plain brace initializer: a compound literal
    // is not a constant expression in ISO C, which a static initializer
    // requires.
    std::string emit_static_repeat_value(const curlee::parser::Expr& value);

    const curlee::parser::Expr* find_field_value(
        const StructLiteralExpr& literal,
                                                 std::string_view field_name);

    std::string emit_enum_constructor(const ScopedNameExpr& scoped,
                                      const Expr* payload,
                                      Span span);

    // The payload TypeName for a variant, or nullptr if it has none.
    const curlee::parser::TypeName* variant_payload_type(
        const ScopedNameExpr& variant) const;

    std::optional<std::string> emit_len_call(const CallExpr& expr, Span span);

    std::string emit_box_builtin_call(const NameExpr& callee_name,
                                      const CallExpr& expr, Span span);

    std::optional<std::string> emit_float_conv_call(
        const NameExpr& callee_name, const CallExpr& expr, Span span);

    std::string emit_variant_is_call(const CallExpr& expr, Span span);

    std::string emit_variant_unwrap_call(const CallExpr& expr, Span span);

    std::optional<std::string> try_emit_named_builtin_call(
        const CallExpr& expr, Span span, const NameExpr& callee_name);

    std::optional<std::string> try_emit_enum_ctor_call(
        const CallExpr& expr, Span span);

    void reject_python_ffi_call(const CallExpr& expr, Span span);

    std::optional<std::string_view> resolve_freestanding_callee(
        const CallExpr& expr, Span span);

    const Function* check_call_target(std::string_view callee_fn_name,
                                      const CallExpr& expr, Span span);

    bool append_call_arg(std::string& out, const CallExpr& expr, Span span,
                         const Function& callee, std::size_t i,
                         bool& first_arg);

    std::string emit_expr_node(const CallExpr& expr, Span span);

    const Function* find_function(std::string_view name) const;

    // Emit a Phys<T> argument to a function that takes a `uintN_t*` parameter:
    // a phys<U>(addr) literal passes the address cast; a named Phys binding or
    // parameter passes the name (the callee dereferences it).
    std::string emit_phys_arg(const Expr& arg, Span span);

    bool variant_has_payload(const ScopedNameExpr& variant);

    // `phys<U>(0xADDR)` records the variable and produces a C expression that
    // evaluates to the base address. read()/write() handle the deref.
    std::string emit_expr_node(const PhysExpr& expr, Span span);

    // Resolve a Phys read/write base to (element kind, deref text).
    // A literal base (phys<U>(addr)) embeds the address; a named binding whose
    // addr_text is set (bound from phys<U>(addr)) also embeds it; a Phys
    // parameter (addr_text empty) dereferences the pointer parameter.
    // `verb` is used for diagnostics ("read" / "write").
    bool resolve_phys_base(const Expr& base, std::string_view verb,
                           Span span, std::string_view& element_kind,
                           std::string& deref_text);

    // True when the deref text dereferences a pointer parameter rather than a
    // literal address (i.e. it starts with `*(`).
    static bool is_param_deref_text(const std::string& deref_text);

    // Phys read: `(*(volatile uint32_t*)(0xADDR))` or `*param`.
    std::string emit_expr_node(const PhysReadExpr& expr, Span span);

    // Phys write: `(*(volatile uint32_t*)(0xADDR)) = (v);` or `*param = (v);`.
    std::string emit_expr_node(const PhysWriteExpr& expr, Span span);

    // Indexed element read: `q[i]` lowers to `(q)[(i)]`. The array binding
    // was emitted as a plain C array by the let path (issue #278). An
    // unproven index (see guard_index) is wrapped with the runtime bounds
    // guard instead.
    std::string emit_expr_node(const IndexExpr& expr, Span span);

    // Array repeat literal `[v; N]` in a value position. The freestanding
    // target only supports it as a `let` initializer (handled by the array-let
    // path in emit_stmt_node(const LetStmt&)); anywhere else the front-end has
    // rejected it, so this is defense in depth.
    std::string emit_expr_node(const ArrayLiteralExpr&, Span span);

    // x86 port I/O builtins lower to calls of the prologue helpers with the
    // port argument embedded: `curlee_port_inb((uint16_t)(0x3FD))` for a
    // constant port, `curlee_port_inw((uint16_t)(io_base + 0x0C))` for a
    // runtime port (issue #276). The "Nd" asm constraint uses an 8-bit
    // immediate for constant ports in 0..255 and the DX register otherwise,
    // so runtime ports automatically emit the DX-register form — the helpers
    // need no change.
    std::string emit_expr_node(const PortIOExpr& expr, Span span);

    // Runtime-address physical memory read (issue #279):
    // `phys_read_u8(addr)` -> `(*(volatile uint8_t*)(uintptr_t)(addr))`,
    // `phys_read_u16(addr)` -> `(*(volatile uint16_t*)(uintptr_t)(addr))`,
    // `phys_read_u32(addr)` -> `(*(volatile uint32_t*)(uintptr_t)(addr))`,
    // `phys_read_u64(addr)` -> `(*(volatile uint64_t*)(uintptr_t)(addr))`.
    // The address is a general Int/U64 expression (a runtime value such as
    // the boot-stub-captured multiboot2 info base plus a mutable byte cursor),
    // so the C text embeds the expression, mirroring how a runtime port emits
    // its expression into the helper call.
    std::string emit_expr_node(const RuntimePhysReadExpr& expr, Span span);

    // Runtime-address physical memory write (issue #285):
    // `phys_write_u8(addr, v)` ->
    //     `(*(volatile uint8_t*)(uintptr_t)(addr)) = (v);`,
    // `phys_write_u16(addr, v)` ->
    //     `(*(volatile uint16_t*)(uintptr_t)(addr)) = (v);`,
    // `phys_write_u32(addr, v)` ->
    //     `(*(volatile uint32_t*)(uintptr_t)(addr)) = (v);`,
    // `phys_write_u64(addr, v)` ->
    //     `(*(volatile uint64_t*)(uintptr_t)(addr)) = (v);`.
    // Address is a general Int/U64 expression; value is the matching
    // unsigned width, mirroring the phys_read_* codegen (issue #279) with the
    // load mirrored to a store.
    std::string emit_expr_node(const RuntimePhysWriteExpr& expr, Span span);

    // Address-of a Curlee-owned fixed-size array (issue #286):
    // `addr_of(arr)` -> `(int64_t)(uintptr_t)(arr)`. The array binding was
    // emitted as a plain C array (`T arr[N];` for a local let or `static T
    // arr[N]` for a module-level static), and the C array name decays to a
    // pointer to its first byte, so the cast yields the storage's address.
    // The kernel runs with identity paging (crt0.S maps the first 2 MiB
    // identity), so virtual == physical: the value is the PHYSICAL address
    // the DMA descriptor needs. Int lowers to int64_t, so the expression is
    // Int-typed and usable wherever an Int address is (phys_read_*/write_*
    // addresses, `>> 12` PFN arithmetic, and Int -> U64 widening for a
    // descriptor's U64 addr field).
    std::string emit_expr_node(const AddrOfExpr& expr, Span span);

    // Checked pointers (issue #340): `ptr_of(arr)` emits exactly like
    // `addr_of(arr)` (the storage address as `int64_t`); `ptr_read(p)`
    // emits a volatile element-sized load through the pointer (the bounds
    // were proved, so no guard is emitted — like the runtime phys reads);
    // `ptr_addr(p)` reuses the pointer's address text unchanged.
    std::string emit_expr_node(const PtrOfExpr& expr, Span span);
    std::string emit_expr_node(const PtrReadExpr& expr, Span span);
    std::string emit_expr_node(const PtrAddrExpr& expr, Span span);

    std::string emit_expr_node(const BoxNewExpr& expr, Span span);

    std::string emit_expr_node(const RefArgExpr& expr, Span);

    // Issue #390: `operand?` is VM-only (like the hosted containers it
    // unwraps). Both C targets reject it with a precise diagnostic.
    std::string emit_expr_node(const TryExpr& expr, Span span);
};

// Hosted bake preconditions, checked before emission (see
// codegen_hosted_c): the RNG seed gate mirrors the `run` gate, baked
// capability names must be plain identifiers (they are embedded in a
// C string literal), and `main` must return Int or Unit (the wrapper
// reports an Int exit code, or 0). Nullopt when the bake is sound.
[[nodiscard]] std::optional<std::vector<Diagnostic>> check_hosted_bake(
    const Program& program, const std::set<std::string>& baked_caps,
    std::optional<std::uint64_t> baked_seed);

// The hosted `int main(void)` tail: bakes the capabilities/seed
// through `curlee_hosted_init`, then runs `curlee_main`. Empty when
// the program has no entry (unreachable after a successful run;
// directly testable).
[[nodiscard]] std::string build_hosted_main(
    const Program& program, const std::set<std::string>& baked_caps,
    std::optional<std::uint64_t> baked_seed);

} // namespace curlee::codegen
