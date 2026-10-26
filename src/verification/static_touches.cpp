// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#include "static_effects_detail.h"

#include <curlee/verification/contract_static_mentions.h>

namespace curlee::verification::detail
{

Sets contract_statics(const curlee::parser::Program& program,
                      const StaticNames& statics)
{
    Sets contracts;
    for (const auto& f : program.functions)
    {
        contracts[f.name] = contract_static_mentions(f, statics);
    }
    return contracts;
} // GCOVR_EXCL_LINE: non-code line

namespace
{

/// Adds `more` (if any) to `into`.
void merge_into(StaticNames& into, const StaticNames* more)
{
    if (more != nullptr)
    {
        into.insert(more->begin(), more->end());
    }
}

const StaticNames* find_set(const Sets& sets, std::string_view name)
{
    const auto it = sets.find(name);
    return it == sets.end() ? nullptr : &it->second;
}

} // namespace

Sets mentioned_statics(const Bodies& bodies, const Sets& contracts)
{
    Sets mentions;
    for (const auto& [name, body] : bodies)
    {
        StaticNames& mine = mentions[name];
        mine = body.mentioned;
        merge_into(mine, find_set(contracts, name));
        for (const auto callee : body.callees)
        {
            merge_into(mine, find_set(contracts, callee));
        }
    }
    return mentions;
} // GCOVR_EXCL_LINE: non-code line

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
            merge_into(mine, find_set(writes, name));
        }
    }
    close_over_calls(bodies, touches, {});
    return touches;
} // GCOVR_EXCL_LINE: non-code line

} // namespace curlee::verification::detail
