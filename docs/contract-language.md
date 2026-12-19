# Contract language

This page describes what a contract can state about functions and module
state. Loop clauses are in [`loop-contracts.md`](loop-contracts.md) and
`fuel` bounds in [`fuel-contracts.md`](fuel-contracts.md).

## Ghost functions in contracts

A `ghost fn` is checked like any other function and never emitted to VM
bytecode or C. Its name can be used in `requires`, `ensures`, loop
`invariant` and `decreases`, and `fuel` clauses:

```curlee
ghost fn in_grid(i: Int) -> Bool { return i >= 0 && i < 16; }

static cells: [Int; 16] = [0; 16];

fn cell(i: Int) -> Int
  [ requires in_grid(i); ]
{
  return cells[i];
}
```

When the body of a ghost function is a single `return <expr>;`, every use in
a contract is replaced by that expression with the arguments substituted for
the parameters. `requires in_grid(i)` therefore means `requires i >= 0 && i <
16`: the verifier proves it at each call and assumes it in the body, and
`cells[i]` is proved in bounds. The clause text is written once instead of
once per function.

### Which ghost functions are expanded

A ghost function is expanded when all of these hold:

- it has no `requires` clause and no contract-block `ghost let`;
- every parameter and the result is `Int`, `Bool` or an unsigned integer
  type (`U8`, `U16`, `U32`, `U64`);
- the body is exactly one `return <expr>;`;
- `<expr>` uses only integer and Boolean literals, the parameters, `!`,
  unary `-`, `+`, `-`, `*` (at least one operand a literal), `/` and `%` (the
  divisor a non-zero literal), the comparison operators, `&&`, `||`, and
  calls to other ghost functions;
- the function does not call itself, directly or through other ghost
  functions.

The restriction to those operators keeps the expansion total: it has a value
for every argument. A body that divides by a parameter, shifts, uses bitwise
operators, reads a static or array, or does anything else is not expanded.

Every other ghost function stays what it was before: an uninterpreted
function symbol. The verifier knows only that equal arguments give equal
results, so `requires ok(i)` for such a function proves nothing about `i`.
Its `ensures` clauses are checked against its body but are not used at call
sites.

### Where the expansion is checked

The body of a ghost function is still verified as an ordinary function, so
its own `ensures` clauses must hold. An error inside an expansion is
reported at the contract that used it, with the function's name.

## Equivalence declarations

An `equiv` declaration proves two functions behaviorally equivalent on
every shared input. It is the compile-time replacement for a regression
test: instead of running both versions on sampled inputs, the verifier
proves no input distinguishes them, and reports a counterexample input
when one does.

```curlee
fn new_sum(v: Int) -> Int {
  return v + 1;
}

equiv new_sum == old_sum forall v where v >= 0;
```

The `==` separator may also be written `≡`. The `forall` clause names
every parameter positionally: entry `i` stands for parameter `i` of each
side, so the two sides may use different parameter names. The `where`
guard is optional and is assumed on both sides. A declaration without
parameters takes no `forall` clause.

The verifier checks both sides by product construction: each parameter
is bound to a fresh symbol per side with a shared-input axiom, the
optional guard is assumed on both sides, both straight-line bodies are
symbolically executed, and the solver is asked for an input where the
return values or the final contents of `&mut` array parameters differ.
A satisfying assignment is reported with the input model; an
unsatisfiable query proves equivalence. A solver `unknown` answer is a
diagnosable error naming the declaration, never a silent pass; the
product query runs under a fixed solver timeout.

The relational `ensures result == old_sum(v);` form proves the same
claim through a ghost call (see "Ghost functions in contracts" above)
and needs no `equiv` declaration. Pre-state snapshots compose with
both forms: a contract-block `ghost let` is lowered on each side's
entry symbols, so two stateful versions of one function (for example
two copy orders over a `&mut` array) can be proven equivalent.

