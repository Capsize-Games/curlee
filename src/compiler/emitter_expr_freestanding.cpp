// SPDX-License-Identifier: Apache-2.0
#include "emitter_internal.h"

namespace curlee::compiler
{

    void Emitter::emit_expr_node(const curlee::parser::PhysExpr&,
        Span span)
    {
        diags_.push_back(error_at(span,
            "Phys is freestanding-only and not supported in the VM"));
    }

    void Emitter::emit_expr_node(
        const curlee::parser::PhysReadExpr&, Span span)
    {
        diags_.push_back(error_at(span,
            "Phys is freestanding-only and not supported in the VM"));
    }

    void Emitter::emit_expr_node(
        const curlee::parser::PhysWriteExpr&, Span span)
    {
        diags_.push_back(error_at(span,
            "Phys is freestanding-only and not supported in the VM"));
    }

    void Emitter::emit_expr_node(const curlee::parser::PortIOExpr&,
        Span span)
    {
        diags_.push_back(error_at(span,
            "port I/O is freestanding-only and not supported in the VM"));
    }

    void Emitter::emit_expr_node(
        const curlee::parser::RuntimePhysReadExpr&, Span span)
    {
        diags_.push_back(error_at(span,
            "physical memory reads are freestanding-only and not "
            "supported in the VM"));
    }

    void Emitter::emit_expr_node(
        const curlee::parser::RuntimePhysWriteExpr&, Span span)
    {
        diags_.push_back(error_at(span,
            "physical memory writes are freestanding-only and not "
            "supported in the VM")); // GCOVR_EXCL_LINE: stmt fragment; cont execs
    }

    void Emitter::emit_expr_node(const curlee::parser::AddrOfExpr&,
        Span span)
    {
        diags_.push_back(error_at(span,
            "address-of (addr_of) is freestanding-only and not supported "
            "in the VM"));
    }

    void Emitter::emit_expr_node(const curlee::parser::PtrOfExpr&,
        Span span)
    {
        diags_.push_back(error_at(span,
            "checked pointers (ptr_of) are freestanding-only and not "
            "supported in the VM"));
    }

    void Emitter::emit_expr_node(const curlee::parser::PtrReadExpr&,
        Span span)
    {
        diags_.push_back(error_at(span,
            "checked pointer reads (ptr_read) are freestanding-only and not "
            "supported in the VM"));
    }

    void Emitter::emit_expr_node(const curlee::parser::PtrAddrExpr&,
        Span span)
    {
        diags_.push_back(error_at(span,
            "checked pointer addresses (ptr_addr) are freestanding-only and "
            "not supported in the VM"));
    }

    void Emitter::emit_expr_node(
        const curlee::parser::ArrayLiteralExpr&, Span span)
    {
        // `[v; N]` in a value position. Like the freestanding target, the
        // repeat literal is only supported as a `let`/`static` initializer
        // (handled by emit_array_initializer); the front-end rejects it
        // anywhere else, so this is defense in depth.
        diags_.push_back(error_at(span,
            "array literals are only supported as 'let' initializers in "
            "the VM"));
    }

} // namespace curlee::compiler
