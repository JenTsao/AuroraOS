## Summary

<!-- Describe what changed and why, keeping the PR focused on a single concern. -->

## Change type

- [ ] `feat` — new feature
- [ ] `fix` — bug fix
- [ ] `refactor` — code change that neither fixes a bug nor adds a feature
- [ ] `perf` — performance improvement
- [ ] `test` — adding or correcting tests
- [ ] `docs` — documentation only
- [ ] `chore` — build, CI or tooling

## Linked defect / issue IDs

<!-- Required for every `fix` PR. Reference GitHub issues and/or audit-ledger IDs.
     Examples: Fixes #123 | Closes #123 | Refs: KI-004 | Refs: DS-07
     Security issues must be handled privately (see SECURITY.md), never via a public issue ID before disclosure. -->

- Issue: Fixes #<!-- issue number -->
- Audit ledger reference (if applicable): Refs: <!-- KI-xxx or DS-xx -->

## Regression tests added or updated

<!-- For `fix` PRs a regression test that fails before the fix and passes after it is required. -->

| Test name (GoogleTest / CTest) | Test file path | What it verifies |
| :--- | :--- | :--- |
|  | `tests/unit/...` |  |

## Verification evidence

<!-- List ONLY commands you actually ran and their real results (AGENTS.md section 52: "Do not claim a test was run if it was not run").
     Include test counts, skipped tests, and any known observation-period gates. -->

```text
cmake -S tests -B build_tests -DCMAKE_BUILD_TYPE=Debug
cmake --build build_tests --parallel
ctest --test-dir build_tests --output-on-failure --timeout 30
# Result: e.g. 100% tests passed, X tests passed out of Y

python3 scripts/check_syscall_abi.py
# Result: ...
```

<!-- Also note affected target/QEMU/HIL verification if firmware paths changed (e.g. build-lm3s6965, build-rv32, driver_htl). -->

## Checklist

- [ ] **Capability model preserved:** no capability checks bypassed, stubbed or weakened; access remains explicitly capability-gated.
- [ ] **Kconfig respected:** no hardcoded `CONFIG_*` definitions or bypassed `Kconfig` options; config changes go through Kconfig.
- [ ] **No unrelated churn:** no unrelated formatting, whitespace or drive-by refactors mixed into this PR; changed C/C++ lines pass `clang-format`.
- [ ] **No vendored edits:** `3rdparty/` sources were not modified (AGENTS.md §26).
- [ ] **Regression coverage:** added/updated tests listed above with real run evidence; ABI stub constants checked if `syscall/syscall.hpp` changed.
- [ ] **Documentation & numbers synced:** docs updated for changed APIs/commands; no hardcoded test counts added to long-lived docs; experimental features marked experimental.
- [ ] **Security impact reviewed:** IPC, memory isolation (MPU/MMU), privilege boundaries and input validation considered.
