// SPDX-License-Identifier: Apache-2.0
#include "static_effects_detail.h"

#include <algorithm>
#include <optional>
#include <string_view>
#include <vector>

namespace curlee::verification::detail
{
namespace
{

/// True when some listed range covers the write at `addr` of `width`.
bool covers(const std::vector<PhysRange>& declared, std::uint64_t addr,
            std::uint64_t width)
{
    for (const auto& range : declared)
    {
        if (phys_range_covers(range, addr, width))
        {
            return true;
        }
    }
    return false;
}

/// Everything the call at `at` to `callee` may write that no listed range
/// covers.
void check_callee_ranges(std::string_view function,
                         curlee::source::Span at, std::string_view callee,
                         const PhysFrame& actual,
                         const std::vector<PhysRange>& declared,
                         std::vector<FrameViolation>& out)
{
    if (actual.unknown)
    {
        out.push_back(FrameViolation{.function = function,
                                     .span = at,
                                     .callee = callee,
                                     .is_phys = true,
                                     .range_unknown = true});
        return;
    }
    for (const auto& range : actual.ranges)
    {
        if (!covers(declared, range.start, range.end - range.start))
        {
            out.push_back(FrameViolation{.function = function,
                                         .span = at,
                                         .callee = callee,
                                         .is_phys = true,
                                         .range_start = range.start,
                                         .range_end = range.end});
        }
    }
}

} // namespace

PhysSets declared_phys_frames(const curlee::parser::Program& program)
{
    PhysSets declared;
    for (const auto& f : program.functions)
    {
        if (!f.modifies.has_value())
        {
            continue;
        }
        PhysFrame frame;
        for (const auto& entry : *f.modifies)
        {
            if (const auto* range =
                    std::get_if<curlee::parser::ModifiesPhysRange>(&entry))
            {
                frame.ranges.push_back(
                    PhysRange{.start = range->start, .end = range->end});
            }
        }
        declared.emplace(f.name, std::move(frame));
    }
    return declared;
}

void close_phys_over_calls(const Bodies& bodies, PhysSets& sets,
                           const StaticNames& fixed)
{
    bool changed = true;
    while (changed)
    {
        changed = false;
        for (const auto& [name, body] : bodies)
        {
            if (fixed.contains(name))
            {
                continue;
            }
            PhysFrame& mine = sets[name];
            for (const auto callee : body.callees)
            {
                const auto it = sets.find(callee);
                if (it == sets.end() || &it->second == &mine)
                {
                    continue;
                }
                if (it->second.unknown && !mine.unknown)
                {
                    mine.unknown = true;
                    changed = true;
                }
                for (const auto& range : it->second.ranges)
                {
                    const auto same = [&](const PhysRange& have)
                    {
                        return have.start == range.start &&
                               have.end == range.end;
                    };
                    if (std::none_of(mine.ranges.begin(), mine.ranges.end(),
                                     same))
                    {
                        mine.ranges.push_back(range);
                        changed = true;
                    }
                }
            }
        }
    }
}

PhysSets effective_phys_writes(const curlee::parser::Program& program,
                               const Bodies& bodies, const PhysSets& declared)
{
    PhysSets writes;
    StaticNames fixed;
    for (const auto& f : program.functions)
    {
        const auto frame = declared.find(f.name);
        if (frame != declared.end())
        {
            writes[f.name] = frame->second;
            fixed.insert(f.name);
            continue;
        }
        if (f.is_extern)
        {
            // An `extern fn` without a clause may write anywhere: the host
            // code is opaque, so callers fail closed.
            writes[f.name] = PhysFrame{.unknown = true};
            continue;
        }
        PhysFrame own;
        const auto body = bodies.find(f.name);
        if (body != bodies.end())
        {
            for (const auto& site : body->second.phys_writes)
            {
                own.ranges.push_back(
                    PhysRange{.start = site.addr,
                              .end = site.addr + site.width});
            }
            own.unknown = !body->second.phys_unknown_sites.empty();
        }
        writes[f.name] = std::move(own);
    }
    close_phys_over_calls(bodies, writes, fixed);
    return writes;
}

std::vector<FrameViolation>
phys_frame_violations(const curlee::parser::Program& program,
                      const Bodies& bodies, const PhysSets& declared,
                      const PhysSets& effective)
{
    std::vector<FrameViolation> out;
    for (const auto& f : program.functions)
    {
        const auto frame = declared.find(f.name);
        if (frame == declared.end() || f.is_extern)
        {
            continue;
        }
        const BodyEffects& body = bodies.at(f.name);
        for (const auto& site : body.phys_writes)
        {
            if (!covers(frame->second.ranges, site.addr, site.width))
            {
                out.push_back(FrameViolation{
                    .function = f.name,
                    .span = site.at,
                    .is_phys = true,
                    .range_start = site.addr,
                    .range_end = site.addr + site.width});
            }
        }
        for (const auto& at : body.phys_unknown_sites)
        {
            out.push_back(FrameViolation{.function = f.name,
                                         .span = at,
                                         .is_phys = true,
                                         .range_unknown = true});
        }
        // Call sites are in source order, so diagnostics are stable; a
        // callee named by several sites is checked once, at its first.
        std::vector<std::string_view> handled;
        for (const auto& [callee, at] : body.call_sites)
        {
            if (std::find(handled.begin(), handled.end(), callee) !=
                handled.end())
            {
                continue;
            }
            handled.push_back(callee);
            const auto it = effective.find(callee);
            if (it == effective.end())
            {
                continue;
            }
            check_callee_ranges(f.name, at, callee, it->second,
                                frame->second.ranges, out);
        }
    }
    return out;
}

} // namespace curlee::verification::detail
