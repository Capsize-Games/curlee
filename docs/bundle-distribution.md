# Bundle distribution status

Curlee has local bundle functionality documented in [Bundles](Bundles.md).
Its `hash_bytes` value detects integrity changes; it does not authenticate a
publisher.

## Decision (issue #251)

The v1 distribution story is a local filesystem registry:

- `curlee bundle publish` stores a verified bundle at
  `<registry>/<name>/<version>.bundle` with an immutable-version rule.
- `curlee bundle install` retrieves and verifies an entry.
- Names (letters/digits plus `._-`, leading alphanumeric) cannot
  escape the registry directory; versions are strict `MAJOR.MINOR.PATCH`.
- Both commands warn that integrity was verified but publisher
  authenticity was not established.

No public registry, remote transport, publisher identity, signing service,
or update channel is established. Those distribution decisions remain open.

The current recommendation is to defer public bundle distribution. The
repository is private and proprietary, and no verified distribution service or
operational owner is documented. Keep bundle exchange local while those
decisions are unresolved.

Before enabling distribution beyond the local registry, record decisions for:

- who may publish and how publisher identity is verified;
- whether bundles are signed, the trust-root and key-rotation process, and how
  revocation is handled;
- where artifacts are stored, how versions are immutable, and how retention and
  deletion work;
- how recipients verify a bundle before execution and how capabilities,
  resource limits, and compatibility are represented;
- who operates the service, handles incidents, and approves a release;
- the license and access conditions for each distributed artifact.

Revisit this deferral only with an approved design, implementation, and
end-to-end tests.
