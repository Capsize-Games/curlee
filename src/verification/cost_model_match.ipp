// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary

CostResult CostModel::cost_match(
    const MatchStmt& match, const LoweringContext& ctx,
    const std::unordered_map<std::string_view, FuelEntry>& fuel_table,
    const LoopEntryCtxMap* loop_entry_ctxs)
{
    auto value_cost = cost_expr(match.value, ctx, fuel_table);
    if (std::holds_alternative<Diagnostic>(value_cost))
    {
        return std::get<Diagnostic>(std::move(value_cost));
    }
    z3::expr max_arm = ctx.ctx.int_val(0);
    z3::expr preceding_dispatch_cost = ctx.ctx.int_val(0);
    bool any_arm = false;
    for (const auto& arm : match.arms)
    {
        if (arm.body == nullptr)
        {
            continue;
        }
        auto arm_cost = cost_block(
            *arm.body, ctx, fuel_table, loop_entry_ctxs);
        if (std::holds_alternative<Diagnostic>(arm_cost))
        {
            return std::get<Diagnostic>(std::move(arm_cost));
        }
        // Each tested arm uses LoadLocal, EnumIs and JumpIfFalseLong.
        // A selected arm adds a JumpLong and, when bound, three payload ops.
        const auto payload_cost =
            ctx.ctx.int_val(arm.pattern.payload_name.has_value() ? 3 : 0);
        const z3::expr dispatch_cost = preceding_dispatch_cost +
                                       ctx.ctx.int_val(4) + payload_cost;
        const z3::expr path_cost = dispatch_cost +
                                   std::get<z3::expr>(arm_cost);
        max_arm = any_arm ? cost_model_detail::z3_max(max_arm, path_cost)
                          : path_cost;
        any_arm = true;
        preceding_dispatch_cost = preceding_dispatch_cost + ctx.ctx.int_val(3);
    }
    const z3::expr base = ctx.ctx.int_val(1) + std::get<z3::expr>(value_cost);
    return base + (any_arm ? max_arm : ctx.ctx.int_val(0));
}
