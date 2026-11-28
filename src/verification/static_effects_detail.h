// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <curlee/parser/ast.h>
#include <curlee/verification/body_effects.h>
#include <curlee/verification/static_effects.h>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

/**
 * @file static_effects_detail.h
 * @brief The steps compute_static_effects is made of.
 */

namespace curlee::verification::detail
{

using Bodies = std::unordered_map<std::string_view, BodyEffects>;
using Sets = std::unordered_map<std::string_view, StaticNames>;
using PhysSets = std::unordered_map<std::string_view, PhysFrame>;

/** @brief Statics that can be written (`extern` ones only, when asked). */
StaticNames static_names(const curlee::parser::Program& program,
                         bool only_extern);

/** @brief The statics a `modifies` clause lists; nothing without a clause. */
std::optional<StaticNames> declared_frame(const curlee::parser::Function& f,
                                          const StaticNames& statics);

/**
 * @brief Follows the call graph until no function's set grows. A function
 * in `fixed` keeps the set it started with.
 */
void close_over_calls(const Bodies& bodies, Sets& sets,
                      const StaticNames& fixed);

/** @brief Every write that a function's `modifies` clause does not list. */
std::vector<FrameViolation>
frame_violations(const curlee::parser::Program& program, const Bodies& bodies,
                 const Sets& declared, const Sets& writes);

/**
 * @brief The `phys[..]` ranges each function with a `modifies` clause
 * lists (issue #341). Present (possibly empty) exactly for those functions.
 */
PhysSets declared_phys_frames(const curlee::parser::Program& program);

/**
 * @brief Follows the call graph until no function's set grows. A function
 * in `fixed` keeps the set it started with.
 */
void close_phys_over_calls(const Bodies& bodies, PhysSets& sets,
                           const StaticNames& fixed);

/**
 * @brief What a caller must assume a call writes physically: the frame it
 * declares, else its body's constant writes and callees' ranges. An
 * `extern fn` without a clause may write anywhere (`unknown`).
 */
PhysSets effective_phys_writes(const curlee::parser::Program& program,
                              const Bodies& bodies, const PhysSets& declared);

/** @brief Every physical write a `modifies` clause does not cover. */
std::vector<FrameViolation>
phys_frame_violations(const curlee::parser::Program& program,
                      const Bodies& bodies, const PhysSets& declared,
                      const PhysSets& effective);

/** @brief The statics each function's contract names. */
Sets contract_statics(const curlee::parser::Program& program,
                      const StaticNames& statics);

/** @brief The statics each function's own reasoning can involve. */
Sets mentioned_statics(const Bodies& bodies, const Sets& contracts);

/** @brief What each function may rely on, through its callees too. */
Sets touched_statics(const Bodies& bodies, const Sets& writes,
                     const Sets& mentions);

} // namespace curlee::verification::detail
