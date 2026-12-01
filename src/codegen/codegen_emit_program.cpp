// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

    void CEmitter::set_type_info(const curlee::types::TypeInfo* type_info)
    {
        type_info_ = type_info;
    }
    void CEmitter::set_freestanding_i386(bool i386) { i386_target_ = i386; }

    void CEmitter::set_unproven_array_accesses(const std::vector<Span>* spans)
    {
        if (spans == nullptr)
        {
            return;
        }
        for (const auto& s : *spans)
        {
            unproven_spans_.insert({s.start, s.end});
        }
    }

    void CEmitter::set_unproven_narrowing_stores(
        const std::vector<UnprovenNarrowingStore>* stores)
    {
        if (stores == nullptr)
        {
            return;
        }
        for (const auto& s : *stores)
        {
            const std::pair<std::size_t, std::size_t> key{s.span.start,
                                                           s.span.end};
            unproven_narrowing_spans_.insert_or_assign(key, s.elem_kind);
        }
    }

    void CEmitter::set_proven_int32_lets(
        const std::vector<ProvenInt32Let>* lets)
    {
        if (lets == nullptr)
        {
            return;
        }
        for (const auto& entry : *lets)
        {
            narrowed_int32_lets_.emplace(entry.function, entry.span.start,
                                         entry.span.end);
        }
    }

    bool CEmitter::is_narrowed_int32(Span span) const
    {
        return narrowed_int32_lets_.count(
                   {current_function_name_, span.start, span.end}) > 0;
    }

    void CEmitter::set_proven_int32_divmods(
        const std::vector<ProvenInt32Divmod>* sites)
    {
        if (sites == nullptr)
        {
            return;
        }
        for (const auto& entry : *sites)
        {
            narrowed_int32_divmods_.emplace(entry.function, entry.span.start,
                                            entry.span.end);
        }
    }

    bool CEmitter::is_narrowed_divmod(Span span) const
    {
        return narrowed_int32_divmods_.count(
                   {current_function_name_, span.start, span.end}) > 0;
    }

    void CEmitter::reject_builtin_function_decls(const Program& program)
    {
        // Defense-in-depth: the front-end rejects user declarations of builtin
        // names (resolver/type-checker), but a directly-constructed Program
        // must not silently pass. This mirrors the front-end guard.
        for (const auto& f : program.functions)
        {
            if (curlee::resolver::is_builtin_call_name(f.name))
            {
                diags_.push_back(
                    error_at(f.span, "cannot declare builtin function '" +
                                         std::string(f.name) + "'"));
                return;
            }
        }
    }

    void CEmitter::emit_nominal_forward_decls(const Program& program)
    {
        // Forward declarations for all nominal types so that struct and enum
        // definitions can reference each other in any order (the type checker
        // allows forward references). These follow the banner + #include.
        for (const auto& s : program.structs)
        {
            writer_.line("typedef struct " + mangle_type_name(s.name) + " " +
                         mangle_type_name(s.name) + ";");
        }
        for (const auto& e : program.enums)
        {
            writer_.line("typedef struct " + mangle_type_name(e.name) + " " +
                         mangle_type_name(e.name) + ";");
        }
        // Opaque state-machine handles (issue #263): forward-declared here,
        // completely defined with the other types below.
        for (const auto& s : program.states)
        {
            writer_.line("typedef struct " + mangle_type_name(s.name) + " " +
                         mangle_type_name(s.name) + ";");
        }
        if (!program.structs.empty() || !program.enums.empty() ||
            !program.states.empty())
        {
            writer_.newline();
        }
    }

    void CEmitter::emit_function_definitions(const Program& program)
    {
        // Function definitions in declaration order (deterministic golden
        // output). Extern functions have no definition: they were already
        // declared via emit_forward_decls (extern ... ;) and the symbol
        // resolves at link time. Ghost functions are verification-only and
        // erased from the C output.
        for (const auto& f : program.functions)
        {
            if (f.is_extern)
            {
                continue;
            }
            if (f.is_ghost)
            {
                continue;
            }
            emit_function(f, f.name == "main");
            if (!diags_.empty())
            {
                return;
            }
        }
    }

    CodegenResult CEmitter::run(const Program& program)
    {
        program_ = &program;

        collect_decls();

        reject_builtin_function_decls(program);
        if (!diags_.empty())
        {
            return diags_;
        }

        // Ghost functions are verification-only, erased before emission;
        // C output. They cannot be `main` (the entry point must be runnable).
        if (!curlee::frontend::check_ghost_main(program, diags_, error_at))
        {
            return diags_;
        }

        const Function* entry =
            curlee::frontend::check_has_main(program, diags_, error_at);
        if (entry == nullptr)
        {
            return diags_;
        }

        // Pre-pass: reject unsupported parameter and return types for ALL
        // functions before emitting anything. This ensures no partial (and
        // possibly malformed) C text is produced when a signature is invalid —
        // e.g. a String parameter would otherwise leak a `void s` into the
        // forward-declaration block before the body-time rejection fired.
        validate_signatures(program);
        if (!diags_.empty())
        {
            return diags_;
        }

        // The port I/O helpers are emitted only when the program uses them,
        // keeping unrelated golden output byte-identical. Likewise the
        // runtime guard helpers: only when there is a span to guard with
        // each (a narrowing store into U8/U16/U32 reuses the bounds guard —
        // see guard_narrowing_value's comment — so only U64 needs its own).
        // The prologue itself is written last (see the tail of run): any
        // `/`/`%` in a body sets uses_divmod_guard_ on the way through
        // guard_divmod, and the prologue must know that before emitting.
        const bool uses_port_io = program_uses_port_io(program);
        const bool uses_box = program_uses_box(program);
        const bool uses_bounds_guard =
            !unproven_spans_.empty() || has_narrowing_bound_guard() ||
            program_uses_slice_params(program);
        const bool uses_nonneg_guard = has_narrowing_nonneg_guard();

        emit_nominal_forward_decls(program);

        // Type definitions in dependency order so that a struct field or enum
        // payload referencing another nominal type by value is always complete
        // at the point of use (the forward typedefs above are only enough for
        // pointers; by-value fields need the complete type).
        if (!emit_types_in_dependency_order())
        {
            return diags_;
        }

        // Opaque state-machine handles (issue #263): complete placeholder
        // structs carrying no state — the typestate is compile-time only.
        for (const auto& s : program.states)
        {
            emit_placeholder_struct(s.name);
        }

        // Module-level mutable state (issue #287): file-scope `static`
        // variables, emitted before the function declarations so every
        // function body sees them.
        emit_statics();
        if (!diags_.empty())
        {
            return diags_;
        }

        // Forward declarations for all functions (C requires declaration
        // before use; no implicit declarations in strict C).
        emit_forward_decls();

        emit_function_definitions(program);
        if (!diags_.empty())
        {
            return diags_;
        }

        // Bodies are done: move them aside, write the prologue (which now
        // knows every helper the bodies need), and append them verbatim.
        CWriter bodies;
        std::swap(writer_, bodies);
        emit_prologue(uses_port_io, uses_bounds_guard, uses_nonneg_guard,
                      uses_box);
        writer_.append_raw(bodies.str());

        return writer_.str();
    }

    [[nodiscard]] bool CEmitter::is_unproven_access(Span span) const
    {
        return unproven_spans_.count({span.start, span.end}) > 0;
    }

    [[nodiscard]] std::optional<curlee::types::TypeKind>
    CEmitter::unproven_narrowing_kind(Span span) const
    {
        const auto it = unproven_narrowing_spans_.find({span.start, span.end});
        if (it == unproven_narrowing_spans_.end())
        {
            return std::nullopt;
        }
        return it->second;
    }

    [[nodiscard]] bool CEmitter::has_narrowing_bound_guard() const
    {
        for (const auto& [key, kind] : unproven_narrowing_spans_)
        {
            if (kind != curlee::types::TypeKind::U64)
            {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool CEmitter::has_narrowing_nonneg_guard() const
    {
        for (const auto& [key, kind] : unproven_narrowing_spans_)
        {
            if (kind == curlee::types::TypeKind::U64)
            {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool CEmitter::float_rejected() const
    {
        return i386_target_;
    }

    void CEmitter::collect_decls()
    {
        for (const auto& s : program_->structs)
        {
            structs_.emplace(s.name, &s);
        }
        for (const auto& e : program_->enums)
        {
            enums_.emplace(e.name, &e);
        }
        for (const auto& s : program_->states)
        {
            state_machines_.insert(s.name);
        }
        for (const auto& f : program_->functions)
        {
            function_names_.insert(f.name);
        }
    }

    void CEmitter::validate_function_params(const Function& f)
    {
        // Parameters: Phys<T> is fine (uintN_t*); capabilities are dropped;
        // Unit/Vec/Set are rejected (String too, except on the hosted
        // target). `&[T; N]` / `&mut [T; N]` (this ticket) is also fine,
        // mirroring Phys<T> — both lower to a pointer (params_c_list),
        // which type_is_storable does not model.
        for (const auto& p : f.params)
        {
            if (p.type.is_box)
            {
                if (f.is_extern)
                {
                    diags_.push_back(error_at_function(
                        f.name, p.span,
                        "Box<[T]> cannot cross an extern boundary in " +
                            std::string(target_label())));
                }
                continue;
            }
            if (p.type.is_capability || p.type.name == "Phys" ||
                p.type.is_ref)
            {
                continue;
            }
            if (!type_is_storable(p.type))
            {
                diags_.push_back(error_at_function(
                    f.name, p.span,
                    "parameter '" + std::string(p.name) +
                        "' of function '" + std::string(f.name) +
                        "': type '" + std::string(p.type.name) +
                        "' is not supported in " +
                        std::string(target_label())));
            }
        }
    }

    void CEmitter::validate_function_return(const Function& f)
    {
        // Return type: Phys<T> lowers to void and cannot carry a returned
        // value, so it is rejected. Unit is fine (it lowers to void; the
        // function ends with a bare `return;` or falls off the end).
        // String/Vec/Set returns are rejected as non-storable.
        if (!f.return_type.has_value())
        {
            return;
        }
        const auto& rt = *f.return_type;
        if (rt.is_box)
        {
            if (f.is_extern)
            {
                diags_.push_back(error_at_function(
                    f.name, f.span,
                    "Box<[T]> cannot cross an extern boundary in "
                    "freestanding target"));
            }
        }
        else if (rt.name == "Phys")
        {
            // Each target spells its own message with plain literals (no
            // temporary strings), so both diagnostics stay covered.
            if (hosted_)
            {
                diags_.push_back(error_at_function(
                    f.name, f.span,
                    "function '" + std::string(f.name) +
                        "' has return type 'Phys' which cannot be returned "
                        "in hosted target (Phys<T> has no storable "
                        "representation)"));
            }
            else
            {
                diags_.push_back(error_at_function(
                    f.name, f.span,
                    "function '" + std::string(f.name) +
                        "' has return type 'Phys' which cannot be returned "
                        "in freestanding C (Phys<T> has no storable "
                        "representation)"));
            }
        }
        else if (rt.name == "Unit")
        {
            // Allowed: `void` return.
        }
        else if (!type_is_storable(rt))
        {
            diags_.push_back(error_at_function(
                f.name, f.span,
                "return type of function '" + std::string(f.name) +
                    "': type '" + std::string(rt.name) +
                    "' is not supported in " +
                    std::string(target_label())));
        }
    }

    void CEmitter::validate_signatures(const Program& program)
    {
        for (const auto& f : program.functions)
        {
            // Ghost functions are verification-only, erased before emission;
            // their signatures are never emitted, so skip validation.
            if (f.is_ghost)
            {
                continue;
            }
            validate_function_params(f);
            validate_function_return(f);
        }
    }

    void CEmitter::emit_prologue(bool uses_port_io, bool uses_bounds_guard,
                       bool uses_nonneg_guard, bool uses_box)
    {
        if (hosted_)
        {
            writer_.line("/* Generated by curlee build --target hosted-c. "
                         "*/");
            writer_.line("/* Verified Curlee program compiled to hosted C. "
                         "*/");
            writer_.newline();
            writer_.line("#include <stdint.h>");
            writer_.line("#include \"rt_hosted.h\"");
            writer_.newline();
        }
        else
        {
            writer_.line("/* Generated by curlee build --target "
                         "freestanding-c. */");
            writer_.line("/* Verified Curlee program compiled to "
                         "freestanding C. */");
            writer_.newline();
            writer_.line("#include <stdint.h>");
            writer_.newline();
        }
        if (uses_port_io)
        {
            emit_port_io_helpers();
        }
        if (!hosted_ && (uses_bounds_guard || uses_nonneg_guard ||
                         uses_divmod_guard_ || uses_divmod_guard32_ ||
                         uses_box))
        {
            // `curlee_panic` is declared, not included: codegen.h documents
            // the emitted C's only dependency as <stdint.h>, and the
            // declaration is enough to match runtime/rt.h's ABI at link
            // time. Declared once here rather than in each guard helper
            // below, so all three can be emitted together without a duplicate.
            // The hosted target instead declares it via rt_hosted.h above.
            writer_.line("extern _Noreturn void curlee_panic("
                         "const char* msg);");
        }
        if (uses_box)
        {
            emit_box_runtime();
        }
        if (uses_divmod_guard_)
        {
            emit_divmod_guard_helper();
        }
        if (uses_divmod_guard32_)
        {
            emit_divmod_guard32_helper();
        }
        if (uses_bounds_guard)
        {
            emit_bounds_guard_helper();
        }
        if (uses_nonneg_guard)
        {
            emit_nonneg_guard_helper();
        }
    }

    void CEmitter::emit_forward_decls()
    {
        for (const auto& f : program_->functions)
        {
            // Ghost functions are verification-only and erased from the C
            // output: no forward declaration is emitted.
            if (f.is_ghost)
            {
                continue;
            }
            const std::string ret = return_c_type(f);
            if (f.is_extern)
            {
                // Extern functions are provided by the host at link time. Emit
                // a plain `extern` C declaration with the identifier verbatim
                // (no curlee_ mangle, no `static`): the symbol must match the
                // boot stub / host implementation exactly.
                writer_.line("extern " + ret + " " + std::string(f.name) +
                             "(" +
                             params_c_list(f) + ");");
                continue;
            }

            // unwind-only; main+internal both taken.
            const std::string name =
                f.name == "main" ? "curlee_main"
                                 : mangle_name(f.name); // GCOVR_EXCL_BR_LINE: u/s; main and internal arms both taken
            // Internal functions get static linkage; declarations must match
            // the definition's linkage (static declaration after a non-static
            // declaration is an error in C).
            writer_.line((f.name == "main" ? "" : "static ") + ret + " " +
                         name + "(" +
                         params_c_list(f) + ");");
        }
        writer_.newline();
    }

    void CEmitter::emit_placeholder_struct(std::string_view name)
    {
        writer_.line("typedef struct " + mangle_type_name(name) + " {");
        writer_.line("    int _unused;");
        writer_.line("} " + mangle_type_name(name) + ";");
        writer_.newline();
    }

} // namespace curlee::codegen
