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
