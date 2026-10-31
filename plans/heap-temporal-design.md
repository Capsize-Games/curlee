# #339: owning heap and temporal checks

Deferred from first-image WXRQ delivery by the owner on October 28, 2026.
Implementation remains paused; this design is retained as a separate backlog.
Follow the [WXRQ deployment plan](../../joe/plans/hetzner-replacement/deployment-plan.md).
Do not start heap work automatically after slice coverage or discard its plans
and collateral during the pause.

Architecture for the work after the readonly slice phase. This is not an
implementation or coverage result. The source issue requires symbolic bounds,
single ownership, disjoint live regions, and type errors for use-after-free and
double-free. General `File<Open>` typestate from #263 remains separate; this
step needs its ownership vocabulary for `Box` specifically.

## Source surface

Use `Box<[T]>` for one owning dynamic array. Supported elements match the
current fixed-array element fragment: Int/U8/U16/U32/U64, plus structs whose
fields are Int, Bool or those unsigned widths. Standalone Bool arrays remain
unsupported by the current array element predicate; do not add them implicitly.
Reject nested owners, stored borrowed slices,
owners in globals/structs/enums, and foreign functions with Box arguments or
results until their ownership contracts have a checked design.

Use a typed allocation builtin `box_new::<T>(length, initial_value)` and an AST
node that records the element type. This does not introduce generic user
functions. The builtin must resolve/type-check the element and initializer,
including the existing unsigned narrowing obligations. Allocation constructs
an owning value; it never creates an ordinary copyable array value.

Add a distinct Box type marker/TypeKind. Do not represent an owner as Array
or overload the slice marker. `TypeName` currently stores a simple `type_arg`,
which cannot encode `Box<[T]>`; add an explicit Box shape while keeping the
existing fixed-array/slice representation unchanged. Append aggregate fields
and serialized enum/opcode values so old positional initializers and bytecode
tags retain their meaning. Parse the typed builtin into a dedicated allocation
AST node; do not mistake its type argument for a comparison expression.
The explicit `::<` constructor form avoids stealing ordinary comparisons
against an existing variable named `box_new`.

Audit every AST traversal when adding the allocation node: resolver, type
checking, ownership/effect analysis, identifier collection, contract lowering,
executed-expression obligations, VM emission and C emission. The length and
initializer expressions execute before allocation can fail. Their arithmetic
must retain the existing strict-overflow obligations, including a returned
allocation or a discarded owning expression. Extend the shared expression
walker and preserve the return-without-ensures regressions from `0349319`
and `895ea05`; a new parent node must not hide its executed children. Include
positive and overflow-rejection fixtures for arithmetic in both arguments.

`len(owner)` reads its actual logical element count. `box_ok(owner)` reports
allocation success without consuming it. `owner[i]` reads or writes through
the one live owner and needs a proved index bound. `box_free(owner)` consumes
the owner. A binding initializer, by-value argument or return of an owner
moves it; it never copies ownership. A synchronous `&owner` argument borrows
it as a readonly slice with its actual length. Borrowed slices remain
parameter-only and cannot escape through storage or returns.

Allocation is fallible. On failure, the result is still a consumable Box value
with `box_ok == false`, length zero and no accessible extent. This keeps error
handling explicit without requiring a new Option/linear-enum implementation.
It must still be freed or moved. A failed descriptor owns no arena slot or
extent. Its source-level ownership identity is separate from the allocator's
generation counter. Free on a failed descriptor consumes/clears it and makes
no allocator change. Successful zero-length allocation has
`box_ok == true` and length zero; the status distinguishes it from failure.
It consumes one live allocation slot and a nonwrapping generation, with no
accessible bytes. Neither case permits an element access. Invalid lengths, exhausted byte/slot
budgets and exhausted allocation identities fail without exposing data.
Even after allocator identity exhaustion, allocation can return a consumable
failed descriptor without minting an allocation identity. Failed descriptors
do not occupy the 64 live-allocation slots.

