> Historical wiki snapshot (August 2026). Check the [current reference](README.md) before relying on feature or workflow claims.

# Curlee AI-Native Vision (Gemini Alignment)

This document captures the **high-level goals** described in GEMINI_CONVERSATION.md and anchors them to implementable milestones.

Curlee’s core differentiator is not syntax polish: it is **verification + sovereignty** for AI-generated code.

---

## 1) Why Curlee exists (technical + societal)

- AI can already write Python/C++ code, but often produces “almost correct” logic.
- Curlee’s niche: make it *impossible to run* code unless it satisfies **declared contracts**.
- The goal is to reduce “code slop” by forcing machine-checkable specifications.

---

## 2) Verification-first (the safety harness)

- Curlee code may declare:
  - `requires` / `ensures` function contracts
  - `where` refinements
- The compiler must refuse execution when obligations cannot be proven.

The MVP verification fragment is defined in [Verification-Scope.md](Verification-Scope.md).

---

## 3) Multi-agent sovereignty

Curlee aims to support a world where agents exchange tasks safely.

- The long-term handshake is “proof-carrying tasks”: ship a **bundle** that can be verified and executed by another agent.
- MVP strategy: the receiving side re-runs Curlee verification deterministically.

Key pillars:

- Capability-based security (no ambient authority)
- Deterministic VM
- Resource-bounded execution (“fuel”)
- Reproducible bundles (hashes, pinned deps)

---

## 4) Token-efficient, unambiguous syntax

Curlee syntax should be easy for LLMs to generate *and* for tooling to parse.

- No indentation-significant parsing.
- Explicit block delimiters.
- Prefer small, explicit keywords over magical punctuation.

See [Syntax-Principles.md](Syntax-Principles.md).

---

## 5) Training data moat → synthetic datasets

Because a new language has little training data, Curlee should generate a growing corpus of **verified samples**:

- MVP: ~500 passing programs under tests/correct_samples/
- Later: scale to ~100k LOC and optionally attach natural-language descriptions for RAG/fine-tuning.

---

## 6) Interop strategy: “Don’t replace Python; shield it” (post-v1)

Curlee should not compete with Python’s ecosystem head-on. Language-level
Python interop is de-scoped from v1 (issue #241; see
[Python Interop (Future)](Python-Interop-%28Future%29.md)). The pattern
below is the post-v1 direction, not the current surface.

- Provide a `python_ffi` boundary as explicit `unsafe`.
- Encourage a pattern where Curlee:
  - verifies input/constraints
  - delegates legacy work to Python

This is intended to let Curlee business logic wrap frameworks like Django without inheriting ambient authority.

---

## 7) Hardware-aware runtime (future)

Gemini proposes a “tensor-first IR” and NPU/GPU-aware primitives.

Curlee’s pragmatic path:

- MVP: bytecode VM + deterministic execution.
- Later: add an optional tensor IR / accelerator backend once core verification + safety mechanisms are stable.
