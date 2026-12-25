# AuroraOS Compliance Baseline

> **Purpose**: This document is the single source of truth for AuroraOS engineering
> compliance requirements. It is parsed by the `compliance-check` CI job
> (`scripts/check_compliance.py`); every `<!-- CHECK:... -->` line is a
> machine-verifiable blocking rule. Any failed rule (or a missing baseline file)
> makes `scripts/check_compliance.py` exit with a non-zero status and block the gate.
>
> Statuses: `PASS` (enforced by CI / blocking rule below), `WARN` (known gap, tracked),
> `TODO` (not yet wired into an automated rule).
>
> **Restoration note (2026-12-25)**: Restored from `3ca48c4^` (deleted in `3ca48c4`) and
> updated to the current repository state and `check_compliance.py` capabilities.
> Notably `T-01` now verifies an actual test count (from CTest `add_test()` entries in
> `--build-dir` / auto-detected `build_tests` or `build`, or otherwise by static
> `TEST`/`TEST_F`/`TEST_P` macro counting in `tests/unit`, `tests/integration`,
> `tests/stress`, `experimental/tests/unit` plus 1 for `SdkContractSync`) instead of
> only grepping `tests/CMakeLists.txt` for registration strings.

---

## 1. Build Integrity

| ID | Rule | CI Job | Status |
|----|------|--------|--------|
| B-01 | Root `CMakeLists.txt` MUST be <= 300 lines (currently 274) | `compliance-check` | PASS |
| B-02 | Board-specific config lives under `boards/*/board.cmake` | manual review | PASS |
| B-03 | Arch-specific flags/sources live under `arch/*/arch.cmake` | manual review | PASS |
| B-04 | `AURORA_FB_CHUNK_HEIGHT` defined in exactly one canonical location (`ui/ui_config.hpp`) | `compliance-check` | PASS |
| B-05 | Firmware targets MUST compile without errors | `build-*` jobs | PASS |
| B-06 | `services/ui/` prototype directory MUST NOT exist | `compliance-check` | PASS |
| B-07 | `tests/CMakeLists.txt` MUST NOT reference deleted `services/ui/` sources | `compliance-check` | PASS |

<!-- CHECK:B-01:line_count:CMakeLists.txt:300 -->
<!-- CHECK:B-04:single_define:ui/ui_config.hpp:AURORA_FB_CHUNK_HEIGHT -->
<!-- CHECK:B-06:path_absent:services/ui -->
<!-- CHECK:B-07:content_absent:tests/CMakeLists.txt:services/ui/ -->

---

## 2. Documentation & Ledger Integrity

| ID | Rule | CI Job | Status |
|----|------|--------|--------|
| D-01 | `DOCS/KNOWN_ISSUES.md` defect ledger MUST exist (references in CMake/code/tests must resolve) | `compliance-check` | PASS |
| D-02 | `DOCS/kernel_bug_audit_2026-10-02.md` audit archive (`DS-`/`CC-`/`AR-` IDs) MUST exist | `compliance-check` | PASS |
| E-03 | `.clang-format` MUST exist at repository root | `compliance-check` | PASS |
| E-04 | `.editorconfig` MUST exist at repository root | `compliance-check` | PASS |
| E-05 | All tracked C/C++ sources MUST be UTF-8 without BOM | manual / CI hygiene | WARN |

<!-- CHECK:D-01:file_exists:DOCS/KNOWN_ISSUES.md -->
<!-- CHECK:D-02:file_exists:DOCS/kernel_bug_audit_2026-10-02.md -->
<!-- CHECK:E-03:file_exists:.clang-format -->
<!-- CHECK:E-04:file_exists:.editorconfig -->

---

## 3. Static Analysis & Warning Gates

| ID | Rule | CI Job | Status |
|----|------|--------|--------|
| S-01 | `clang-tidy` runs on AuroraOS sources | `static-analysis` | WARN (report-only in parts) |
| S-02 | `cppcheck` runs with error-exitcode enforcement | `cppcheck` | PASS |
| S-06 | Compiler warnings ratchet against per-board baselines (`scripts/warning_gate.py`) | `compiler-warnings` | PASS |

---

## 4. Testing Requirements

| ID | Rule | CI Job | Status |
|----|------|--------|--------|
| T-01 | Host test count MUST be >= 950. Static macro count at restoration: 958 (`tests/unit`) + 7 (`tests/integration`) + 5 (`tests/stress`) + 32 (`experimental/tests/unit`) + 1 (`SdkContractSync`) = **1003**; `build_tests` CTest entries: **955**. 950 blocks mass test deletion while leaving headroom for refactoring. | `compliance-check` | PASS |
| T-02 | ASAN + UBSAN sanitizer build MUST exit 0 | `sanitize` | PASS |
| T-03 | LibFuzzer 30-second run MUST produce zero crash/OOM/timeout artifacts | `fuzzing` | PASS |
| T-04 | QEMU HIL boot smoke test MUST pass for LM3S6965 | `build-lm3s6965` | PASS |
| T-06 | No NEW `-Wall -Wextra` diagnostic outside per-board ratchet baseline | `compiler-warnings` | PASS |

<!-- CHECK:T-01:test_count_min:tests/CMakeLists.txt:950 -->

---

## 5. Architecture Invariants

| ID | Rule | CI Job | Status |
|----|------|--------|--------|
| A-01 | `kernel/` MUST NOT `#include` `experimental/` headers | `compliance-check` | PASS |
| A-02 | `kernel/` MUST NOT `#include` `ui/` or `apps/` headers | `compliance-check` | PASS |
| A-03 | `TaskControlBlock` MUST NOT gain unrelated subsystem fields without review | manual review | TODO |
| A-04 | Interrupt handlers MUST NOT call `malloc`/`new`/blocking IPC | manual review | TODO |

<!-- CHECK:A-01:no_include_from:kernel:experimental -->
<!-- CHECK:A-02:no_include_from:kernel:ui -->
<!-- CHECK:A-02:no_include_from:kernel:apps -->

---

## 6. Security & Error-Silencing Hygiene

| ID | Rule | CI Job | Status |
|----|------|--------|--------|
| M-01 | No raw `new`/`delete` in scheduler hot paths | `static-analysis` | WARN |
| M-02 | User pointers MUST go through validation before kernel memory access | manual review | TODO |
| M-03 | Capability checks MUST NOT be bypassed | manual review | TODO |
| M-04 | Compliance checker script MUST NOT contain shell `|| true` error silencing | `compliance-check` | PASS |

<!-- CHECK:M-04:content_absent:scripts/check_compliance.py:|| true -->

---

## 7. Known Gaps (WARN / TODO)

These items are tracked but not yet enforced as blocking rules in this script:

| ID | Description | Target |
|----|-------------|--------|
| E-05 | Automated UTF-8/BOM and double-blank-line check on all sources | next cycle |
| S-01 | Make `clang-tidy` fully blocking with zero baseline debt | next cycle |
| A-03 | TCB field audit automation | manual |
| A-04 | ISR `malloc` detection via static analysis | next cycle |
| M-01 | Automated hot-path raw `new`/`delete` check | next cycle |
| M-02 | User-pointer validation coverage | manual |
| M-03 | Capability bypass audit | manual |