## Ownership flow before Z3

Add an ownership pass after type resolution and before verification. Track
binding identity separately from its spelling, with states pending
initialization, live and consumed. A newly declared owner shadows its name
before its initializer, matching resolver/type-checker binding order. It is
not live until construction or transfer completes. Reject element access,
borrowing, moves, `len` and `box_ok` on that pending owner; never fall through
to an outer same-named owner. Unlike a fixed array's compile-time shape, a
Box's length/status do not exist before construction. Test this distinction
with shadowing and constructor-argument controls.

Allocation and owning parameters create live identities. Moves transfer an
identity and consume the source binding; free consumes it without a recipient.
Reads, borrows, status/length queries, repeated free and repeated move through
a consumed binding are span-precise type/ownership errors.

Check all arguments as one transfer set before applying their moves. Allow
multiple readonly borrows of the same owner in a call. Reject two by-value
transfers, or any by-value transfer mixed with a borrow of that owner,
regardless of argument order. Readonly reborrows may coexist only
while the original owner remains live. Existing slice parameters cannot be
turned back into owners. A Box borrow cannot cross an extern boundary in this
milestone: an unchecked callee could retain its raw pointer. Reject that path
explicitly rather than treating an extern parameter as a nonescaping borrow.

This check must follow the whole call graph. Compute a per-slice-parameter
escape summary to a fixed point, including recursive calls. Passing a view to
an extern, taking its raw address, or forwarding it into an escaping parameter
makes that parameter escaping. Reject a Box borrow into such a parameter even
when the immediate callee is an ordinary Curlee function. Track aliases and
reborrows by binding identity. A direct-call-only check would let a wrapper
retain the view after the owner is freed. Preserve the existing explicitly
trusted raw-address surface for other callers; it does not provide a checked
Box loan. Test direct, two-wrapper and recursive forwarding, plus a genuinely
nonescaping readonly helper. Do not infer a noescape contract for an unchecked
external body.

Every live local owner must be freed or transferred on every reachable exit
from its scope, including early returns. A branch join must agree about the
state of every surviving owner; reject live-versus-consumed joins instead of
silently treating either path as safe. Both branches consuming the same owner
are valid. Shadowing uses binding identities and restores the outer scope.
This applies to temporary owning results too: discarding an allocation or a
function's Box result is an unconsumed-owner error. Binding or returning that
result transfers its temporary identity exactly once.

Loans cover the complete call, including evaluation of its arguments. Reject
an owner transfer mixed with any other use of that owner in the argument set,
including length/status queries and uses inside nested calls. This prevents
an outer borrowed view surviving an argument expression that consumes it.

The first backend fragment must not rely on C argument or operand evaluation
order. Require allocation, free and calls that can affect heap ownership to
occupy a whole statement, binding initializer or return expression; bind
intermediate owning results explicitly. Reject such calls nested inside
arguments or larger arithmetic/boolean expressions until sequenced lowering
exists. Compute this effect transitively, including a function that allocates
and frees only local Boxes. By-value Box arguments are live binding names;
multiple distinct moves commute, but another argument cannot observe a moved
owner. Add diagnostics and VM/C parity fixtures for these restrictions. Do
not claim this resolves the pre-existing general codegen correspondence gaps.

Evaluate allocation length and initializer exactly once in source/VM order,
including failed and zero-length allocations. Apply the same sequencing rule
to Box index and store operands. Heap effects alone are insufficient: one
operand may call a function that writes a global read by another operand.
Emit sequenced temporaries for the supported fragment or reject effectful
operands using transitive static, extern and unsafe effects as well as heap
effects. Keep pure helpers usable and test both accepted and rejected cases.

For the first loop fragment, an iteration must preserve all outer ownership
states. An owner created inside the body must be consumed before that
iteration ends. Reject ownership-state changes carried around the back edge;
do not approximate them using only the first iteration. This restriction must
have explicit positive/negative diagnostics and be documented as a supported
fragment limit. General ownership loop invariants belong to a later extension.

