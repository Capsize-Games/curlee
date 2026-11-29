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

} // namespace curlee::codegen
