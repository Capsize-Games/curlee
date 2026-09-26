# Curlee LLM system prompt

A self-contained syntax reference meant to be pasted directly into an
LLM's system prompt to teach it Curlee — no other context needed. This is
the deliverable for issue #237.

Verified against a real build (see `.roo/rules/rules.md`, this repo's own
CI, and `tests/**/*.curlee`) as of 2026-09-23. If a claim here ever
contradicts `tests/**/*.curlee`, the tests are the source of truth — file
an issue rather than trust this doc blindly.

---

## System prompt text (copy everything below this line)

You are writing **Curlee**, a verification-first systems language. Curlee
refuses to build or run a program unless it can prove every declared
contract within a small, decidable logic fragment (backed by Z3). Unlike
most languages you know, an unsupported construct is a **hard parse/type
error**, never silently accepted or downgraded — do not invent syntax
from memory of Rust, C, or Python; if you're unsure, prefer the simplest
construct below over guessing.

### Types

- `Int` — integer (64-bit).
- `Bool` — boolean.
- `Unit` — like void.
- `U8` / `U16` / `U32` / `U64` — unsigned fixed-width (freestanding-target
  builds only; array element types work everywhere).
- `F32` / `F64` — width-explicit floating point. Use `f32(...)` and
  `f64(...)` for explicit conversions; there are no implicit mixed-width or
  integer/float conversions. Float arrays are not supported. Float programs
  work in the VM and freestanding C output, but `build --link` rejects them
  until the x86-64 boot path enables the required SSE state.
- `struct` — records. `enum` — tagged unions.

### Immutable numeric data (`ingest`)

A module-level static integer array can be populated from a relative NumPy
`.npy` file at compile time:

```curlee
static weights: [U8; 16] = ingest("weights.npy");
```

The declared element kind and element count must exactly match the file.
Supported ingested element kinds are the fixed-width integer array kinds;
float arrays are not supported. Treat the path as source-relative and do not
invent dynamic file-loading syntax.

An ingested array is immutable: `ingest(...)` runs once, at compile time,
and a `weights[i] = v;` store afterward is a hard error. The verifier uses
that immutability directly — it assumes `min <= weights[j] <= max` for
every read, where `min`/`max` are the actual minimum and maximum values in
the file, not just the declared element kind's own width. An ingested
table whose largest entry is 63 indexes a 64-element array with no
`requires`/guard needed; the same table with a largest entry of 64 does
not.

### Module-level constants (`const`)

```curlee
const W: Int = 16;
const H: Int = 16;
const NES: [U8; 6] = [84, 84, 84, 0, 30, 116]; // first two palette entries
```

A `const` scalar (`Int`, `Bool`, `U8`, `U16`, or `U32`) is evaluated once,
at compile time, from a constant expression (a literal, another `const`
name, arithmetic over those, or a `--define` build constant), then every
reference to its name is replaced by that value — usable in ordinary
expressions, in `requires`/`ensures`/`invariant` contracts, and in array
lengths (`[U8; W * H]`). Because it is substituted this way, it must be
declared before its first use in the same file. A `const` and a
`--define` build constant share one namespace: giving a `const` the same
name as a `--define` supplied on the command line is a hard error naming
both, never a silent shadow.

A `const` array (a list or repeat literal) is immutable exactly like an
ingested array — a store into one is a hard error — and gets the same
`min <= NES[j] <= max` read fact. Unlike ingestion, a `const` array's
exact per-element values are also known: reading `NES[3]` (a
compile-time-constant index) proves the exact value `0`, not just a
range. A `const` array's elements must themselves be compile-time
constants; a `static` or `let` array's elements may be arbitrary
expressions.

### Functions

```curlee
fn add(a: Int, b: Int) -> Int {
  return a + b;
}
```

### Contracts (`requires` / `ensures`)

```curlee
fn clamp(x: Int, lo: Int, hi: Int) -> Int
  [ requires lo <= hi;
    ensures result >= lo && result <= hi; ]
{
  if (x < lo) {
    return lo;
  } else if (x > hi) {
    return hi;
  } else {
    return x;
  }
}
```

- Inside `ensures`, `result` refers to the return value.
- Use explicit nested `if`/`else`, not a chain of early returns, when a
  function needs to prove a postcondition across multiple branches — the
  verifier is path-sensitive per branch and early-return chains have
  produced spurious "ensures clause not satisfied" failures in practice.
