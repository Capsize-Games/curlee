// SPDX-License-Identifier: LicenseRef-Capsize-Proprietary
#pragma once

#include <curlee/diag/diagnostic.h>
#include <curlee/parser/ast.h>
#include <curlee/types/type_check.h>
#include <curlee/vm/bytecode.h>
#include <variant>
#include <vector>

/**
 * @file emitter.h
 * @brief Bytecode emission API from the compiler's AST.
 */

namespace curlee::compiler
{

/** @brief Result of emitting bytecode: a Chunk or diagnostics. */
using EmitResult = std::variant<curlee::vm::Chunk, std::vector<curlee::diag::Diagnostic>>;

/**
 * @brief Emit VM bytecode for the provided Program or return diagnostics.
 *
 * @param program The checked (and, on the run path, verified) program AST.
 * @param type_info Optional expression types recorded by the type checker. The
 *   VM's float opcodes (issue #305 phase F2) are width- and operator-specific,
 *   so the emitter needs the type of a float expression to choose one; without
 *   @p type_info it falls back to a shape-based float test (a float literal, or
 *   an operator applied to one), which is enough for float *literals* but not
 *   for a float-typed name. Callers on the CLI paths always pass it.
 */
[[nodiscard]] EmitResult emit_bytecode(const curlee::parser::Program& program,
                                       const curlee::types::TypeInfo* type_info = nullptr);

} // namespace curlee::compiler
