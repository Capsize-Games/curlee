// SPDX-License-Identifier: Apache-2.0
#include "codegen_internal.h"

namespace curlee::codegen
{

CodegenResult codegen_freestanding_c(
    const curlee::parser::Program& program,
    const curlee::types::TypeInfo* type_info, bool freestanding_i386,
    const std::vector<curlee::source::Span>* unproven_array_accesses,
    const std::vector<UnprovenNarrowingStore>* unproven_narrowing_stores,
    const std::vector<ProvenInt32Let>* proven_int32_lets,
    const std::vector<ProvenInt32Divmod>* proven_int32_divmods)
{
    CEmitter emitter;
    emitter.set_type_info(type_info);
    emitter.set_freestanding_i386(freestanding_i386);
    emitter.set_unproven_array_accesses(unproven_array_accesses);
    emitter.set_unproven_narrowing_stores(unproven_narrowing_stores);
    emitter.set_proven_int32_lets(proven_int32_lets);
    emitter.set_proven_int32_divmods(proven_int32_divmods);
    return emitter.run(program);
}

std::optional<std::string_view> hosted_capability_for_builtin(
    std::string_view name)
{
    if (name == "print")
    {
        return "io.stdout";
    }
    if (name == "__read_line")
    {
        return "io.stdin";
    }
    if (name == "__fs_read_text")
    {
        return "fs.read";
    }
    if (name == "__fs_write_text")
    {
        return "fs.write";
    }
    if (name == "__tty_clear" || name == "__tty_write_at" ||
        name == "__tty_flush")
    {
        return "io.tty";
    }
    if (name == "__rng_next_int")
    {
        return "rng.seeded";
    }
    return std::nullopt;
}

CodegenResult codegen_hosted_c(
    const curlee::parser::Program& program,
    const curlee::types::TypeInfo* type_info,
    const std::set<std::string>& baked_caps,
    std::optional<std::uint64_t> baked_seed, bool freestanding_i386,
    const std::vector<curlee::source::Span>* unproven_array_accesses,
    const std::vector<UnprovenNarrowingStore>* unproven_narrowing_stores,
    const std::vector<ProvenInt32Let>* proven_int32_lets,
    const std::vector<ProvenInt32Divmod>* proven_int32_divmods)
{
    if (const auto bake = check_hosted_bake(program, baked_caps, baked_seed))
    {
        return *bake;
    }
    CEmitter emitter;
    emitter.set_type_info(type_info);
    emitter.set_freestanding_i386(freestanding_i386);
    emitter.set_hosted_mode(true);
    emitter.set_baked_caps(baked_caps);
    emitter.set_baked_seed(baked_seed);
    emitter.set_unproven_array_accesses(unproven_array_accesses);
    emitter.set_unproven_narrowing_stores(unproven_narrowing_stores);
    emitter.set_proven_int32_lets(proven_int32_lets);
    emitter.set_proven_int32_divmods(proven_int32_divmods);
    CodegenResult result = emitter.run(program);
    if (!std::holds_alternative<std::string>(result))
    {
        return result;
    }
    // A successful run has a runnable `main`, so the tail always
    // finds its entry.
    std::get<std::string>(result) +=
        build_hosted_main(program, baked_caps, baked_seed);
    return result;
}

} // namespace curlee::codegen
