# Remaining verification delivery

The deferred language-backlog order is to finish all of #339, then #340,
#341 and #345. The owner revised WXRQ priorities on October 28, 2026: these
optional features are not first-image prerequisites, and implementation remains
paused. Follow the [WXRQ deployment plan](../../joe/plans/hetzner-replacement/deployment-plan.md).
This file records designs for later work; none of the features below is
implemented or qualified by this file.

The issue acceptance criteria were read on October 29 UTC (October 28 local).
The private snapshot is
`/media/joe/Megatron/joeos-server/20261028-language-adoption/remaining-issue-snapshot.json`.
Keep the existing #342 taxonomy, #343 trust path and #344 registry, and update
their affected rows when behavior actually changes. Documentation is not a
substitute for the code and failing/passing collateral required by the owner.

## #340: provenance after ownership

Use a distinct `Ptr<T>` representation. An integer address is not a checked
pointer. Construction records a source object identity, logical element
extent and element offset; arithmetic changes the offset without changing
the object identity. Bindings with the same spelling in different scopes
have different identities. A Box move retains its allocation identity rather
than creating a new region from the destination spelling.

The first fragment should support readonly element pointers and checked
offset/read operations. Do not add pointer writes, stored pointers, returned
local pointers, arbitrary native pointer import, or an Int-to-Ptr conversion
implicitly. A pointer into a Box is a loan and participates in the #339
ownership/noescape analysis. A loan cannot outlive its owner or cross a move
or free. A pointer into a fixed array cannot escape its scope. Function
parameters may borrow a pointer only through checked nonescaping signatures.

Prove offset arithmetic in mathematical integers before lowering it to
native offsets. Require the same object for pointer comparison/difference;
reject cross-object use even if two native addresses happen to be adjacent.
Represent the one-past position explicitly if it is supported, with a stricter
`0 <= offset < length` obligation for reads. Empty arrays permit no read.
Native byte offsets and multiplication also need checked representation
limits. VM metadata must retain identity and liveness rather than storing
only an integer address. Native loads from byte-arena-backed objects retain
the representation-copy rules in `heap-temporal-design.md`.

An explicit trusted raw-address conversion must never permit reconstruction
of provenance from the integer. Track escape by object identity, including
all aliases, so retaining another pointer alias cannot bypass an
escaped-then-read rejection. Reject raw escape of a checked Box loan under
the initial noescape model. Existing `addr_of` remains a separately documented
trusted boundary; it must not silently acquire the Ptr guarantee.

Before implementing syntax, preserve failing fixtures for an in-bounds
offset read, out-of-bounds and one-past reads, same-spelling/different-object
access, escape through an alias, scope exit, and an owner move/free with an
outstanding loan. Add native/VM parity at O0/O2 and malformed descriptor
controls. These are required checks, not current results.

## #341: physical and external framing

Keep named-static effects and physical byte ranges as distinct frame entries.
The current `Function::modifies` represents named statics only. Add a tagged
range entry rather than encoding a range as a static name. An explicit empty
frame is different from an absent frame.

Use half-open byte intervals with a checked start and length. Prove a
nonnegative length, representable address, and no endpoint wrap before using
an interval. A typed physical write must fit its complete access width in a
listed range. Require containment for direct writes and callee effects;
unknown containment fails closed. Recursive call summaries need a fixed
point, and call-site ranges must be instantiated from actual arguments.
Keep address/length evaluation and strict-overflow obligations visible to
the existing walkers.

An annotated external body remains trusted. Its declared static and physical
effects are promises to audit and register, not facts proved about its native
implementation. An unannotated legacy extern retains conservative havoc;
the new checked profile requires explicit effects instead of treating a
missing clause as purity. A new trusted mapping/disjointness assumption needs
an assurance-registry row before it can preserve facts about an external
static that might alias a declared physical range.

At a call, forget the listed writable state and retain only facts justified
by the frame and checked/trusted nonalias relationships. Do not retain a
range fact merely because interval overlap was not proved. MMIO contents
remain opaque, and devices/DMA can change them independently; this feature
does not make volatile reads stable. Only framing improves.

Preserve failing fixtures before implementing selective forgetting: a listed
range loses its fact, a proved-disjoint unlisted static retains its fact,
overlap/unknown overlap cannot retain it, a caller cannot omit a callee's
write range, and malformed/wrapping/full-width intervals fail. Cover empty,
adjacent and nested intervals, extern annotations and transitive calls.
Native access/oracle tests remain necessary; source framing does not verify
an external implementation or hardware behavior.

## #345: explicit confinement units

Use a canonical source module as the initial static confinement unit. Driver
and tenant names map to those units in a checked target manifest; do not
infer units from function spelling after module merging. The loader must
retain an unforgeable unit identity on declarations and call edges. The
current AST has no such identity, so a flattened program alone cannot prove
this property. Direct front-end APIs need explicit trusted unit metadata in
the checked profile as well.

Give each unit an explicit allowed capability set and each cross-unit call
an explicit capability-transfer policy. A function may exercise only a
capability it actually holds and its unit is allowed to hold. Passing,
returning or storing a capability must preserve its authority identity and
obey the destination unit's grant. Reject an undeclared transfer, including
through a wrapper, aggregate, returned value, static or recursive call edge.
If a capability-bearing aggregate is outside the supported fragment, reject
it explicitly. An opaque runtime Unit value is not authority provenance.

The current type checker searches scopes for any capability with the right
name, and the verifier omits capability values from its logic. Extend this
with binding/authority flow before Z3, reusing ownership vocabulary where
consumption is required. Presence of a same-named token must not substitute
for a grant from an authorized source. Entry grants come from the selected
target manifest/host boundary. Native externs, assembly and MMIO authority
need explicit trusted-unit entries and invalidation checks.

Default-deny undeclared cross-tenant access in the checked profile. Any
permitted shared region or service needs a named edge, authority and data
contract; an import alone grants nothing. Preserve the legacy single-unit
profile as an explicitly limited compatibility mode, without calling it
tenant isolation. JOEOS must opt into the checked profile before claiming
source-level confinement.

This model constrains checked source capability flow. A single-address-space
kernel still has one hardware trust domain: a native driver, arbitrary
physical-memory authority, boot code, compromised compiler or CPU can bypass
it. Address-space, DMA and hostile-tenant isolation require separate JOEOS
mechanisms and target evidence. Do not describe a module manifest as hardware
privilege separation.

Before the fix, record a minimal capability leak between two units and a
wrapper-mediated leak. Then require precise rejection, a permitted explicit
transfer control, entry-grant negatives, malformed manifest controls and
native/VM behavior for the supported profile. Update the guarantee taxonomy
and registry to name the exact unit, enforced edges and trusted escape paths.

## Gates and adoption

Use one supervised Luna worker, guarded serialized jobs, focused failing
collateral and fresh per-line/function/branch HTML evidence for every added
or changed executable path. New template instantiations and native runtime
C helpers count. No coverage exclusions or baseline refresh may conceal a
gap. The repository-wide 100% merge/release gate stays blocking.

After each qualified feature, capture the compiler/runtime inputs and hashes,
run the affected JOEOS module proofs and independent O0/O2 oracles, then run
the affected exact-image/device checks. Do not change the accepted toolchain
lock from a parser-only compatibility result. No merge, tag, push or commit
is authorized by this plan; a merge also needs a named target branch.
