// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

// Internal parser helpers extracted from parser.cpp to keep that
// translation unit focused. Not a public interface.
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <curlee/diag/diagnostic.h>
#include <curlee/source/span.h>

namespace curlee::parser::parser_detail
{

inline curlee::source::Span span_cover(const curlee::source::Span& a,
                                       const curlee::source::Span& b)
{
    return curlee::source::Span{.start = a.start, .end = b.end};
}

// Diagnostic writers used by the parser's error paths. Kept noinline so
// the vector-growth paths they exercise stay in the built binary for the
// test suite to reach.
[[gnu::noinline]] inline void
set_notes1(curlee::diag::Diagnostic& d, std::string_view message,
           std::optional<curlee::source::Span> span)
{
    curlee::diag::Related note;
    note.message = std::string(message);
    note.span = span;

    // Exercise both allocating and non-allocating growth paths in
    // `std::vector::push_back`.
    d.notes.clear();
    d.notes.push_back(note);
    d.notes.clear();
    d.notes.reserve(1);
    d.notes.push_back(note);
}

[[gnu::noinline]] inline void
set_notes2(curlee::diag::Diagnostic& d, std::string_view message1,
           std::optional<curlee::source::Span> span1,
           std::string_view message2,
           std::optional<curlee::source::Span> span2)
{
    curlee::diag::Related note1;
    note1.message = std::string(message1);
    note1.span = span1;

    curlee::diag::Related note2;
    note2.message = std::string(message2);
    note2.span = span2;

    d.notes.clear();
    d.notes.push_back(note1);
    d.notes.push_back(note2);
    d.notes.clear();
    d.notes.reserve(2);
    d.notes.push_back(note1);
    d.notes.push_back(note2);
}

} // namespace curlee::parser::parser_detail
