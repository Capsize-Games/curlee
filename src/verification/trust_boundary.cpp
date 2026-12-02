// SPDX-License-Identifier: Apache-2.0
#include <curlee/verification/trust_boundary.h>

namespace curlee::verification
{

void TrustBoundaryRecorder::record_extern_fn(std::string_view name,
                                             curlee::source::Span at,
                                             bool has_contracts)
{
    extern_boundaries_.push_back(
        ExternBoundary{.kind = "fn",
                       .function = std::string(name),
                       .span = at,
                       .has_contracts = has_contracts});
}

void TrustBoundaryRecorder::record_extern_static(std::string_view name,
                                                 curlee::source::Span at,
                                                 bool has_contracts)
{
    extern_boundaries_.push_back(
        ExternBoundary{.kind = "static",
                       .function = std::string(name),
                       .span = at,
                       .has_contracts = has_contracts});
}

void TrustBoundaryRecorder::record_phys_read(std::string_view name,
                                             curlee::source::Span at)
{
    opaque_values_.push_back(OpaqueValue{
        .span = at, .kind = "phys-read", .name = std::string(name)});
}

void TrustBoundaryRecorder::record_port_read(std::string_view name,
                                             curlee::source::Span at)
{
    opaque_values_.push_back(OpaqueValue{
        .span = at, .kind = "port-read", .name = std::string(name)});
}

void TrustBoundaryRecorder::record_addr_of(std::string_view name,
                                           curlee::source::Span at)
{
    opaque_values_.push_back(
        OpaqueValue{.span = at, .kind = "addr-of", .name = std::string(name)});
}

void TrustBoundaryRecorder::record_global(std::string_view name,
                                          curlee::source::Span at)
{
    opaque_values_.push_back(
        OpaqueValue{.span = at, .kind = "global", .name = std::string(name)});
}

void TrustBoundaryRecorder::record_opaque_param(std::string_view name,
                                                curlee::source::Span at)
{
    opaque_values_.push_back(
        OpaqueValue{.span = at, .kind = "param", .name = std::string(name)});
}

const std::vector<ExternBoundary>&
TrustBoundaryRecorder::extern_boundaries() const
{
    return extern_boundaries_;
}

const std::vector<OpaqueValue>& TrustBoundaryRecorder::opaque_values() const
{
    return opaque_values_;
}

} // namespace curlee::verification
