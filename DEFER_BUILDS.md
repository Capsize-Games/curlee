# Overseer instruction: defer builds

All builds and heavy test suites are DEFERRED to the dedicated final phase.

Do NOT run now: `cmake --build`, `ctest`, coverage, `scripts/smoke.sh`, quality/format gates.

Finish your assigned code changes only. A final consolidated verification pass will run after the workflow completes. Do not commit this file.
