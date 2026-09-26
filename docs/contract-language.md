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
  `e` evaluated in the state at entry; it is allowed only in `ensures`, and
  since parameters cannot be assigned, it matters only for arrays. After a
  call, the caller may rely on the callee's `ensures`, with `old` meaning the
  state just before the call and the statics and `&mut` arrays the callee may
  write unknown apart from what the `ensures` says.
- A parameter with the same name as a static hides it, as in the body.
- If a caller has a local with the same name as a static, a callee's clause
  about that static cannot be evaluated there and is reported.

### `ensures` on functions that return `Unit`

A function that returns `Unit` has no `result`, but its `ensures` clauses
describe the state it leaves behind. They are proved at every `return;` and
at the end of the body. Before, they were not checked at all.

### Values the verifier knows for an element

A read of an element has the same known range as a read in the body: the
width of `U8`, `U16` and `U32` elements, the value range of an ingested
array, and the exact value of a `const` array at a constant index.
