// SPDX-License-Identifier: MIT
#include <algorithm>
#include <curlee/verification/body_effects.h>
#include <curlee/verification/contract_static_mentions.h>
#include <curlee/verification/static_effects.h>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace curlee::verification
{
namespace
{

using Bodies = std::unordered_map<std::string_view, BodyEffects>;
using Sets = std::unordered_map<std::string_view, StaticNames>;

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

/// The statics a `modifies` clause lists, for one function; nothing when the
/// function has no clause.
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

/// Follows the call graph until no function's set grows. A function in
/// `fixed` keeps the set it started with.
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

/// Everything a function with a `modifies` clause writes beyond it.
void check_frame(std::string_view function, const BodyEffects& body,
                 const StaticNames& declared, const Sets& writes,
                 std::vector<FrameViolation>& out)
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
    std::vector<std::string_view> extra;
    for (const auto name : actual)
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

/// What a caller must assume a call to each function writes.
Sets effective_writes(
    const curlee::parser::Program& program, const Bodies& bodies,
    const StaticNames& externs,
    const std::unordered_map<std::string_view, StaticNames>& declared)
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
    close_over_calls(bodies, writes, fixed);
    return writes;
}

/// The statics each function's contract names.
Sets contract_statics(const curlee::parser::Program& program,
                      const StaticNames& statics)
{
    Sets contracts;
    for (const auto& f : program.functions)
    {
        contracts[f.name] = contract_static_mentions(f, statics);
    }
    return contracts;
}

/// The statics each function's own reasoning can involve: what it names, and
/// what the contracts of the functions it calls name.
Sets mentioned_statics(const Bodies& bodies, const Sets& contracts)
{
    Sets mentions;
    for (const auto& [name, body] : bodies)
    {
        StaticNames& mine = mentions[name];
        mine = body.mentioned;
        const auto own = contracts.find(name);
        if (own != contracts.end())
        {
            mine.insert(own->second.begin(), own->second.end());
        }
        for (const auto callee : body.callees)
        {
            const auto it = contracts.find(callee);
            if (it != contracts.end())
            {
                mine.insert(it->second.begin(), it->second.end());
            }
        }
    }
    return mentions;
}

/// What each function may rely on: what it mentions and writes, and what the
/// functions it calls rely on in turn.
Sets touched_statics(const Bodies& bodies, const Sets& writes,
                     const Sets& mentions)
{
    Sets touches;
    for (const auto& [name, body] : bodies)
    {
        StaticNames& mine = touches[name];
        if (!body.is_extern)
        {
            mine = mentions.at(name);
            mine.insert(writes.at(name).begin(), writes.at(name).end());
        }
    }
    close_over_calls(bodies, touches, {});
    return touches;
}

} // namespace

const StaticNames& StaticEffects::writes_of(std::string_view callee) const
{
    static const StaticNames none;
    const auto it = writes.find(callee);
    return it == writes.end() ? none : it->second;
}

const StaticNames&
StaticEffects::contract_statics_of(std::string_view callee) const
{
    static const StaticNames none;
    const auto it = contract_statics.find(callee);
    return it == contract_statics.end() ? none : it->second;
}

bool StaticEffects::mentions_static(std::string_view caller,
                                    std::string_view name) const
{
    const auto it = mentions.find(caller);
    return it != mentions.end() && it->second.contains(name);
}

const StaticNames& StaticEffects::touches_of(std::string_view callee) const
{
    static const StaticNames none;
    const auto it = touches.find(callee);
    return it == touches.end() ? none : it->second;
}

StaticEffects compute_static_effects(const curlee::parser::Program& program)
{
    const StaticNames statics = static_names(program, false);
    Bodies bodies;
    std::unordered_map<std::string_view, StaticNames> declared;
    for (const auto& f : program.functions)
    {
        bodies.emplace(f.name, walk_body_effects(statics, f));
        if (auto frame = declared_frame(f, statics))
        {
            declared.emplace(f.name, std::move(*frame));
        }
    }
    StaticEffects out;
    out.writes = effective_writes(program, bodies, static_names(program, true),
                                  declared);
    for (const auto& f : program.functions)
    {
        const auto frame = declared.find(f.name);
        if (frame != declared.end() && !f.is_extern)
        {
            check_frame(f.name, bodies.at(f.name), frame->second, out.writes,
                        out.frame_violations);
        }
    }
    out.contract_statics = contract_statics(program, statics);
    out.mentions = mentioned_statics(bodies, out.contract_statics);
    out.touches = touched_statics(bodies, out.writes, out.mentions);
    return out;
}

} // namespace curlee::verification
