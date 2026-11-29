# Language syntax

Curlee uses explicit types, braces and semicolons. This bounded example can
be checked and run:

```curlee
fn increment(x: Int) -> Int
  [ requires 0 <= x && x < 100;
    ensures result == x + 1; ]
{
  return x + 1;
}

fn main() -> Int {
  return increment(1);
}
```

Functions use `fn name(parameters) -> Type`. A contract block follows the
return type; each clause ends with a semicolon. `result` denotes the return
value in `ensures`. A `Unit` function returns with `return;`. An `equiv
lhs == rhs forall xs where guard;` declaration proves two functions
equivalent on every shared input; see the contract language reference.

Local bindings use `let name: Type = expression;`. Existing bindings can be
assigned with `name = expression;`. Module bindings use `static` for mutable
storage and `const` for compile-time constants. Fixed-size arrays use
`[T; N]`, repeat initializers `[value; N]` or element lists, and `array[index]`
for access. Module ingestion uses `ingest("path.npy")` in an array initializer.
A function parameter may instead borrow an array as a slice, `a: &[T]`,
or a mutable slice, `a: &mut [T]`: any fixed `[T; N]` argument coerces to
it with a matching mutability (`&mut` arguments for `&mut [T]` parameters),
the runtime length travels with the pointer, and `len(a)` yields that
length as an `Int` in bodies and contracts. Slices are parameter-only:
slice locals/statics/fields and slicing expressions (`a[lo..hi]`) are
rejected. Element reads `a[i]` — and, for `&mut [T]`, writes `a[i] = v;` —
are proved against `0 <= i < len(a)`, and the existing reference-parameter
alias rules apply (no two live `&mut` views of one array in one call).
Explicit imported-module contracts use `interface path.to.mod { ... }`
after the imports, with body-less `fn` entries carrying `requires` and
`ensures` (see [Modules and imports](modules.md)).

A single-owner heap array is `Box<[T]>` for scalar `T` in
`Int`/`U8`/`U16`/`U32`/`U64` (issue #351). `box_new::<T>(length, initial)`
allocates one; `len(b)` is its actual length, `box_ok(b)` reports
allocation success, `b[i]` reads or writes an element, and
`box_free(b)` consumes the owner:

```curlee
fn main() -> Int {
  let b: Box<[Int]> = box_new::<Int>(3, 7);
  if (box_ok(b)) {
    b[1] = 42;
    let v: Int = b[1] + b[0];
    box_free(b);
    return v;
  }
  box_free(b);
  return 0;
}
```

Assignment, initializer, argument, and return moves consume the source;
use after a move or `box_free`, double move/free, a discarded owner, a
live owner at scope end, mismatched branch joins, and ownership changes
across a loop back edge are type errors before verification. A live
owner borrows as `&b` into a `&[T]` parameter for one call. Owners
cannot be stored in structs, enums, globals, or ghost bindings, nor
cross extern boundaries; allocation, `box_free`, and owning calls must
be a whole statement, initializer, or return. Box programs run on the
VM and in freestanding C over the bounded 1 MiB / 64-slot arena (see
the [supported fragment](Stability-and-Supported-Fragment.md));
stored, nested, and extern Box remain rejected.

Typestates track compile-time object state (issue #263). `state File { Open,
Closed }` declares a state machine and its nominal type; `File<Open>` and
`File<Closed>` are distinct types. A function whose return type carries a
state while taking a stateful parameter declares a transition: calling
`close(f: File<Open>) -> File<Closed>` moves the argument into `Closed`.
Use-in-wrong-state and use-after-transition are type errors caught before
verification. Contracts can name the tracked state with `state(f)`, as in
`requires state(f) == Open;`. A `@linear` parameter must be consumed exactly
once in the body; double use and non-consumption are type errors. States are
compile-time only: the freestanding backend erases them to opaque handles,
and branch bodies do not export transitions (straight-line chains are
precise; transitions inside `if`/`while` bodies stay local to the branch).

State-tracked types use `state File { Open, Closed }`; `File<Open>` and
`File<Closed>` are distinct types, and calling a function that takes
`File<Open>` moves the argument to the return type's state (for example
`close(f: File<Open>) -> File<Closed>`). Contracts can name the current
state with `state(f)`. Exactly-once values use `@linear` parameters
(`fn consume(tok: @linear Token)`). Relational equivalence uses
`equiv new_sum == old_sum forall v: Int where v >= 0;` (straight-line
bodies only). Explicit cross-module seams use
`interface vec.vec { fn get_int(v: Int, i: Int) -> Int [ requires ...; ]; }`.
`state`, `equiv`, and `interface` are reserved words; state-tracked values
verify under `curlee check` but have no runtime representation in the MVP.

The maintained references cover the detailed rules:

- [Modules and imports](modules.md): paths, aliases, shared declarations and
  visibility.
- [Contract language](contract-language.md): ghost functions, `old`, array
  reads, `forall`, `modifies`, static invariants and `equiv` equivalence
  declarations.
- [Loop contracts](loop-contracts.md): `while`, bounded `for`, invariant and
  `decreases` clauses, `break` and `continue`.
- [Fuel contracts](fuel-contracts.md): resource bounds and cost expressions.
- [Supported fragment](Stability-and-Supported-Fragment.md): execution and
  type restrictions.
- [Few-shot examples](../examples/llm-few-shot/README.md): small programs and
  deliberately rejected examples.

The [historical syntax reference](archive/wiki-2026-08/Language-Syntax.md)
preserves the earlier wiki text. Its array and contract restrictions predate
subsequent implementations.
