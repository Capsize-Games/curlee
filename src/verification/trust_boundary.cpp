// SPDX-License-Identifier: Apache-2.0
#include <curlee/verification/trust_boundary.h>

namespace curlee::verification
{

void TrustBoundaryRecorder::record_extern_fn(std::string_view name,
                                             curlee::source::Span at,
                                             bool has_contracts)
{
    ExternBoundary entry;
    entry.kind = "fn";
    entry.function = std::string(name);
    entry.span = at;
    entry.has_contracts = has_contracts;
    extern_boundaries_.push_back(std::move(entry));
}

void TrustBoundaryRecorder::record_extern_static(std::string_view name,
                                                 curlee::source::Span at,
                                                 bool has_contracts)
{
    ExternBoundary entry;
    entry.kind = "static";
    entry.function = std::string(name);
    entry.span = at;
    entry.has_contracts = has_contracts;
    extern_boundaries_.push_back(std::move(entry));
}

void TrustBoundaryRecorder::record_phys_read(std::string_view name,
                                             curlee::source::Span at)
{
    OpaqueValue entry;
    entry.span = at;
    entry.kind = "phys-read";
    entry.name = std::string(name);
    opaque_values_.push_back(std::move(entry));
}

void TrustBoundaryRecorder::record_port_read(std::string_view name,
                                             curlee::source::Span at)
{
    OpaqueValue entry;
    entry.span = at;
    entry.kind = "port-read";
    entry.name = std::string(name);
    opaque_values_.push_back(std::move(entry));
}

void TrustBoundaryRecorder::record_addr_of(std::string_view name,
                                           curlee::source::Span at)
{
    OpaqueValue entry;
    entry.span = at;
    entry.kind = "addr-of";
    entry.name = std::string(name);
    opaque_values_.push_back(std::move(entry));
}

void TrustBoundaryRecorder::record_global(std::string_view name,
                                          curlee::source::Span at)
{
    OpaqueValue entry;
    entry.span = at;
    entry.kind = "global";
    entry.name = std::string(name);
    opaque_values_.push_back(std::move(entry));
}

void TrustBoundaryRecorder::record_opaque_param(std::string_view name,
                                                curlee::source::Span at)
{
    OpaqueValue entry;
    entry.span = at;
    entry.kind = "param";
    entry.name = std::string(name);
    opaque_values_.push_back(std::move(entry));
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
