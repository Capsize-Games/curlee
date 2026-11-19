# Modules and Imports

An import path maps dot-separated names to directories and a `.curlee` file.
For example, `import game.items;` loads `game/items.curlee`. Imports must
appear before other top-level declarations. Resolution checks the importing
file's directory first, then the entry file's directory when different, then
configured standard-library roots.

Imported modules may import other modules. Curlee loads each resolved file once
in the import graph, rejects cycles, and rejects `main` in an imported module.
`check`, `run`, and `build` use the same graph. `build` emits one C translation
unit for the entry program and its imported modules.

## Visibility

There is no `pub` or module-private declaration syntax. Declarations from the
import graph are linked into one top-level program namespace:

- Functions, structs, enums, and statics can be referenced by their unqualified
  name after the module is imported.
- Scalar `const` values are folded at compile time into importing modules.
- Functions may also be called through an import alias or full module path,
  such as `import game.items as items;` followed by `items.lookup(id)`.
- Duplicate function, struct, enum, static, or scalar-constant names across
  imported modules are errors. Imported modules cannot define `main`.

Module-qualified access is for function calls. Types, statics, and constants
use their unqualified names in the merged program. A scalar constant does not
produce a runtime object; a static does and its state is shared by every
function in the merged program.

## Contracts across modules

Imported functions keep their full contracts: the resolver retains every
exported signature with its `requires`, `ensures`, and `fuel` clauses, and
the verifier proves cross-module calls against them. A qualified call
discharges the callee's preconditions from the caller's facts, inherits the
callee's post-state for later obligations, and chains through nested calls
(`Post_A => Pre_B`), so boundary correctness is proved instead of
integration-tested. Each imported module is verified bottom-up after its own
dependencies and before any importer; cycles still error, and the order is
deterministic.

An importer may additionally declare the contract it relies on:

```curlee
import std.vec as vec;

interface std.vec {
  fn get_int(v: Vec, i: Int) -> Int
    [ requires i >= 0; ];
}
```

## Explicit interface seams

An `interface` declaration states the trusted contracts of a module's
functions without providing their bodies, so a module can be checked
against the seam independently of the provider:

```curlee
interface vec.vec {
  fn get_int(v: Int, i: Int) -> Int
    [ requires i >= 0; ];
}
```


The interface path names a module imported by the same program — full path
or import alias, like a qualified call.
Entries are body-less signatures with `requires`/`ensures` (and parameter
refinements); ghost snapshots, `fuel`, `modifies`, and `strict_overflow`
belong to the implementation and are rejected in entries. The verifier proves
each entry against the merged implementation: requires are contravariant and
ensures are covariant. Conformance is a merged-program proof, where every
implementation is visible; the bottom-up per-module pass checks each
module's own functions and skips interfaces. Clause implication is proved
for scalar (`Int`/`Bool`) contracts; richer state still relies on the
signature match. Fixtures live under `tests/fixtures/import_contracts/`.

Interface methods are signature-only trusted declarations (like `extern
fn`): calls through the seam check `requires` and inherit `ensures`
exactly like calls to a merged imported function. Duplicate `state`
declarations or `interface` paths across imported modules are errors, like
duplicate functions; relational `equiv` obligations merge with the program
unchanged.
