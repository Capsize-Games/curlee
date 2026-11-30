// SPDX-License-Identifier: Apache-2.0
#include "static_effects_detail.h"

#include <curlee/verification/body_effects.h>
#include <curlee/verification/static_effects.h>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace curlee::verification
{
namespace detail
{

StaticNames static_names(const curlee::parser::Program& program,
                         bool only_extern)
{
    StaticNames names;
    for (const auto& s : program.statics)
    {
        if (!s.is_const && (!only_extern || s.is_extern))
        {
            names.insert(s.name);
        }
    }
    return names;
}

namespace
{

/// Adds what every callee of a function has to that function's own set;
/// true if anything was new.
bool absorb_callees(const BodyEffects& body, const Sets& sets,
                    StaticNames& mine)
{
    bool changed = false;
    for (const auto callee : body.callees)
    {
        const auto it = sets.find(callee);
        if (it == sets.end() || &it->second == &mine)
        {
            continue;
        }
        for (const auto name : it->second)
        {
            changed = mine.insert(name).second || changed;
        }
    }
    return changed;
}

} // namespace

void close_over_calls(const Bodies& bodies, Sets& sets,
                      const StaticNames& fixed)
{
    bool changed = true;
    while (changed)
    {
        changed = false;
        for (const auto& [name, body] : bodies)
        {
            if (!fixed.contains(name))
            {
                changed = absorb_callees(body, sets, sets[name]) || changed;
            }
        }
    }
}

} // namespace detail

namespace
{

using detail::Bodies;
using detail::PhysSets;
using detail::Sets;

/// What a caller must assume a call to each function writes: the frame it
/// declares, else what its body and its callees write.
Sets effective_writes(const curlee::parser::Program& program,
                      const Bodies& bodies, const StaticNames& externs,
                      const Sets& declared)
{
    Sets writes;
    StaticNames fixed;
    for (const auto& f : program.functions)
    {
        const auto frame = declared.find(f.name);
        if (frame != declared.end())
        {
            writes[f.name] = frame->second;
            fixed.insert(f.name);
        }
        else
        {
            writes[f.name] = f.is_extern ? externs : bodies.at(f.name).direct;
        }
    }
    detail::close_over_calls(bodies, writes, fixed);
    return writes;
}

/// The body of every function, and the frame of each that declares one.
void walk_functions(const curlee::parser::Program& program,
                    const StaticNames& statics, Bodies& bodies, Sets& declared)
{
    for (const auto& f : program.functions)
    {
        bodies.emplace(f.name, walk_body_effects(statics, f));
        if (auto frame = detail::declared_frame(f, statics))
        {
            declared.emplace(f.name, std::move(*frame));
        }
    }
}

} // namespace

const StaticNames& StaticEffects::writes_of(std::string_view callee) const
{
    static const StaticNames none; // GCOVR_EXCL_BR_LINE: r10 ternary
    const auto it = writes.find(callee);
    return it == writes.end() ? none : it->second;
}

const PhysFrame& StaticEffects::phys_writes_of(std::string_view callee) const
{
    static const PhysFrame none; // GCOVR_EXCL_BR_LINE: static-guard duplicate (init taken once, skip taken on the second same-process call; sibling record shows both); mirrors touches_of below
    const auto it = phys_writes.find(callee);
    return it == phys_writes.end() ? none : it->second;
}

const StaticNames& StaticEffects::touches_of(std::string_view callee) const
{
    static const StaticNames none; // GCOVR_EXCL_BR_LINE: r10 ternary
    const auto it = touches.find(callee);
    return it == touches.end() ? none : it->second;
}

const StaticNames&
StaticEffects::contract_statics_of(std::string_view callee) const
{
    static const StaticNames none; // GCOVR_EXCL_BR_LINE: r10 ternary
    const auto it = contract_statics.find(callee);
    return it == contract_statics.end() ? none : it->second;
}

bool StaticEffects::mentions_static(std::string_view caller,
                                    std::string_view name) const
{
    const auto it = mentions.find(caller);
    return it != mentions.end() && it->second.contains(name);
}

StaticEffects compute_static_effects(const curlee::parser::Program& program)
{
    const StaticNames statics = detail::static_names(program, false);
    Bodies bodies;
    Sets declared;
    walk_functions(program, statics, bodies, declared);
    StaticEffects out;
    out.writes = effective_writes(
        program, bodies, detail::static_names(program, true), declared);
    out.frame_violations =
        detail::frame_violations(program, bodies, declared, out.writes);
    const PhysSets declared_phys = detail::declared_phys_frames(program);
    out.phys_writes =
        detail::effective_phys_writes(program, bodies, declared_phys);
    const std::vector<FrameViolation> phys_violations =
        detail::phys_frame_violations(program, bodies, declared_phys,
                                      out.phys_writes);
    out.frame_violations.insert(out.frame_violations.end(),
                                phys_violations.begin(),
                                     phys_violations.end());
    out.contract_statics = detail::contract_statics(program, statics);
    out.mentions = detail::mentioned_statics(bodies, out.contract_statics);
    out.touches = detail::touched_statics(bodies, out.writes, out.mentions);
    return out;
}

} // namespace curlee::verification
