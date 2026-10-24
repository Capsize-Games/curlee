# Bundle distribution status

Curlee has local bundle functionality documented in [Bundles](Bundles.md).
Its `hash_bytes` value detects integrity changes; it does not authenticate a
publisher. The implementation does not establish a supported package
registry, remote transport, publisher identity, signing service, or update
channel. Those distribution decisions remain open.

The current recommendation is to defer public bundle distribution. The
repository is private and proprietary, and no verified distribution service or
operational owner is documented. Keep bundle creation and verification local
while those decisions are unresolved.

Before enabling distribution, record decisions for:

- who may publish and how publisher identity is verified;
- whether bundles are signed, the trust-root and key-rotation process, and how
  revocation is handled;
- where artifacts are stored, how versions are immutable, and how retention and
  deletion work;
- how recipients verify a bundle before execution and how capabilities,
  resource limits, and compatibility are represented;
- who operates the service, handles incidents, and approves a release;
- the license and access conditions for each distributed artifact.

No public registry or distribution workflow is currently claimed. Revisit this
deferral only with an approved design, implementation, and end-to-end tests.
