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
                            const BodyEffects& body, const Sets& writes)
{
    if (const auto site = body.write_sites.find(name);
        site != body.write_sites.end())
    {
        return FrameViolation{function, name, site->second, {}};
    }
    for (const auto& [callee, span] : body.call_sites)
    {
        const auto it = writes.find(callee);
        if (it != writes.end() && it->second.contains(name))
        {
            return FrameViolation{function, name, span, callee};
        }
    }
    return FrameViolation{function, name, {}, {}};
}

/// Everything a function writes: its own writes and its callees'.
StaticNames actual_writes(const BodyEffects& body, const Sets& writes)
{
    StaticNames actual = body.direct;
    for (const auto callee : body.callees)
    {
        const auto it = writes.find(callee);
        if (it != writes.end())
        {
            actual.insert(it->second.begin(), it->second.end());
        }
    }
    return actual;
}

/// Everything a function with a `modifies` clause writes beyond it.
void check_frame(std::string_view function, const BodyEffects& body,
                 const StaticNames& declared, const Sets& writes,
                 std::vector<FrameViolation>& out)
{
    std::vector<std::string_view> extra;
    for (const auto name : actual_writes(body, writes))
    {
        if (!declared.contains(name))
        {
            extra.push_back(name);
        }
    }
    std::sort(extra.begin(), extra.end());
    for (const auto name : extra)
    {
        out.push_back(violation_of(function, name, body, writes));
    }
}

} // namespace

std::optional<StaticNames> declared_frame(const curlee::parser::Function& f,
                                          const StaticNames& statics)
{
    if (!f.modifies.has_value())
    {
        return std::nullopt;
    }
    StaticNames names;
    for (const auto& entry : *f.modifies)
    {
        if (statics.contains(entry.name))
        {
            names.insert(entry.name);
        }
    }
    return names;
}

std::vector<FrameViolation>
frame_violations(const curlee::parser::Program& program, const Bodies& bodies,
                 const Sets& declared, const Sets& writes)
{
    std::vector<FrameViolation> out;
    for (const auto& f : program.functions)
    {
        const auto frame = declared.find(f.name);
        if (frame != declared.end() && !f.is_extern)
        {
            check_frame(f.name, bodies.at(f.name), frame->second, writes, out);
        }
    }
    return out;
}

} // namespace curlee::verification::detail
