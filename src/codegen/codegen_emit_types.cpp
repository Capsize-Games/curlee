// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

    bool CEmitter::type_is_storable(
        const curlee::parser::TypeName& type_name) const
    {
        if (type_name.is_array())
        {
            return false;
        }
        if (type_name.is_capability)
        {
            return false;
        }
        if (type_name.name == "Phys")
        {
            return false;
        }
        if (type_name.name == "String")
        {
            // The hosted target stores strings as `curlee_str`
            // (runtime/rt_hosted.h); the freestanding target has no
            // string representation.
            return hosted_;
        }
        if (c_type_for_core(type_name.name).has_value())
        {
            // Unit maps to void; not storable.
            return type_name.name != "Unit";
        }
        if (structs_.contains(type_name.name) ||
            enums_.contains(type_name.name) ||
            state_machines_.contains(type_name.name))
        {
            return true;
        }
        // String/Vec/Set/Option/Result/Map/unknown: not storable.
        return false;
    }

    void CEmitter::reject_unsupported_type(
        const curlee::parser::TypeName& type_name, Span span,
                                 std::string_view context)
    {
        // Every caller screens with !type_is_storable first (struct field,
        // enum payload, and the dominated parameter re-check), so the
        // storable early-return cannot fire.
        if (type_is_storable(type_name)) // GCOVR_EXCL_BR_LINE: u/s
        {
            return;
        }
        if (type_name.is_array())
        {
            diags_.push_back(error_at(
                span, std::string(context) +
                          ": array types are only supported as freestanding "
                          "local 'let' bindings in the MVP ([T; N]; indexed "
                          "element access)"));
            return;
        }
        std::string message = std::string(context) + ": type '" +
                              std::string(type_name.name) +
                              "' is not supported in " +
                              std::string(target_label());
        if (type_name.name == "Phys")
        {
            message += " (Phys<T> has no storable C representation; use it "
                       "only as a local or parameter for read()/write())";
        }
        else if (type_name.name == "Unit")
        {
            message += " (Unit has no storable C representation)";
        }
        else if (type_name.is_capability)
        {
            message += " (capabilities have no runtime value)";
        }
        diags_.push_back(error_at(span, message));
    }

    std::string CEmitter::box_suffix_for_elem(std::string_view elem)
    {
        if (elem == "U8")
        {
            return "u8";
        }
        if (elem == "U16")
        {
            return "u16";
        }
        if (elem == "U32")
        {
            return "u32";
        }
        if (elem == "U64")
        {
            return "u64";
        }
        return "i64";
    }

    std::string CEmitter::c_type_for_type_name(
        const curlee::parser::TypeName& type_name)
    {
        if (type_name.is_box)
        {
            return "curlee_box";
        }
        if (type_name.is_capability)
        {
            // Capabilities are represented as Unit at runtime; authority is
            // gated by the host at the link/run boundary; dropped from
            // emitted parameter lists (see params_c_list).
            return "void";
        }

        if (type_name.is_array())
        {
            // Fixed-size arrays lower to `T name[N];`, returning the ELEMENT
            // C type; the `[N]` declarator and the initializer are emitted by
            // the array-let path in emit_stmt_node(const LetStmt&). Struct
            // fields/params/returns reject arrays before reaching here.
            return c_type_for_type_name(
                curlee::parser::TypeName{.span = type_name.span,
                                         .is_capability = false,
                                         .name = type_name.name,
                                         .type_arg = std::nullopt,
                                         .array_len = std::nullopt});
        }

        if (type_name.name == "F32" || type_name.name == "F64")
        {
            // A target that compiles without SSE (i386) rejects the type
            // here, at the annotation's own span (§5.5); an SSE-capable
            // x86_64 target (including `build --link` since issue #314)
            // emits the matching C type.
            reject_float_for_no_sse(type_name.span);
            if (float_rejected())
            {
                return "int64_t";
            }
        }

        if (const auto core = c_type_for_core(type_name.name);
            core.has_value())
        {
            return std::string(*core);
        }

        if (type_name.name == "Phys")
        {
            // Phys<T> values lower to a pointer of the element type at
            // read()/write() sites; no scalar storage type is needed for a
            // literal binding (the binding is a comment).
            return "void";
        }

        if (type_name.name == "Ptr")
        {
            // Checked pointers lower to a plain address word (issue #340):
            // provenance is a verification-only property, so the runtime
            // representation is `int64_t` like `addr_of`'s result.
            return "int64_t";
        }

        if (structs_.contains(type_name.name))
        {
            return mangle_type_name(type_name.name);
        }

        if (enums_.contains(type_name.name))
        {
            return mangle_type_name(type_name.name);
        }

        if (state_machines_.contains(type_name.name))
        {
            // Opaque state-machine handle (issue #263): the state is erased,
            // the value is a placeholder struct defined with the types.
            return mangle_type_name(type_name.name);
        }

        if (type_name.name == "String")
        {
            // Hosted strings are `curlee_str` values; freestanding has
            // no representation (callers reject it via type_is_storable
            // before this is ever used to emit a declaration).
            return hosted_ ? "curlee_str" : "void";
        }

        // Unsupported nominal types (Vec/Set...) are rejected
        // fires a diagnostic before this is ever used to emit a declaration.
        return "void";
    }

    void CEmitter::emit_struct_decl(const StructDecl& s)
    {
        writer_.line("typedef struct " + mangle_type_name(s.name) + " {");
        // A struct with zero emitted members is invalid C (GCC's empty-struct
        // extension only), so a field of a non-storable type is a hard error
        // rather than a silently-omitted member.
        bool emitted_any = false;
        for (const auto& f : s.fields)
        {
            if (!type_is_storable(f.type))
            {
                reject_unsupported_type(f.type, f.span,
                                        "struct field '" +
                                            std::string(s.name) + "." +
                                            std::string(f.name) + "'");
                continue;
            }
            const std::string ft = c_type_for_type_name(f.type);
            writer_.line("    " + ft + " " + std::string(f.name) + ";");
            emitted_any = true;
        }
        if (!emitted_any)
        {
            // All fields rejected (diagnostics pushed): emit a complete
            // placeholder so other types referencing this one by value remain
            // valid C.
            emit_placeholder_struct(s.name);
            return;
        }
        writer_.line("} " + mangle_type_name(s.name) + ";");
        writer_.newline();
    }

    void CEmitter::emit_enum_decl(const EnumDecl& e)
    {
        writer_.line("enum " + mangle_type_name(e.name) + "_tag {");
        for (std::size_t i = 0; i < e.variants.size(); ++i)
        {
            writer_.line("    " + mangle_variant_name(e.name,
                         e.variants[i].name) + " = " +
                         std::to_string(i) + ",");
        }
        writer_.line("};");
        writer_.newline();

        // Payloads lowering to `void` (String, Phys<T>, Unit, capability)
        // are rejected: the union must contain exactly the supported payload
        // members, and an empty union is invalid C. Reject before deciding
        // whether to emit the union so no empty-union case is reachable.
        std::vector<const curlee::parser::TypeName*> storable_payloads;
        bool rejected_payload = false;
        for (const auto& v : e.variants)
        {
            if (!v.payload.has_value())
            {
                continue;
            }
            if (!type_is_storable(*v.payload))
            {
                rejected_payload = true;
                reject_unsupported_type(*v.payload, v.span,
                                        "enum payload '" +
                                            std::string(e.name) + "." +
                                            std::string(v.name) + "'");
                continue;
            }
            storable_payloads.push_back(&*v.payload);
        }
        if (rejected_payload)
        {
            // Keep the emitted C well-formed even though diagnostics will
            // discard it: emit a complete placeholder so no empty-struct /
            // empty-union extension leaks through.
            emit_placeholder_struct(e.name);
            return;
        }

        writer_.line("typedef struct " + mangle_type_name(e.name) + " {");
        writer_.line("    enum " + mangle_type_name(e.name) + "_tag tag;");
        if (!storable_payloads.empty())
        {
            writer_.line("    union {");
            for (const auto& v : e.variants)
            {
                // dominated
                if (v.payload.has_value() &&
                    type_is_storable(*v.payload)) // GCOVR_EXCL_BR_LINE: u/s
                {
                    writer_.line("        " +
                                 c_type_for_type_name(*v.payload) + " " +
                                 std::string(v.name) + ";");
                }
            }
            writer_.line("    } payload;");
        }
        writer_.line("} " + mangle_type_name(e.name) + ";");
        writer_.newline();
    }

    std::unordered_set<std::string> CEmitter::nominal_dependencies(
        const curlee::parser::TypeName& type_name) const
    {
        std::unordered_set<std::string> deps;
        if (type_name.is_capability || type_name.name == "Phys")
        {
            return deps;
        }
        if (structs_.contains(type_name.name) ||
            enums_.contains(type_name.name))
        {
            deps.insert(std::string(type_name.name));
        }
        return deps;
    }

    void CEmitter::collect_nominal_dependency_graph(
        std::vector<std::string>& names,
        std::unordered_map<std::string,
                           std::unordered_set<std::string>>& deps_of)
    {
        // Build the dependency graph: node -> set of nominal types it needs
        // defined before itself.
        for (const auto& s : program_->structs)
        {
            names.push_back(std::string(s.name));
            auto& deps = deps_of[std::string(s.name)];
            for (const auto& f : s.fields)
            {
                const auto d = nominal_dependencies(f.type);
                deps.insert(d.begin(), d.end());
            }
        }
        for (const auto& e : program_->enums)
        {
            names.push_back(std::string(e.name));
            auto& deps = deps_of[std::string(e.name)];
            for (const auto& v : e.variants)
            {
                if (v.payload.has_value())
                {
                    const auto d = nominal_dependencies(*v.payload);
                    deps.insert(d.begin(), d.end());
                }
            }
        }
    }

    bool CEmitter::report_nominal_dependency_cycle(
        const std::vector<std::string>& names,
        const std::unordered_set<std::string>& emitted)
    {
        // A dependency cycle (e.g. a self-referential struct) cannot be
        // emitted as by-value C; the front-end's type system should
        // reject recursive nominal types before codegen.
        for (const auto& n : names) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
        {
            // executes 2x; unwind-only.
            if (!emitted.contains(n)) // GCOVR_EXCL_BR_LINE: u/s
            {
                Span span{};
                if (const auto it = structs_.find(n); it != structs_.end())
                {
                    span = it->second->span;
                }
                // dominated
                else if (const auto it2 = enums_.find(n);
                         it2 != enums_.end()) // GCOVR_EXCL_BR_LINE: u/s
                {
                    span = it2->second->span;
                }
                diags_.push_back(
                    error_at(span, "cannot emit recursive nominal type '" +
                                       n + "' in " +
                                       std::string(target_label())));
                return false;
            }
        }
        // Unreachable: this function is only called when an emission pass
        // makes no progress, which implies an unemitted name exists, so the
        // loop above always reports a cycle and returns false first.
        return true; // GCOVR_EXCL_LINE: unreachable, see above
    }

    bool CEmitter::emit_nominal_types_in_order(
        const std::vector<std::string>& order)
    {
        for (const auto& n : order)
        {
            if (const auto it = structs_.find(n); it != structs_.end())
            {
                emit_struct_decl(*it->second);
            }
            // dominated
            else if (const auto it2 = enums_.find(n);
                     it2 != enums_.end()) // GCOVR_EXCL_BR_LINE: u/s
            {
                emit_enum_decl(*it2->second);
            }
            if (!diags_.empty())
            {
                return false;
            }
        }
        return true;
    }

    bool CEmitter::emit_types_in_dependency_order()
    {
        std::vector<std::string> names;
        std::unordered_map<std::string,
            std::unordered_set<std::string>> deps_of;
        collect_nominal_dependency_graph(names, deps_of);

        // Deterministic topological order (stable within same-dep groups by
        // declaration order): emit nodes with all deps emitted.
        std::unordered_set<std::string> emitted;
        std::vector<std::string> order;
        order.reserve(names.size());
        while (order.size() < names.size())
        {
            bool progress = false;
            for (const auto& n : names)
            {
                if (emitted.contains(n))
                {
                    continue;
                }
                bool ready = true;
                for (const auto& d : deps_of[n])
                {
                    if (!emitted.contains(d))
                    {
                        ready = false;
                        break;
                    }
                }
                if (ready)
                {
                    emitted.insert(n);
                    order.push_back(n);
                    progress = true;
                }
            }
            if (!progress && // GCOVR_EXCL_BR_LINE: unreachable: false only with an unemitted name
                !report_nominal_dependency_cycle(names, emitted)) // GCOVR_EXCL_BR_LINE: report always false here
            {
                return false;
            }
        }

        return emit_nominal_types_in_order(order);
    }

    [[nodiscard]] std::string
    CEmitter::braced_initializer_from_ingest(const ArrayLiteralExpr& arr,
                                  const curlee::parser::TypeName& type) const
    {
        // `Int` elements are signed: a `<i8` payload is a two's complement bit
        // pattern, so it is reinterpreted, not reformatted, to signed decimal.
        // Float elements (phase I-B) are IEEE-754 bit patterns: reinterpret
        // them and print the shortest decimal that round-trips to the same
        // value (`f32_text`/`f64_text`), so generated C holds the exact
        // ingested bits. Finiteness was enforced at ingest; a non-finite
        // pattern here would print `inf`/`nan`, which no verified program
        // can reach because the reader rejects those payloads first.
        const bool is_signed = type.name == "Int";
        const bool is_f32 = type.name == "F32";
        const bool is_f64 = type.name == "F64";
        std::string list = "{";
        for (std::size_t i = 0; i < arr.ingest_elements.size(); ++i)
        {
            if (i != 0)
            {
                list += ", ";
            }
            if (is_f32)
            {
                const double v = curlee::interop::npy_float_element_value(
                    arr.ingest_elements[i], curlee::interop::NpyKind::F32);
                list += curlee::base::f32_text(v) + "f";
            }
            else if (is_f64)
            {
                const double v = curlee::interop::npy_float_element_value(
                    arr.ingest_elements[i], curlee::interop::NpyKind::F64);
                list += curlee::base::f64_text(v);
            }
            else if (is_signed)
            {
                list += std::to_string(
                    static_cast<std::int64_t>(arr.ingest_elements[i]));
            }
            else
            {
                list += std::to_string(arr.ingest_elements[i]);
            }
        }
        list += "}";
        return list;
    }

    [[nodiscard]] std::string
    CEmitter::braced_initializer_from_list(const ArrayLiteralExpr& arr)
    {
        std::string list = "{";
        for (std::size_t i = 0; i < arr.list_elements.size(); ++i)
        {
            if (i != 0)
            {
                list += ", ";
            }
            list += emit_expr_as_text(arr.list_elements[i]);
            if (!diags_.empty())
            {
                return {};
            }
        }
        list += "}";
        return list;
    }

    [[nodiscard]] std::string CEmitter::static_qualifier(
        const StaticVarDecl& s)
    {
        if (s.is_extern)
        {
            return "";
        }
        return s.is_const ? "static const " : "static ";
    }

    std::string CEmitter::emit_static_repeat_value(
        const curlee::parser::Expr& value)
    {
        const auto* lit = std::get_if<StructLiteralExpr>(&value.node);
        if (lit == nullptr)
        {
            return emit_expr_as_text(value);
        }
        return emit_struct_literal_braces(*lit, value.span).value_or("0");
    }

} // namespace curlee::codegen
