# Third-party notices

Capsize-owned code in this repository is under Apache-2.0 (see
[LICENSE](LICENSE), [NOTICE](NOTICE), and [LICENSE_SCOPE.md](LICENSE_SCOPE.md)).
The material below is third-party; it retains its own license terms. Each
entry cites the in-repository evidence for the dependency.

## Z3 (theorem prover)

- What: the Z3 solver Curlee sends proof obligations to. Two supported
  paths, both covered by the same upstream terms.
  - System Z3 (preferred): `CURLEE_USE_SYSTEM_Z3=ON` by default;
    `find_package(Z3)` in [CMakeLists.txt](CMakeLists.txt) (lines 72–79)
    links the system `libz3-dev` package.
  - Vendored Z3 (fallback): when no system Z3 is found, CMake
    `FetchContent` clones `https://github.com/Z3Prover/z3.git` at
    `GIT_TAG z3-5.4.1` with `GIT_SHALLOW` ([CMakeLists.txt](CMakeLists.txt)
    lines 91–100). The pin is guarded by
    [tests/vendored_z3_pin_tests.cpp](tests/vendored_z3_pin_tests.cpp).
- License: MIT License (upstream Z3Prover/z3). The vendored path builds
  from that pinned upstream tag; the system path uses the distribution's
  Z3 package. Z3's own copyright and license notices ship with upstream
  and with the system package respectively.

## Contributor Covenant (code of conduct text)

- What: [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md) is adapted from the
  Contributor Covenant, version 2.1
  (https://www.contributor-covenant.org/version/2/1/code_of_conduct.html),
  as stated in its Attribution section; its Community Impact Guidelines
  were inspired by Mozilla's code of conduct enforcement ladder
  (https://github.com/mozilla/diversity), likewise stated in the file.
- License: Contributor Covenant is published under CC BY 4.0 by its
  authors; attribution in `CODE_OF_CONDUCT.md` is unchanged by the
  Apache-2.0 relicense.

No other vendored or embedded third-party code was found in tracked
sources at the time of the relicense. Census basis (working tree,
`git ls-files` = 2233 tracked files): 640 files carry an
`SPDX-License-Identifier` line (637 Apache-2.0, plus the 2 pinned
downstream fixtures retaining their original header — see the carve-out
in [LICENSE_SCOPE.md](LICENSE_SCOPE.md)); the remaining files (mostly
`.curlee` sources, `.golden` expectations, Markdown, and Python) carry
no per-file header and are covered by the repository [LICENSE](LICENSE)
all the same. A foreign-copyright scan of tracked files found only the
texts in `LICENSE`, `licenses/MIT-legacy.txt`, and
`editors/vscode/LICENSE`, and no `third_party/` tree exists in this
repository. Build-time documentation tools (MkDocs and plugins, pinned
in `docs/requirements.txt`) are not vendored or distributed with this
project.
