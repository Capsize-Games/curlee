// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Shared entry-point guard for the runnable back ends (the bytecode
// emitter and the freestanding C codegen). Both reject a ghost `main`
// and a missing `main` with identical diagnostics before emitting.
#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/source/span.h>

#include <string>
#include <vector>

namespace curlee::frontend
{

using curlee::diag::Diagnostic;
using curlee::parser::Function;
using curlee::parser::Program;
using curlee::source::Span;

// The entry point must be a function named `main`; ghost `main` and
// missing `main` are reported by the caller.
inline const Function* find_main(const Program& program)
{
    for (const auto& f : program.functions)
    {
        if (f.name == "main")
        {
            return &f;
        }
    }
    return nullptr;
}

// Ghost functions are verification-only and erased from runnable
// output. They cannot be `main` (the entry point must be runnable).
// Returns false and records the diagnostic on the first ghost `main`.
template <typename ErrorAt>
bool check_ghost_main(const Program& program,
    std::vector<Diagnostic>& diags, ErrorAt error_at)
{
    for (const auto& f : program.functions)
    {
        if (f.is_ghost && f.name == "main")
        {
            diags.push_back(error_at(f.span,
                "ghost function cannot be 'main'"));
            return false;
        }
    }
    return true;
}

// Records "no entry function 'main' found" and returns nullptr when
// the program has no `main`; otherwise returns the entry function.
template <typename ErrorAt>
const Function* check_has_main(const Program& program,
    std::vector<Diagnostic>& diags, ErrorAt error_at)
{
    const Function* entry = find_main(program);
    if (entry == nullptr)
    {
        diags.push_back(error_at(Span{},
            "no entry function 'main' found"));
    }
    return entry;
}

} // namespace curlee::frontend
