// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

    bool CEmitter::is_import_qualifier(
        const std::vector<std::string_view>& qual) const
    {
        for (const auto& import : program_->imports)
        {
            // runs 13x.
            if (import.alias.has_value() && // GCOVR_EXCL_BR_LINE: u/s
                qual.size() == 1 &&
                qual.front() == *import.alias)
            {
                return true;
            }
            // runs 15x.
            if (qual.size() == import.path.size() && // GCOVR_EXCL_BR_LINE: u/s
                // runs 7x.
                std::equal(qual.begin(), qual.end(), // GCOVR_EXCL_BR_LINE: u/s
                           import.path.begin()))
            {
                return true;
            }
        }
        return false;
    }

    bool CEmitter::emit_static_ingest_array(const StaticVarDecl& s,
                                      const std::string& elem_c,
                                      const std::string& len,
                                      const ArrayLiteralExpr& arr)
    {
        // The ingestion pass either filled the element list or
        // failed the compilation (no partial ingest), so an empty
        // list here means the pass never ran for this module.
        if (arr.ingest_elements.empty())
        {
            push_error(s.span, "static array '" + std::string(s.name) +
                                   "': ingest initializer was not resolved");
            return false;
        }
        writer_.line(static_qualifier(s) + elem_c + " " +
                     std::string(s.name) + "[" + len + "] = " +
                     braced_initializer_from_ingest(arr, s.type) + ";");
        return true;
    }

    bool CEmitter::emit_static_list_array(const StaticVarDecl& s,
                                const std::string& elem_c,
                                const std::string& len,
                                const ArrayLiteralExpr& arr)
    {
        const auto init = braced_initializer_from_list(arr);
        if (!diags_.empty())
        {
            return false;
        }
        const std::string decl(s.name);
        const std::string qual = static_qualifier(s);
        writer_.line(qual + elem_c + " " + decl + "[" + len +
                     "] = " + init + ";");
        return true;
    }

    bool CEmitter::emit_static_repeat_array(const StaticVarDecl& s,
                                  const std::string& elem_c,
                                  const std::string& len,
                                  const ArrayLiteralExpr* arr)
    {
        if (arr == nullptr || arr->value == nullptr)
        {
            push_error(s.span, "static array '" + std::string(s.name) +
                                   "': initializer must be an array repeat "
                                   "literal [v; N]");
            return false;
        }
        // Zero-repeat shortcut: `static T name[N] = {0};` zero-fills all
        // slots (mirrors the local-array let emission).
        const auto* lit =
            std::get_if<curlee::parser::IntExpr>(&arr->value->node);
        const bool zero_repeat =
            lit != nullptr &&
            lit->lexeme.find_first_not_of("0_") == std::string_view::npos;
        std::string init;
        if (zero_repeat)
        {
            init = "{0}";
        }
        else
        {
            const std::string elem =
                emit_static_repeat_value(*arr->value);
            if (!diags_.empty())
            {
                return false;
            }
            std::size_t count = 0;
            bool count_ok = false;
            try
            {
                count = std::stoull(len);
                count_ok = true;
            }
            // both taken; static test
            catch (const std::exception&) // GCOVR_EXCL_BR_LINE: u/s
            {
                count_ok = false;
            }
            // executes 9x; unwind-only.
            if (!count_ok || count == 0 ||
                count > 4096) // GCOVR_EXCL_BR_LINE: unwind/short-circuit
            {
                push_error(s.span, "static array '" + std::string(s.name) +
                                       "': invalid length '" + len + "'");
                return false;
            }
            std::string list = "{";
            for (std::size_t i = 0; i < count; ++i)
            {
                if (i != 0)
                {
                    list += ", ";
                }
                list += elem;
            }
            list += "}";
            init = std::move(list);
        }
        const std::string decl(s.name);
        const std::string qual = static_qualifier(s);
        writer_.line(qual + elem_c + " " + decl + "[" + len +
                     "] = " + init + ";");
        return true;
    }

    bool CEmitter::emit_static_array(const StaticVarDecl& s)
    {
        const std::string elem_c = c_type_for_type_name(s.type);
        const std::string len = strip_underscores(*s.type.array_len);
        const auto* arr = std::get_if<ArrayLiteralExpr>(&s.value.node);
        if (arr != nullptr && arr->is_ingest)
        {
            return emit_static_ingest_array(s, elem_c, len, *arr);
        }
        if (arr != nullptr && arr->is_list)
        {
            return emit_static_list_array(s, elem_c, len, *arr);
        }
        return emit_static_repeat_array(s, elem_c, len, arr);
    }

    bool CEmitter::emit_static_scalar(const StaticVarDecl& s)
    {
        const std::string c_type = c_type_for_type_name(s.type);
        if (c_type == "void")
        {
            push_error(
                s.span, "static '" + std::string(s.name) + "': type '" +
                    std::string(s.type.name) + "' is not supported in " +
                    std::string(target_label()));
            return false;
        }
        if (hosted_ && s.type.name == "String")
        {
            // A file-scope `curlee_str` cannot be initialized by the
            // `curlee_str_from_cstr` call (not a constant expression in
            // C): initialize the string in a function body instead.
            push_error(s.span, "static '" + std::string(s.name) +
                                   "': type 'String' cannot be a "
                                   "module-level static in hosted target");
            return false;
        }
        const std::string init = emit_expr_as_text(s.value);
        if (!diags_.empty())
        {
            return false;
        }
        // `extern static` drops the `static` keyword: the symbol gets
        // external linkage (writable by boot assembly/C before curlee_main
        // runs). The identifier is emitted verbatim (no curlee_ mangle),
        // matching how `extern fn` identifiers are emitted.
        const std::string decl(s.name);
        const std::string qual = static_qualifier(s);
        writer_.line(qual + c_type + " " + decl + " = " + init + ";");
        return true;
    }

    void CEmitter::emit_statics()
    {
        for (const auto& s : program_->statics)
        {
            if (s.type.is_box)
            {
                push_error(s.span, "static '" + std::string(s.name) +
                                       "': Box<[T]> owners cannot be stored "
                                       "in statics in " +
                                       std::string(target_label()));
                return;
            }
            if (s.type.is_slice)
            {
                push_error(s.span,
                    "slice types are only supported as function parameters");
                return;
            }
            if (s.type.is_array())
            {
                if (!emit_static_array(s))
                {
                    return;
                }
                continue;
            }

            if (!emit_static_scalar(s))
            {
                return;
            }
        }

        if (!program_->statics.empty())
        {
            writer_.newline();
        }
    }

    void CEmitter::recheck_param_types(const Function& fn)
    {
        // Reject unsupported parameter types (String/Vec/Set...).
        // Parameter types: Phys<T> lowers to `uintN_t*` (supported),
        // capabilities are dropped, Unit/String/Vec/Set are rejected. This
        // differs from the storage-position check (struct fields / enum
        // payloads) where Phys and Unit are also rejected.
        for (std::size_t parameter_index = 0;
             parameter_index < fn.params.size();
             ++parameter_index)
        {
            const auto& p = fn.params[parameter_index];
            // `&[T; N]` / `&mut [T; N]` (this ticket) lowers to a pointer
            // parameter (params_c_list below), mirroring the existing
            // Phys<T> pointer precedent skipped here — neither has a
            // storable-as-a-VALUE C representation, but both have a valid
            // parameter representation.
            if (p.type.is_capability || p.type.name == "Phys" ||
                p.type.is_ref || p.type.is_box)
            {
                continue;
            }
            // Unreachable: validate_signatures rejects non-storable
            // parameters up front and the run stops before any function
            // emits, so this re-check cannot fire.
            // GCOVR_EXCL_START
            if (!type_is_storable(p.type))
            {
                reject_unsupported_type(p.type, p.span,
                                        "parameter '" + std::string(p.name) +
                                            "'");
            }
            // GCOVR_EXCL_STOP
        }
    }

    void CEmitter::track_special_params(const Function& fn)
    {
        // Track Phys<T> params (element kind; no literal address).
        for (const auto& p : fn.params)
        {
            if (p.type.name == "Phys" && p.type.type_arg.has_value())
            {
                phys_vars_.emplace(p.name,
                                   PhysVar{.element_kind =
                                       *p.type.type_arg, .addr_text = {}});
            }
            if (p.type.is_box)
            {
                box_vars_.emplace(
                    p.name, p.type.type_arg.value_or(std::string_view{"Int"}));
            }
        }
    }

    void CEmitter::track_ref_array_param_lens(const Function& fn)
    {
        // Track ref-array parameter lengths (this ticket) for guard_index's
        // sizeof-replacement below. The length was validated by the type
        // checker/verifier (positive integer literal); this is defense in
        // depth against a malformed lexeme, mirroring the array-let sites.
        for (std::size_t parameter_index = 0;
             parameter_index < fn.params.size();
             ++parameter_index)
        {
            const auto& p = fn.params[parameter_index];
            // parser-dom; bare &T rejected
            if (!p.type.is_ref || !p.type.is_array()) // GCOVR_EXCL_BR_LINE: parser/typechecker invariant
            {
                continue;
            }
            if (p.type.is_slice)
            {
                ref_array_param_lens_.emplace(
                    p.name, slice_length_param_name(fn, parameter_index));
                continue;
            }
            // TypeName::is_array() is defined by array_len.has_value() ||
            // is_slice. The slice case returned above, so this fixed-array
            // case necessarily has length metadata.
            const std::string len = strip_underscores(*p.type.array_len);
            try
            {
                ref_array_param_lens_.emplace(p.name,
                    std::to_string(std::stoull(len)));
            }
            catch (const std::exception&) // GCOVR_EXCL_BR_LINE: u/s
            {
                push_error(p.type.span,
                          "by-reference array parameter '" +
                              std::string(p.name) + "': invalid length '" +
                              len + "'");
                return;
            }
        }
    }

    void CEmitter::emit_slice_param_guards(const Function& fn)
    {
        for (std::size_t parameter_index = 0;
             parameter_index < fn.params.size();
             ++parameter_index)
        {
            const auto& param = fn.params[parameter_index];
            if (param.type.is_slice)
            {
                const std::string message = escape_c_string(
                    "slice parameter '" + std::string(param.name) +
                    "' length must be nonnegative");
                writer_.line("if (" +
                             slice_length_param_name(fn, parameter_index) +
                             " < 0) curlee_bounds_guard(0, 0, \"" +
                             message + "\");");
            }
        }
    }

    void CEmitter::emit_function(const Function& fn, bool is_main)
    {
        // Contract ghost snapshots are verification-only: like `requires`
        // and `ensures`, they are enforced by the verifier before emission and
        // are not carried into the emitted C.
        //
        // Contracts are enforced by verification before emission; they are not
        // carried into the emitted C (the verifier is the gate).
        phys_vars_.clear();
        ref_array_param_lens_.clear();
        box_vars_.clear();

        const std::string ret = return_c_type(fn);
        current_return_c_type_ = ret;
        current_function_name_ = std::string(fn.name);
        // unwind-only
        const std::string name =
            is_main ? "curlee_main"
                    : mangle_name(fn.name); // GCOVR_EXCL_BR_LINE: u/s
        // Internal functions get `static` linkage; `main` becomes the exported
        // `curlee_main` entry whose return type comes from return_c_type.
        writer_.line((is_main ? "" : "static ") + ret + " " + name + "(" +
                     params_c_list(fn) + ")");
        writer_.open_brace();

        recheck_param_types(fn);
        if (!diags_.empty())
        {
            return;
        }

        track_special_params(fn);

        track_ref_array_param_lens(fn);

        emit_slice_param_guards(fn);

        emit_block_stmts(fn.body);
        if (!diags_.empty())
        {
            return;
        }

        // Emit a conservative fallback return only when the body does not
        // provably terminate in a return. The verifier proves reachability of
        // the explicit final return for -> Int functions, so a trailing
        // `return 0;` would be dead code and (for exhaustive match / while
        // loops) semantically wrong if ever reachable.
        if (ret != "void" && !body_terminates_in_return(fn.body))
        {
            writer_.line("return 0;");
        }

        writer_.close_brace();
        writer_.newline();
        current_return_c_type_.clear();
    }

    std::string CEmitter::return_c_type(const Function& fn)
    {
        if (!fn.return_type.has_value())
        {
            // The front-end rejects missing return annotations before codegen,
            // so this is defense-in-depth only.
            return "void";
        }
        return c_type_for_type_name(*fn.return_type);
    }

    std::string CEmitter::slice_length_param_name(const Function& fn,
                                               std::size_t parameter_index)
    {
        std::string name = "__curlee_slice_len_" +
            std::to_string(parameter_index);
        std::unordered_set<std::string_view> identifiers;
        identifiers.insert(fn.name);
        for (const auto& param : fn.params)
        {
            identifiers.insert(param.name);
        }
        collect_block_identifiers(fn.body, identifiers);
        while (identifiers.find(std::string_view{name}) != identifiers.end())
        {
            name.push_back('_');
        }
        return name;
    }

    std::string CEmitter::params_c_list(const Function& fn)
    {
        std::vector<std::string> parts;
        for (std::size_t parameter_index = 0;
             parameter_index < fn.params.size();
             ++parameter_index)
        {
            const auto& p = fn.params[parameter_index];
            if (p.type.is_capability)
            {
                continue;
            }

            if (p.type.name == "Phys" && p.type.type_arg.has_value())
            {
                parts.push_back(std::string(
                    c_type_for_phys_element(*p.type.type_arg)) + "* " +
                                std::string(p.name));
                continue;
            }

            // `&[T; N]` / `&mut [T; N]` (this ticket): a pointer parameter,
            // mirroring the Phys<T>* precedent above — no copy either way,
            // and C does not distinguish `&`/`&mut` here (the verifier is
            // the actual read/write gate, exactly as for every other type
            // this file emits without a runtime check).
            if (p.type.is_ref)
            {
                parts.push_back(c_type_for_type_name(p.type) + "* " +
                               std::string(p.name));
                if (p.type.is_slice)
                {
                    parts.push_back("int64_t " +
                                    slice_length_param_name(fn,
                                                            parameter_index));
                }
                continue;
            }

            parts.push_back(c_type_for_type_name(p.type) + " " +
                            std::string(p.name));
        }

        if (parts.empty())
        {
            return "void";
        }

        std::string out;
        for (std::size_t i = 0; i < parts.size(); ++i)
        {
            if (i > 0)
            {
                out += ", ";
            }
            out += parts[i];
        }
        return out;
    }

} // namespace curlee::codegen