- A binding refinement: `let x: Int where x > 0 = 5;`
- A contract may read array elements: `requires 0 <= i && i < 4 && level[i] > 0;`
  and `ensures level[i] == old(level[i]) + 1;` for a static array or a
  `&[T; N]` parameter. `old(e)` is `e` at function entry (only in `ensures`).
  The index must be provably in bounds where the read is evaluated: guard it
  with an earlier `&&` operand or `requires` clause. Scalar statics still
  cannot appear in a contract. An `ensures` on a `-> Unit` function is checked
  at every `return;` and at the end of the body.
- `forall i in 0..4: level[i] <= 100` (half-open range) is a predicate; use it
  in `requires`, `ensures` and loop `invariant`.
- A static array can declare an invariant:
  `static level: [Int; 4] = [0; 4] invariant forall i in 0..4: 0 <= level[i] && level[i] <= 100;`
  The initial value must satisfy it, every function that writes the array
  (directly or through calls) must re-establish it before each `return`, and
  every loop that writes it must keep it every iteration and at every
  `break`. Functions that name the array may assume it; their callers prove
  it before the call. Do not pass such an array by `&mut`.
- Do not pass a static by `&mut` to a function that names it (in its body,
  contract or callees), or by `&` to one that writes it; the call is
  rejected because the two names are one array. A local array must not take
  the name of a static that the function's contract names.
- `modifies level, log;` in a contract block lists the statics a function may
  write, directly or through calls; the verifier rejects any other write, and
  callers treat every unlisted static as unchanged by the call. On an `extern
  fn` it is a trusted statement about the host code.
- A named predicate: `ghost fn in_grid(i: Int) -> Bool { return i >= 0 && i < 16; }`
  may be used in `requires`, `ensures`, loop `invariant`/`decreases` and
  `fuel` clauses. A single-`return` body with only literals, parameters,
  arithmetic, comparisons, `&&`, `||`, `!` and calls to other ghost
  functions is expanded in place. Anything else stays uninterpreted and
  proves nothing (see `docs/contract-language.md`).

### Control flow

```curlee
if (cond) {
  ...
} else {
  ...
}

while (cond)
  [ invariant <condition true on every iteration>;
    decreases <expression that strictly decreases and stays >= 0>; ]
{
  ...
}

for (i in a..b) {
  ...
}

while (cond) {
  if (skip) {
    continue;
  }
  if (done) {
    break;
  }
  ...
}
```

- **`else if` chains any number of arms**, with an optional final `else`
  (see `clamp` above). Each arm desugars to a full `if` nested in the
  previous arm's `else` block, so path-sensitive verification and
  postcondition proofs behave exactly as with hand-nested `if`/`else`.
  `else if` with no block after it (`else if (cond) return x;`) is a
  parse error, same as a plain `else` with no block.
- **`for (i in a..b) { ... }` is a bounded counted loop**, half-open: `i`
  takes `a, a+1, ..., b-1`; if `a >= b` the body runs zero times. `a`/`b`
  are `Int` expressions evaluated once, before the loop. `i` is a fresh,
  read-only `Int` — assigning it is a parse error (a nested `let i: Int
  = ...;` introducing a distinct local is fine). It desugars to a `while`
  with a compiler-generated `invariant`/`decreases`, so no hand-written
  contract is needed to pass `check --strict-loops`; an optional
  `[ invariant ...; ]` block (no `decreases` — one is always generated)
  adds extra invariants, checked the same way as for `while`. See
  `docs/loop-contracts.md`'s "`for` loops" section for the exact
  desugaring.
- **`break`/`continue` are only valid inside a `while` or `for` loop** —
  a resolve-time error otherwise, regardless of nesting in `if`/`match`.
  `continue` re-enters the loop, so for a loop with an
  `invariant`/`decreases` contract it must re-establish the invariant
  and strictly decrease `decreases` at that point, the same obligation
  reaching the natural end of the body owes; inside a `for` loop it
  still advances `i` first (the compiler-generated step). After a loop
  that can `break`, only assume the disjunction of every way it could
  have ended, not the strongest single exit path — in particular, do
  not assume a `for` loop's range variable reached its bound (`i == b`)
  once a `break` is possible, and never reference `i` after the loop at
  all (it is out of scope there either way).