The fragment is straight-line only: both bodies must avoid loops,
branches, calls, address-of/physical/port operations, and
module-level state. Anything outside it fails closed with its own
diagnostic. Loop-bearing equivalence is rejected (only straight-line
bodies are supported). Only `Int`, `Bool`, unsigned
integer, fixed-size array parameters and scalar-or-`Unit` results are
supported; `extern` functions cannot appear because their bodies are
assumed, not verified.

## What a call does to module-level statics

A function writes a static when its body assigns the name (or one of its
elements), passes it as a `&mut` argument, or calls a function that writes it.
The verifier computes this set for every function, following calls to a fixed
point, so recursion and calls through other functions are covered. A
parameter or local with the same name as a static is not the static.

After a call, the verifier knows nothing about the statics in the callee's
set. It keeps what it knew about every other static:

```curlee
static buf: [Int; 4] = [0; 4];
static log: [Int; 4] = [0; 4];

fn note() -> Unit { log[0] = 1; return; }

fn f() -> Int
  [ ensures result == 4; ]
{
  buf[0] = 4;
  note();          // writes `log`, not `buf`
  return buf[0];   // still 4
}
```

The same holds after an `if`, `match`, block or loop whose body contains such a
call: the static is unknown afterwards, and unknown at the head of every loop
iteration. An `extern fn` is assumed to write every `extern static`, since
the host code behind it can. Before this rule, a static array kept the
contents the caller had written even when a callee wrote it (issue #57), and
a scalar static kept its value the same way.

## Array elements in contracts

A slice parameter `a: &[T]` can be read with `a[index]`, and a mutable
slice parameter `a: &mut [T]` can also be written with
`a[index] = v;`. `len(a)` names its symbolic length in bodies and
contracts. A fixed `[T; N]` argument binds that length to `N` at the call
(a `&mut [T]` parameter needs a `&mut` argument); a forwarded slice keeps
its caller's length. Reads and writes must prove `0 <= index < len(a)`:
an unbounded symbolic index, `a[len(a)]`, or `a[-1]` fails with an
out-of-bounds error. `len(x)` requires an array or slice binding name.
Slices are parameter-only; stored slices and `a[lo..hi]` slicing
expressions are rejected (issues #339 phase 1, #350).

Over a `Box<[T]>` parameter, `len(b)` is its actual length and `box_ok(b)`
reports allocation success, in bodies and in `requires`/`ensures`. A
`requires box_ok(b)` callee only accepts a `box_ok`-guarded owner: a fresh
owner from a Box-returning call carries no success fact, so the unguarded
call fails closed (`tests/contracts/box/box_contract_*.curlee`).

A contract can read an element of a static array or of a `&[T; N]` /
`&mut [T; N]` parameter with `name[index]`:

```curlee
static level: [Int; 4] = [0; 4];

fn bump(i: Int) -> Unit
  [ requires 0 <= i && i < 4;
    requires level[i] < 100;
    ensures level[i] == old(level[i]) + 1; ]
{
  level[i] = level[i] + 1;
  return;
}
```

Reads are allowed in `requires`, `ensures` and loop `invariant` /
`decreases`. They are not allowed in `fuel` bounds, in `where` refinements or
in `ghost let`, and only arrays can be indexed: a scalar static still cannot
appear in a contract, and the elements of an array of structs cannot be read.

An `ingest(...)`-initialised `static` array is immutable (element stores,
`&mut` passing, and whole-array reassignment are all rejected), so the
verifier treats its payload as constant data (issue #312). A read at a
constant index carries the exact ingested value, which is what makes a
contract such as `ensures result == w[0]` provable; a read at a variable
index carries only the payload's range. This is necessary but not sufficient
for a verified weighted sum: `Σ wᵢ·xᵢ` stays a symbolic weight-times-state
product unless the sum is unrolled with literal weights.

`index` is any integer expression over the parameters and other reads. It is
proved to lie in `0..N-1` wherever the read is evaluated, and a read that
cannot be shown in bounds is an error:

- in `a && b`, `b` is evaluated only where `a` holds, so `0 <= i && i < 4 &&
  level[i] > 0` is accepted;
- in `a || b`, `b` is evaluated only where `a` is false, so `i < 0 || i >= 4 ||
  level[i] > 0` is accepted;
- a `requires` may rely on the `requires` clauses before it;
- an `ensures` may rely on everything the verifier knows at the `return`.

### What a clause refers to

- In `requires`, a static or parameter array is its contents at entry. At a
  call, the verifier proves the callee's `requires` in the caller's current
  state, with each array parameter bound to the array passed for it.
- In `ensures`, it is the contents when the function returns. `old(e)` is
  `e` evaluated in the state at entry; it is allowed only in `ensures`.
  Parameters cannot be assigned, so it matters for arrays (and for a
  module-level scalar, see "Limits" below). After a call, the caller may rely
  on the callee's `ensures`, with `old` meaning the state just before the
  call and the statics and `&mut` arrays the callee may
  write unknown apart from what the `ensures` says.
- A parameter with the same name as a static hides it, as in the body.
- If a caller has a local with the same name as a static, a callee's clause
  about that static cannot be evaluated there and is reported.

## Typestate predicates

A `state` declaration makes `File<Open>` and `File<Closed>` distinct types
(issue #263). Calling a function that takes `Base<S1>` and returns `Base<S2>`
(same base, different states) moves the argument binding from `S1` to `S2` for
the rest of the caller's scope; use in the wrong state is a compile-time error
caught before verification.

```curlee
state File { Open, Closed }

extern fn read(f: File<Open>) -> Int
  [ requires state(f) == Open;
    ensures result >= 0; ]
```

`state(f)` names the compile-time tracked state of a stateful value:
`requires state(f) == Open;` holds when `f` enters in `Open`, and
`ensures state(f) == Closed;` holds after a declared transition into `Closed`
(including `state(result)` for the returned value). The two sides of
`==`/`!=` are the `state(...)` call and a bare state literal. These predicates
never reach the solver: they are discharged against the flow-sensitive state
table at function entries, call sites, and returns, and a contradiction is a
hard error. Anything else shaped like a state comparison (a non-variable
argument or an unknown state) fails closed. State-tracked values erase to
opaque handle structs in freestanding C and have no VM runtime representation.

### One array under two names

A static passed to a call by reference is the same array as the static the
callee names, but the verifier reasons about the two as unrelated. A call is
therefore rejected when

- the static is passed by `&mut` to a function that names it in its body,
  its contract or a function it calls; or
- the static is passed by `&` to a function that writes it, in its body or in
  a function it calls.

Passing a static by `&` to a function that only reads it is accepted.

A local array that has the name of a static hides it for the rest of its
scope. If the function's contract names that static, or the static has an
invariant and the function may write it, the local is rejected: the contract
and the invariant would otherwise be checked against the local.

### `ensures` on functions that return `Unit`

A function that returns `Unit` has no `result`, but its `ensures` clauses
describe the state it leaves behind. They are proved at every `return;` and
at the end of the body. Before, they were not checked at all.

### Values the verifier knows for an element

A read of an element has the same known range as a read in the body: the
width of `U8`, `U16` and `U32` elements, the value range of an ingested
array, and the exact value of a `const` array at a constant index.

## Struct fields in contracts

A contract can read a scalar field of a struct value with `p.x`:

```curlee
struct P {
  x: Int;
}

fn f(p: P) -> Int
  [ requires p.x > 0;
    ensures result == p.x + 1; ]
{
  return p.x + 1;
}
```

The base must be a plain name: a struct-typed parameter, or `result`
when the function's return type is a struct. (A struct `let` whose
initializer is a struct literal or another tracked name is traced the
same way in the body, and when such a local is passed as an argument
its traced fields are what discharge the callee's `requires`.) The field must be `Int` or `Bool`; each field
is one solver symbol, lowered exactly like a scalar variable, so the
usual predicate rules (linear arithmetic, Boolean connectives) apply
unchanged. `old(p.x)` names the parameter's field value at entry (parameters
cannot be assigned, so it is the same symbol), and a
`where` refinement may name scalar fields (`p: P where p.x > 0`) and
is assumed in the body like a scalar parameter's refinement.

At a call, the argument's traced field values are bound to the
callee's parameter fields: a struct literal argument contributes its
field expressions, a tracked local contributes its fields, and an
untraceable argument contributes fresh unconstrained symbols, so a
`requires` on it is reported unproven rather than assumed. A callee's
field `ensures` is then inherited by the caller. The exception is a
struct-returning callee: its `ensures` (over `result.x`) is checked in
its own body, but not inherited at call sites, because the caller has
no traced fields for the returned value.

Everything outside that shape fails closed with a diagnostic, never a
silent proof:

- a nested projection (`p.inner.x`) or a struct-typed field itself
  (`p.inner`), since there is no term for a whole struct value, so a
  predicate mentioning one (`p == p`, a whole-struct `where`) fails
  the same way;
- an enum payload (`e.value` on an enum) and an array-of-structs
  element field (`ps[0].x`);
- an unsigned (`U8`–`U64`) field (scalar unsigned parameters are
  likewise opaque in contracts) and a `Float` (`F32`/`F64`) field,
  whose error carrier covers scalar bindings only;
- a field of a struct the verifier cannot trace, such as a call
  result (`let q: P = g();` leaves `q.x` unreadable in contracts).

Struct mutation framing is not modeled. There is no plain field
assignment (`q.x = v` exists only for array elements); a whole-struct
reassignment `q = P{ ... };` is retracked only when the new value is a
literal or a tracked name, and any other reassignment makes the
binding untracked, so later field reads fail closed instead of using
stale field facts.

## `forall`

`forall v in lo..hi: body` holds when `body` holds for every integer `v` with
`lo <= v < hi`. The range is half-open, as in `for (i in a..b)`. `v` is
visible only in `body`, which extends as far to the right as it can; an empty
range makes the clause true. `lo` and `hi` are integer expressions over the
names in scope where the clause is written. Reads of `a[...]` inside `body`
are checked in bounds for every `v` in the range.

```curlee
fn zero_all() -> Unit
  [ ensures forall i in 0..4: level[i] == 0; ]
```

`forall` can be used in `requires`, `ensures` and loop `invariant`. The
verifier proves it with a quantified formula in Z3; if the solver cannot
decide a clause it reports "solver returned unknown" and the clause is not
accepted. There is no `exists`.

## Static invariants

A static array can declare what is always true of its contents:

```curlee
static level: [Int; 4] = [0; 4]
  invariant forall i in 0..4: 0 <= level[i] && level[i] <= 100;
```

Several `invariant` clauses may follow the initializer. Each is an ordinary
predicate. It may read only the array it belongs to (`level[i]`, not another
static), and it usually starts with `forall`, since the array has no single
value. Only arrays of `Int` or unsigned elements can declare one.

### What the verifier proves

For every invariant of a static `a`:

1. **Initial value.** The initializer satisfies it. `[v; N]`, a list literal
   and an `ingest(...)` array are supported; for an ingested array only its
   value range is known.
2. **Every writer.** A function that may write `a`, directly or through the
   functions it calls, proves the invariant at every `return` and where its
   body ends. The invariant may be false in between:

   ```curlee
   fn set() -> Unit {
     level[0] = 500;   // false here
     level[0] = 50;
     return;           // proved here
   }
   ```

3. **Loops.** A loop whose body may write `a`, directly or through a call,
   keeps the invariant like one of its own: it must hold when the loop is
   entered, after every iteration and at every `continue`, and at every
   `break`. This holds for `for` loops and for a `while` without a contract,
   which is checked as a loop with a contract that names only these
   invariants.
4. **Calls.** A function that touches `a` (names it, or calls a function that
   does, or has `a` in the contract of a function it calls) assumes the
   invariant when it starts, so every caller proves it before the call. Passing
   `a` by `&mut` is an error, because the callee could write anything to it;
   passing it by `&` is allowed.

### What it lets the verifier assume

- On entry to a function that touches `a`, the invariant holds.
- After a call to a function that may write `a`, the invariant holds for what
  the call left behind, in addition to what the callee's `ensures` says.
- Inside a loop that writes `a`, at the head of every iteration and after the
  loop.

Statics that no function names cost nothing.

### `extern static`

An `extern static` may declare an invariant. It is a trusted annotation of
what the host code keeps true: it is assumed like any other invariant and
after a call to an `extern fn` (which is taken to write every `extern static`),
but the initializer is not checked, because the host sets the array before
Curlee runs. Curlee code that writes the array must still keep the invariant.

### Limits

- Scalar statics cannot declare an invariant, and cannot appear in a contract.
  A function's own `ensures` may name one (its value at the return, and its
  value at entry inside `old`), but the verifier then rejects every call to
  the function, because a caller cannot rely on module-level scalars.
- Raw memory writes (`phys`, `port_out`, and stores through an `addr_of`
  address) are not tracked: they are trusted not to change a static that has
  an invariant.
- A local or parameter with the same name as a static hides it, and the
  invariant does not apply to the local.
- `old` cannot be used in an invariant.
- The verifier does not check the body of a function whose parameter or
  return types it does not support (a clause-free `String` function, for
  example; contracted `String` functions are checked for equality/`len()`
  contracts only). Such a function may not write a static that has an invariant: that is an error at
  the function.

## `modifies`

A `modifies` clause lists the module-level statics a function may write:

```curlee
static level: [Int; 4] = [0; 4];
static log: [Int; 8] = [0; 8];

fn bump(i: Int) -> Unit
  [ requires 0 <= i && i < 4;
    modifies level; ]
{
  level[i] = level[i] + 1;
  return;
}
```

The names are separated by commas. `modifies;` lists none, and a function has
at most one clause. Each name must be a static that can be written: a
parameter, a function, a `const` array or a name that does not exist is an
error.

The verifier checks the clause against the body. The function may write a
static only if it is listed, and that includes writing an element, passing
the static by `&mut`, and calling a function that may write it (using that
function's own `modifies` clause when it has one). Each write that is not
listed is reported at the assignment or the call:

```
error: 'f' writes 'log', which its 'modifies' clause does not list
error: 'f' calls 'g', which may write 'log', and its 'modifies' clause does not list it
```

At a call, the caller treats every static the callee does not list as
unchanged, and forgets only the ones it lists (see "What a call does to
module-level statics"). Without a clause, the callee's writes are the ones
the verifier finds in its body, so the clause adds the check, not the
precision, for a function defined in the program.

The clause matters most on an `extern fn`, whose body the verifier cannot
see. Without one, an `extern fn` is assumed to write every `extern static`.
With one, it is a trusted statement of what the host code writes, and it may
list only `extern static`s:

```curlee
extern static ticks: [Int; 4] = [0; 4];
extern fn host_tick() -> Unit [ modifies ticks; ];
```

Entries may also be physical byte ranges (issue #341):
`modifies phys[0x1000..0x1100]` (or `phys[0x1000..0x1000+256]`, a base plus
a length) covers constant-address `phys` writes whose whole access fits
inside one listed range. A typed `handle.write(v)` counts when the handle
is `phys<T>(literal)` or a `let`-bound copy of one; a `phys_write_*` call
counts when its address is a literal. Anything else (a runtime base, a
rebound handle, or arithmetic on an address) is an unknown write and fails
the check, as does a write no listed range covers. The same covering rule
applies through calls: a caller must list a range covering every range its
callees may write. An `extern fn` without a clause may write anywhere, so a
caller with a clause cannot cover that call.

Ranges frame only the check, not values: physical memory contents stay
opaque (reads are trusted inputs, as before), and the verifier keeps no
physical state across a call. What the ranges buy is selectivity: an
`extern fn` that lists only physical ranges is trusted to write no statics,
so facts about unlisted statics survive the call:

```curlee
extern fn host_tick() -> Unit [ modifies phys[0x3000..0x3100]; ];
```

### Runtime-address device writes (issue #394)

A direct `phys_write_*` (or `handle.write`) whose address is not a
compile-time constant is always an unknown write: no listed range, not
even the whole address space, can cover it, and the check fails closed.
That rule does not change. The intended pattern for a device write whose
address is only known at run time (a discovered MMIO base, a DMA offset)
is to put the write behind an `extern fn` that declares the window it
may touch, and to call it from checked code that lists a covering
window:

```curlee
extern fn host_mmio_write32(addr: Int, val: Int) -> Unit
  [ requires addr >= 4275044352 && addr < 4275048448;
    modifies phys[0xFED00000..0xFED01000]; ];

fn driver(pm: cap phys.mem, base: Int) -> Unit
  [ requires base >= 4275044352 && base < 4275048448;
    modifies phys[0xFED00000..0xFED01000]; ]
{
  host_mmio_write32(base, 1);
  return;
}
```

The two clauses do different work. `modifies phys[START..END]` frames
the call: a caller with a clause must list a range covering the
`extern`'s whole window, so a missing or mismatched window fails at the
call site, and an `extern fn` with no clause at all may write anywhere
and likewise cannot be covered. Framing alone does not prove the
runtime address value is inside the window; the `requires` bound on the
`extern` does that, because every caller must prove it for the address
it passes (write the bounds in decimal: contract predicates do not take
hex literals). Declare both. Without the `requires`, the address value
is trusted, exactly like the `extern` body itself.

Trust is explicit, not silent: checking prints an `extern boundary`
note and a trust-manifest entry (`extern fn host_mmio_write32 ...:
contract assumed, not verified`) for the declaration. That entry means
the host implementation is assumed to write only inside its declared
window and to honor its `requires`/`ensures`; the verifier does not
prove the host body. Review the window like any other trust boundary
(see the assurance registry): keep it as narrow as the device allows,
and audit the host code behind it. Golden tests for the accepted and
rejected shapes live in `tests/contracts/modifies/phys_extern_window_*`.

Like other contract clauses, `modifies` is erased from the compiled program.

## `strict_overflow`

A `strict_overflow;` marker makes every executed `Int` expression in
the function body (`+`, `-`, `*`, `/`, `%`, unary `-`, and `<<`,
including conditions, indices, arguments, and return values) prove
it stays in the 64-bit range. A left shift proves it is lossless
(shifting the result back recovers the operand). Right shifts and
the other bitwise operators cannot leave the range, so they carry
no obligation. An unprovable operation is an error:

```
error: possible integer overflow in 'strict_overflow' function
```

Without the marker, contract integers are unbounded and runtime
arithmetic wraps; do not rely on an accepted proof involving overflow.
The marker is also a contract for signature purposes: it is rejected
on signatures outside the verification model, and a strict ghost
function is never expanded into callers. Like other contract clauses,
it is erased from the compiled program.

`curlee check --strict-overflow=warn` checks every function as if
marked and reports each operation whose overflow cannot be disproved
(one `possible integer overflow relies on unbounded arithmetic`
warning per span) without failing; `--strict-overflow=error` fails
the check on the same report. Marked functions keep the hard error
in every mode, and omitting the flag leaves the default gate
byte-identical.

## Right shifts

`x >> k`, where `k` is a constant from 0 to 62, is checked as `floor(x / 2^k)`,
in bodies and in contracts alike. It rounds towards negative infinity, as an
arithmetic shift does, and it is exact for every value that fits a 64-bit
`Int`. Before this rule the shift went through Z3's bit-vector conversion,
and `check` of a large program with `acc >> 32` in a contract ran for minutes
(issue curlee-retro#64).

Every other bit operation (`&`, `|`, `^`, `<<`, `~`, a right shift by a
variable amount or by 63 or more) still uses the 64-bit bit-vector model. That
model is exact, but it is much slower for the solver than integer
arithmetic, and how long it takes can depend on the rest of the program. If
`check` is slow on a function that uses them in a contract, write the same
thing with `/` and `%` by a constant power of two.
