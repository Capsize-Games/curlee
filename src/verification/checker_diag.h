// SPDX-License-Identifier: Apache-2.0
#pragma once

// Internal diagnostic and scope-guard helpers for the verifier
// (issue #327). Extracted from checker.cpp: span-anchored error/note
// construction and the ScopeExit guard used around solver timeouts.
// Not a public interface. Namespace checker_detail matches
// checker_call_helpers.h / checker_literals.h.
#include <curlee/diag/diagnostic.h>
#include <curlee/source/span.h>
#include <functional>
#include <string>

namespace curlee::verification::checker_detail
{

inline curlee::diag::Diagnostic error_at(curlee::source::Span span,
                                         std::string message)
{
    return curlee::diag::make_error(span, std::move(message));
}

inline curlee::diag::Diagnostic note_at(curlee::source::Span span,
                                        std::string message)
{
    curlee::diag::Diagnostic d;
    d.severity = curlee::diag::Severity::Note;
    d.message = std::move(message);
    d.span = span;
    return d;
}

// Runs a callable when it goes out of scope, on every path out of the
// enclosing function.
class ScopeExit
{
  public:
    explicit ScopeExit(std::function<void()> on_exit)
        : on_exit_(std::move(on_exit))
    {
    }
    ScopeExit(const ScopeExit&) = delete;
    ScopeExit& operator=(const ScopeExit&) = delete; // GCOVR_EXCL_LINE: non-code line
    ~ScopeExit() { on_exit_(); }

  private:
    std::function<void()> on_exit_;
};

} // namespace curlee::verification::checker_detail