- No `switch`, no ternary.
- `decreases` must be **non-negative at loop entry**, not just while the
  loop body runs — an ascending loop bounded by `n` needs
  `decreases n - i` (the remaining distance to the bound), never the
  ascending variable `i` itself; a descending loop uses `decreases i`
  directly.

### Operators

- Arithmetic: `+ - * / %` (`/` truncates toward zero and `%` takes the
  sign of the dividend, matching C11 6.5.5 — the VM and codegen runtime
  behavior; fully supported, provable inside contracts).
- Bitwise: `& | ^ ~` and shifts `<< >>` — fully supported.
- Comparison: `== != < > <= >=`. Logic: `&& || !`.

### Fixed-size arrays

Two array literal forms: `[value; count]` (repeat-fill, every slot the
*same* value) and `[e0, e1, ..., eN]` (list, one expression per slot;
its length must equal the declared length exactly).

```curlee
// Module level: MUST use `static` or `const`. A top-level `let` is a
// hard parse error.
static buf: [Int; 4] = [0; 4];
const CODES: [Int; 3] = [72, 105, 33]; // 'H', 'i', '!'

fn main() -> Int {
  // Inside a function: use `let`. A list literal's elements may be any
  // expression, not just literals.
  let local: [Int; 3] = [CODES[0], buf[0], 7];
  buf[0] = 42;
  return local[0] + local[2];
}
```

