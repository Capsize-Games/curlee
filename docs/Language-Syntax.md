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
value in `ensures`. A `Unit` function returns with `return;`.

Local bindings use `let name: Type = expression;`. Existing bindings can be
assigned with `name = expression;`. Module bindings use `static` for mutable
storage and `const` for compile-time constants. Fixed-size arrays use
`[T; N]`, repeat initializers `[value; N]` or element lists, and `array[index]`
for access. Module ingestion uses `ingest("path.npy")` in an array initializer.

The maintained references cover the detailed rules:

- [Modules and imports](modules.md): paths, aliases, shared declarations and
  visibility.
- [Contract language](contract-language.md): ghost functions, `old`, array
  reads, `forall`, `modifies` and static invariants.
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
