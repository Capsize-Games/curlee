> Historical wiki snapshot from 2026-08-26. See [current documentation](../../README.md).

# Curlee Wiki

Curlee is a **verification-first programming language**.

Curlee’s core rule is:

> **No proof, no run.**

Curlee is designed for the “AI code era”: code should not execute unless it satisfies *declared contracts*.

## Quick start (Linux)

```bash
sudo apt-get update
sudo apt-get install -y cmake ninja-build g++ libz3-dev pkg-config

cmake --preset linux-debug
cmake --build --preset linux-debug

./build/linux-debug/curlee --help
```

## CLI overview

- `curlee lex <file.curlee>`
- `curlee parse <file.curlee>`
- `curlee check <file.curlee>`  (lex → parse → resolve → types → verify)
- `curlee run <file.curlee>`    (runs only if `check` passes)
- `curlee fmt [--check] <file>`

## Start here

- [[Getting Started]]
- [[Glossary]]
- [[Stability and Supported Fragment]]
- [[Release Checklist and Versioning]]
- [[Language Syntax]]
- [[Verification Scope]]
- [[Running Programs]]

## Reference / design docs

- [[AI Native Vision]]
- [[Syntax Principles]]
- [[Stdlib and Capabilities]]
- [[Modules and Imports]]
- [[Bundles]]
- [[Quality and Datasets]]
- [[C++23 Code Quality Standards]]
- [[Python Interop (Future)]]
- [[LSP]]
- [[LSP UX (Future)]]
- [[Ontology (Future)]]
- [[Tensor IR (Future)]]
- [[Structured Data (Future)]]
- [[Linear Types (Future)]]