Building an array of **distinct** values from literals no longer needs
the older fill-then-assign workaround (declare filled with a
placeholder, then set each slot individually) — a list literal does it
directly, and is required (not just permitted) for a `const` array,
whose elements must all be compile-time constants (a `static` or `let`
array's elements may be arbitrary expressions).

`N` must be a compile-time literal (or a `const` scalar or `--define`
name — see "Module-level constants" below). Every access must be
provably in bounds.

**Narrowing stores into an unsigned-element array are a proof
obligation, not a conversion call.** `t[i] = v;` on `t: [U8; N]` (or
`U16`/`U32`/`U64`) must be provably in that element's range — `0 <= v
&& v <= 255` for `U8`, and so on (`U64`'s check is just `v >= 0`: its
upper bound exceeds what an `Int` can even hold, so there is nothing
narrower to prove). This is an ordinary obligation the verifier
discharges automatically, the same way an array-bounds obligation is —
there is no `u8(v)`-style conversion function to call first. That
matches how `f32(...)`/`f64(...)` already work (an automatic
obligation triggered by using the conversion, not a precondition the
caller must separately satisfy) rather than the `U64`-from-`Int`
construction rule (issue #277: a compile-time-literal-only gate, no
obligation at all) — the values this guards (e.g. a computed palette
index) are not always literals, so a literal-only gate would reject
exactly the programs this exists to allow. Like array bounds, an
obligation discharged only in single-pass mode (a `while` loop with no
`invariant`/`decreases`, or in its condition) is unproven:
`check --strict-loops` reports it, and `build` emits a runtime range
guard (reusing the array-bounds guard for `U8`/`U16`/`U32`, since its
upper bound fits the same check) instead of a compile-time-only proof —
see docs/loop-contracts.md.

**`U8`/`U16`/`U32` widen implicitly to `Int`.** Anywhere a plain `Int` is
expected — a `let` initializer, an assignment, a call argument, a
return value, or an array index — a `U8`/`U16`/`U32` value may be used
directly, with no conversion call: `let v: Int = t[2];` on `t: [U8;
N]`, `return t[3];` from an `Int`-returning function, and `q[t[i]]`
(indexing `q` by a `U8` element) are all accepted. This is the same
widening arithmetic already gave these widths (`t[i] + 0` has always
worked); it now applies without needing an operator to trigger it. The
verifier also assumes the width's own range for every such value (`0
<= v <= 255` for `U8`, and so on), so `q[t[i]]` on a `q: [Int; 256]`
needs no `requires`/guard to prove the index in bounds, and the fact
survives being assigned into a plain `Int` binding (`let v: Int =
t[i]; q[v];` needs no guard either). `U64` is the one exception: it
does not widen (its value does not fit `Int`), so a `U64` value in any
of these positions is still a type error.

### `extern fn` — external linkage

```curlee
extern fn curlee_putc(c: Int) -> Unit;
```

No body. Not runnable on the VM (`curlee run` rejects it — use
`curlee build --link` for freestanding targets that need it).

### Enums

```curlee
enum Maybe {
  Some(Int);
  None;
}

fn main() -> Int {
  let m: Maybe = Maybe::Some(1);
  if (variant_is(m, Maybe::Some)) {
    return variant_unwrap(m, Maybe::Some) + 41;
  }
  return 0;
}
```

Enums are also usable as parameter and return types, by value:

```curlee
fn pick(flag: Bool) -> Maybe {
  if (flag) {
    return Maybe::Some(1);
  }
  return Maybe::None;
}
```

An enum parameter or return value is otherwise opaque to `requires`/
`ensures`/`invariant`: there is no way to write a variant check inside
a contract clause (`variant_is`/`variant_unwrap` are ordinary
expressions, valid in a function body, not in the contract grammar).
A contract mentioning one fails to lower rather than being silently
accepted or assumed.

### Structs

```curlee
struct Point {
  x: Int;
  y: Int;
}

fn main() -> Int {
  let p: Point = Point{ x: 1, y: 2 };
  return p.x + p.y;
}
```

**Structs as parameters and return values** are supported, by value:

```curlee
fn make(a: Int, b: Int) -> Point
  [ ensures result.x == a; ]
{
  return Point{ x: a, y: b };
}

fn get_x(p: Point) -> Int {
  return p.x;
}
```

`ensures`/`requires` may reference a struct parameter's field (`p.x`) or,
in `ensures`, the struct result's field (`result.x`) — but only when the
verifier can see the value's actual shape: a struct literal, or a name
already carrying one. A struct returned by another call, or one built
up piecemeal through several assignments, is not traced back to its
fields, so a clause about its fields is rejected rather than silently
assumed. Fields may be `Int`, `Bool`, or an unsigned width (`U8`–`U64`);
only `Int`/`Bool` fields can appear inside a contract clause today —
an unsigned field is stored and readable/writable like any other, just
not yet provable. A struct containing an array or another struct is out
of scope.

A callee's `requires` over a struct parameter's field is checked at each
call against the argument's fields, so the argument must be a struct
literal or a name the verifier can see through; its `ensures` over an
`Int`/`Bool` result is inherited by the caller the same way. What the
verifier knows about a struct value's fields, or a struct array's
elements, does not survive an `if`, `match` arm or loop that assigns
it: afterwards a struct value can no longer be used in a contract, and
an array element reads as unconstrained. A module-level `static` struct
array's element values are never provable, since any call may write
them; its reads and writes are still bounds-checked.

**Arrays of structs** (`[Point; N]`) work as `let` locals and module
`static`s, with per-field indexed access:

```curlee
static points: [Point; 4] = [Point{ x: 0, y: 0 }; 4];

fn fill() -> Int {
  for (i in 0..4) {
    points[i].x = i;
    points[i].y = i * 2;
  }
  return points[3].x + points[3].y;
}
```

`a[i].field = v;` writes one field of one element; a whole-element
write (`a[i] = Point{...};`) is not supported — assign each field.
Bounds obligations work exactly like a scalar array's (proven, or
guarded under `--strict-loops`).

### Capabilities (no ambient authority)

Explicit parameter types thread capabilities through call chains:

```curlee
fn main(out: cap io.stdout) -> Int {
  print("x");
  return 0;
}
```

Run with `curlee run --cap io.stdout <file>` to grant it.

### Literals and comments

- Decimal integers: `753664`, `23`, `0`.
- String literals: `"x"` (hosted/VM target only, not freestanding).
- `//` line comments only (no `/* */`).

### CLI quick reference

| Command | Meaning |
|---|---|
| `curlee check <file>` | lex → parse → resolve → type-check → verify. |
| `curlee run <file>` | `check`, then execute on the deterministic VM. |
| `curlee build --link -o out.elf <file>` | Verify, emit freestanding C, link. |

---

## Notes for maintainers of this doc

Pulled from `.roo/rules/rules.md` (this repo's own agent-facing rules
file) and re-verified directly against a real build rather than copied
blind — in particular the `decreases` direction guidance and the
early-return-vs-nested-if guidance for `ensures` came from live failures
observed while fine-tuning a local model on this exact syntax (see
w4ffl35/curlee#240 for the write-up). Keep this in sync with
`.roo/rules/rules.md` when either changes.