## Verifier model

For each live owner, maintain allocation/region identity, element metadata,
actual length, success status, and array or scalar-field array terms. Length
is nonnegative and within signed Int range. Success implies the requested
length and initialized element values; failure implies length zero. Do not
assume success merely because a requested length fits the configured pool.

Distinct simultaneously live owning regions are disjoint. This is an
allocator obligation backed by runtime checks and tests, not an assumption
about arbitrary pointers. Move retains the region identity; free removes its
live region. Zero-length extents have no readable/writable elements. Z3 only
receives uses that passed the ownership pass. It must not be asked to prove
that an already consumed binding is live.

Owning call/return transfer must preserve lengths and supported contracts.
The returned owner may be an input allocation or a new allocation. Never
assume its physical address is new. Its uniqueness can imply separation from
the caller's other live owners only because those owners cannot escape into
the callee except through checked borrowing. Contract reads do not perform
runtime ownership moves; pre-call snapshots remain specification data.

## Runtime boundary

The current VM uses shared array references and the freestanding runtime has
no allocator. Both representations must change for this feature. VM owning
values need explicit move/consume behavior; copying a shared_ptr is not an
ownership implementation. Moving clears the source VM slot and C descriptor.
VM accesses and frees validate the allocation's generation and liveness;
copied malformed descriptors and stale views must fail after free/slot reuse.
Shared VM metadata may enforce invalidation, but it must not mint a second
owner. Generated C needs an owner descriptor with pointer,
logical length, allocation identity/status and explicit move/free operations.
Readonly slice calls pass only the borrowed pointer and length.

The VM view retains slot/generation validation metadata. A native C slice
pointer/length pair has no generation field: its safety relies on the checked
synchronous borrow and noescape rules. Do not claim runtime stale-pointer
detection for arbitrary malformed C. Failed descriptors expose no extent and
have no allocator generation; compiler binding identity governs their linear
use. VM liveness metadata may invalidate copied failed values, but no separate
nonwrapping allocation ID is minted for them. Copied inert failure descriptors
at the C boundary are outside the source ownership guarantee.

Keep a legitimate failed allocation distinct from an uninitialized or
consumed native descriptor. Use an explicit state so clearing a moved/freed
descriptor to zero cannot create a new consumable failed value. Validate
state, pointer and length combinations before use. This does not establish
linearity for arbitrary native copies of a failed descriptor.

The byte arena needs an explicit C object-representation strategy. Copy
representations between arena bytes and properly typed locals for loads and
stores; calculate checked offsets through byte pointers. Do not rely on
casting arena bytes to `T*` and dereferencing them, or weaken optimization
flags to avoid this requirement. The readonly slice pointer/length ABI cannot
identify a Box-backed view, so slice element lowering must use the same safe
access path for scalar and struct-field reads, including nested forwarding.
Keep fixed-reference ABI unchanged and reject Box-to-fixed-reference coercion.
Only valid typed values initialize or store payload bytes. Forged native data
is outside the source-level guarantee.

