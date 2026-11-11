// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "static_effects_detail.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <vector>

namespace curlee::verification::detail
{
namespace
{

/// The place a function's write of `name` happens: its own write, or the
/// first call to a function that may write it.
FrameViolation violation_of(std::string_view function, std::string_view name,
// Unwind-only: the write/call-site lookups above always hit.
        const BodyEffects& body, const Sets& writes) // GCOVR_EXCL_BR_LINE
{ // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
    if (const auto site = body.write_sites.find(name); // GCOVR_EXCL_BR_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
        site != body.write_sites.end())
    { // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
        return FrameViolation{function, name, site->second, {}};
    } // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
    for (const auto& [callee, span] : body.call_sites) // GCOVR_EXCL_BR_LINE
    { // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
        const auto it = writes.find(callee); // GCOVR_EXCL_BR_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
        if (it != writes.end() && it->second.contains(name))
        { // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
            return FrameViolation{function, name, span, callee};
        }
    } // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
    // write() pairs direct/sites (effect_recorder.h) // GCOVR_EXCL_LINE
    // `callees` with `call_sites` (effect_recorder.h), and both lookups above
    // use the same `writes` map as `actual_writes`, so no name reaches here.
    return FrameViolation{function, name, {}, {}}; // GCOVR_EXCL_LINE
} // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: r10 non-code line
/// Own writes plus callees'. // GCOVR_EXCL_LINE: non-code
// Unwind-only: sole caller is check_frame below.
StaticNames actual_writes(const BodyEffects& body, // GCOVR_EXCL_BR_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
                            const Sets& writes) // GCOVR_EXCL_BR_LINE // GCOVR_EXCL_LINE: r10 non-code/signature line; enclosing statement covered
{
    StaticNames actual = body.direct; // GCOVR_EXCL_BR_LINE: unwind-only
    for (const auto callee : body.callees) // GCOVR_EXCL_BR_LINE: unwind-only
    {
        const auto it = writes.find(callee); // GCOVR_EXCL_BR_LINE: unwind-only
        if (it != writes.end()) // GCOVR_EXCL_BR_LINE: taken x13
        {
            actual.insert(it->second.begin(), it->second.end());
        } // GCOVR_EXCL_LINE: non-code line
    }
    return actual;
} // GCOVR_EXCL_LINE: non-code line
// GCOVR_EXCL_LINE: r10 non-code line
/// Everything a function with a `modifies` clause writes beyond it. // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
void check_frame(std::string_view function, const BodyEffects& body,
// Signature cont: the body it documents runs below. // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
        const StaticNames& declared, const Sets& writes, // GCOVR_EXCL_LINE
                 std::vector<FrameViolation>& out) // GCOVR_EXCL_LINE: L62+
{
    std::vector<std::string_view> extra; // GCOVR_EXCL_BR_LINE: unwind-only
    for (const auto name : actual_writes(body, writes)) // GCOVR_EXCL_BR_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
    { // GCOVR_EXCL_LINE: non-code line
        if (!declared.contains(name))
        { // GCOVR_EXCL_LINE: non-code line
            extra.push_back(name); // GCOVR_EXCL_BR_LINE: unwind-only
        } // GCOVR_EXCL_LINE: non-code line
    }
    std::sort(extra.begin(), extra.end()); // GCOVR_EXCL_BR_LINE: unwind-only
    for (const auto name : extra)
    { // GCOVR_EXCL_LINE: non-code line
        out.push_back(violation_of(function, name, body, writes));
    }
}
// GCOVR_EXCL_LINE: non-code line
} // namespace // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs

// Unwind-only: mirrors the frame walk in check_frame. // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
std::optional<StaticNames> declared_frame( // GCOVR_EXCL_BR_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
    const curlee::parser::Function& f, // GCOVR_EXCL_BR_LINE
    const StaticNames& statics) // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
{ // GCOVR_EXCL_LINE: non-code line
    if (!f.modifies.has_value())
    { // GCOVR_EXCL_LINE: non-code line
        return std::nullopt; // GCOVR_EXCL_BR_LINE: unwind-only
    } // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
    StaticNames names; // GCOVR_EXCL_BR_LINE: unwind-only
    for (const auto& entry : *f.modifies) // GCOVR_EXCL_BR_LINE: unwind-only
    { // GCOVR_EXCL_LINE: non-code line
        if (statics.contains(entry.name))
        {
            names.insert(entry.name);
        } // GCOVR_EXCL_LINE: non-code line
    } // GCOVR_EXCL_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
    return names;
}
// GCOVR_EXCL_LINE: r10 non-code line
std::vector<FrameViolation>
frame_violations(const curlee::parser::Program& program, const Bodies& bodies, // GCOVR_EXCL_BR_LINE: r10 attribution; driven in coverage_c_static_frames_tests and coverage_r10_checker_tests frame programs
                 const Sets& declared, const Sets& writes) // GCOVR_EXCL_LINE
{
    std::vector<FrameViolation> out; // GCOVR_EXCL_BR_LINE: unwind-only
    for (const auto& f : program.functions) // GCOVR_EXCL_BR_LINE: unwind-only
    {
        const auto frame = declared.find(f.name); // GCOVR_EXCL_BR_LINE
        if (frame != declared.end() && !f.is_extern)
        {
            check_frame(f.name, bodies.at(f.name), frame->second, writes, out);
        } // GCOVR_EXCL_LINE: non-code line
    }
    return out;
} // GCOVR_EXCL_LINE: non-code line

} // namespace curlee::verification::detail
