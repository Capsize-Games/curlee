# Curlee Packages (Local Source Packages)

A package is a plain directory with a `curlee.package` manifest and
`.curlee` module files. This is the v1.8 local slice: no network
fetching, no publisher identity, no signing. Public distribution
stays deferred for the reasons in
[bundle distribution](bundle-distribution.md); integrity here is
content hashes, not authenticity.

## Manifest

`curlee.package` (UTF-8 text, key/value lines):

```
CURLEE_PACKAGE_V1
format_version=1
name=hello
version=1.0.0
```

- `format_version`: must be `1`.
- `name`: 1–64 chars, letters/digits plus `._-`, leading alphanumeric.
  The character set excludes `/`, so a name can never escape its
  package directory.
- `version`: strict `MAJOR.MINOR.PATCH`.

`curlee package verify <package-dir>` validates a manifest and prints
`name@version`.

## Importing

Pass package directories to the commands that check or run code:

```sh
curlee check --package <dir> [--package <dir>]... <entry.curlee>
curlee run --package <dir>... <entry.curlee>
curlee deps lock --package <dir>... <entry.curlee> <deps.lock>
curlee deps verify --package <dir>... <entry.curlee> <deps.lock>
```

Import a packaged module by name:

```curlee
import pkg.hello.greet;

fn main() -> Int {
  return pkg.hello.greet.greet();
}
```

Resolution fails closed: an unregistered package is
`package not found: '<name>'`, an invalid or traversal-shaped package
name or module path is rejected, and a module outside the package
directory is never loaded.

## Integrity (lockfile pins)

`curlee deps lock` records packaged modules as
`pkg/<name>@<version>/<module>:<fnv1a64-hash>` pins alongside the
existing entry/stdlib pins. `curlee deps verify` recomputes them, so
changing a packaged module after locking fails with
`deps verify failed: imports mismatch`. The hash detects changes; it
does not authenticate a publisher.