This is a design inference from the native backend's object representation,
informed by [GCC's aliasing rules](https://gcc.gnu.org/onlinedocs/gcc-14.2.0/gcc/Optimize-Options.html),
[Clang's representation-copy guidance](https://clang.llvm.org/docs/UsersManual.html#strict-aliasing)
and [WG14's effective-type discussion](https://open-std.org/jtc1/sc22/wg14/www/docs/n1762.htm).
Preserve the freestanding memcpy/memset implementation and compile/link gates.
Test every supported element shape and mixed-type arena reuse at O0/O2;
examples alone do not establish C language semantics.

Provide a bounded allocator with the same declared byte/slot profile in the
VM and freestanding runtime. No libc malloc dependency is permitted. The
initial development profile uses a one-MiB arena and at most 64 live slots;
these are testable limits, not JOEOS capacity claims. Host application/kernel
adoption must explicitly select and account for its profile.

Validate length, element-storage budget, alignment and multiplication before
reserving an extent. Check intervals without computing unchecked address sums.
Live extents must never overlap. Free clears the extent before reuse and
invalidates its generation. Allocation identities do not wrap; exhaustion
fails closed. Successful empty owners reserve a distinct identity even though
they expose no elements. Allocation failure must not evict another owner.

Use one global nonwrapping allocation-generation counter. Issue its last
representable positive generation only for a successful allocation, then
refuse all later successful allocations, including empty ones. Existing live
owners can still be freed; free does not increment or wrap the counter.
Failed attempts before the last generation is issued do not consume it.

Use the same deterministic first-fit policy in both runtimes. Divide the
arena into eight-byte units and round positive reservations upward to whole
units after checking the requested byte count. Every live positive extent is
unit-aligned. Search gaps in ascending address order against the at most 64
live slots; freeing a slot makes adjacent gaps available as one gap without
requiring an unbounded free-list allocation. Empty allocations occupy a slot
but take no units. Failure must preserve all slots, extents and existing
payloads. Free/reuse tests must check fragmentation, gap selection and
coalescing behavior as well as the 64th/65th-slot boundary.

Before multiplication require `0 <= length <= arena_bytes / element_budget`
with a positive validated element budget. Placement uses that declared
budget for both backends. Convert the checked byte count to units by division
and a nonzero-remainder increment, then check it against remaining units.
Keep the arena base eight-byte aligned. Native `sizeof(T)` only checks that
the actual representation fits its declared reservation; it does not silently
change VM/C allocation success or fragmentation behavior.

Canonical reservation size and native element stride are separate. Native
elements may use dense `sizeof(T)` stride inside the checked reservation when
the generated size/alignment assertions pass. Do not treat the reserved byte
budget as a native layout or wire serialization format.

Use target-independent storage budgets for supported elements so exhaustion
fixtures have defined VM/native behavior. Scalar budgets match their declared
storage widths. A supported struct may reserve eight bytes per scalar field
(at least eight bytes), with generated-C assertions that its actual size fits
that budget and its alignment is at most eight bytes. The VM uses that declared
budget rather than sizeof(Value). This deliberately reserves padding; it must not
pretend the byte budget is a packed serialization format.

Record the allocator, target layout assertions, emitted ownership operations
and native caller assumptions in the assurance registry. Source clearing is
not a physical-erasure claim. This model provides no concurrent allocation,
arbitrary raw-pointer aliasing, DMA isolation or hardware tenant isolation.

## Required evidence

Keep focused RED collateral before each implementation step. Cover successful,
empty, failed, overflowing and exhausted allocations; initialization and index
bounds; move at let/call/return; two distinct live regions; allocation failure
preserving existing owners; shadowing; balanced and rejected loop transfers;
branch joins; early returns; missing consumption; use after move/free and
double-free before Z3. Exercise every supported element shape and malformed
AST/bytecode boundary where the public pipeline normally rejects input first.

Run VM/generated-C parity at O0 and O2, allocator boundary/corruption tests,
and the affected freestanding compile/link/native checks. Prove every added
or changed executable line, function and branch from fresh gcovr HTML. The
existing 100% full-repository merge/release gate remains blocking. Phase-one
slice results cannot qualify any of these ownership/runtime changes.

The current coverage script filters `src/` and `include/`; it does not
instrument native runtime C merely because a codegen test emits or compiles
it. Add a guarded native coverage driver and HTML reporting for every new or
changed allocator runtime source. Exercise real allocator branches, including
failure and exhaustion paths. C++ emitter coverage and green native tests do
not substitute for that C coverage evidence. Keep the existing gates and do
not introduce exclusions to conceal runtime gaps.
