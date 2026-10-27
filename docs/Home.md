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

- [Getting Started](Getting-Started.md)
- [Glossary](Glossary.md)
- [Stability and Supported Fragment](Stability-and-Supported-Fragment.md)
- [Release Checklist and Versioning](Release-Checklist-and-Versioning.md)
- [Language Syntax](Language-Syntax.md)
- [Verification Scope](Verification-Scope.md)
- [Running Programs](Running-Programs.md)

## Reference / design docs

- [AI Native Vision](AI-Native-Vision.md)
- [Syntax Principles](Syntax-Principles.md)
- [Stdlib and Capabilities](Stdlib-and-Capabilities.md)
- [Modules and Imports](Modules-and-Imports.md)
- [Bundles](Bundles.md)
- [Quality and Datasets](Quality-and-Datasets.md)
- [C++23 Code Quality Standards](C++23-Code-Quality-Standards.md)
- [Python Interop (Future)](Python-Interop-%28Future%29.md)
- [LSP](LSP.md)
- [LSP UX (Future)](LSP-UX-%28Future%29.md)
- [Ontology (Future)](Ontology-%28Future%29.md)
- [Tensor IR (Future)](Tensor-IR-%28Future%29.md)
- [Structured Data (Future)](Structured-Data-%28Future%29.md)
- [Linear Types (Future)](Linear-Types-%28Future%29.md)
