#!/usr/bin/env python3
"""check_compliance.py — AuroraOS Compliance Baseline CI Script

Parses DOCS/compliance_baseline.md for <!-- CHECK:... --> annotations
and verifies each rule against the repository.

Exit code 0 = all enforced rules pass.
Exit code 1 = one or more rules failed (blocks the CI gate).

Usage:
    python3 scripts/check_compliance.py [--repo-root <path>]

CHECK annotation format:
    <!-- CHECK:<ID>:<kind>:<target>:<value> -->

Supported kinds:
    line_count      <file> must have <= <value> lines
    file_exists     <path> must exist
    path_absent     <path> must NOT exist
    content_absent  <file> must NOT contain <value> as a literal string
    single_define   <file> must define <value> (via #define) exactly once
    no_include_from <dir>  must not #include paths starting with <value>/
    test_count_min  repository must have at least <value> test cases; counts add_test(
                    entries from a CTest build tree (auto-detected or --build-dir), or
                    falls back to counting TEST/TEST_F/TEST_P macros + SdkContractSync
"""

import argparse
import contextlib
import io
import re
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import List, Optional, Tuple

# ─────────────────────────── helpers ────────────────────────────────────────

ANNOTATION_RE = re.compile(
    r"<!--\s*CHECK:([^:]+):([^:]+):([^:>]+)(?::([^>]+))?\s*-->"
)


def parse_checks(baseline: Path) -> List[Tuple[str, str, str, str]]:
    """Return list of (id, kind, target, value) tuples from baseline doc."""
    checks = []
    for line in baseline.read_text(encoding="utf-8").splitlines():
        for m in ANNOTATION_RE.finditer(line):
            rule_id, kind, target, value = m.group(1), m.group(2), m.group(3), m.group(4) or ""
            checks.append((rule_id, kind, target.strip(), value.strip()))
    return checks


# ─────────────────────────── check implementations ──────────────────────────

def check_line_count(root: Path, target: str, value: str) -> Tuple[bool, str]:
    f = root / target
    if not f.exists():
        return False, f"{target} not found"
    count = len(f.read_text(encoding="utf-8", errors="replace").splitlines())
    limit = int(value)
    ok = count <= limit
    return ok, f"{target} has {count} lines (limit {limit})"


def check_file_exists(root: Path, target: str, _value: str) -> Tuple[bool, str]:
    f = root / target
    ok = f.exists()
    return ok, f"{target} {'exists' if ok else 'NOT FOUND'}"


def check_path_absent(root: Path, target: str, _value: str) -> Tuple[bool, str]:
    p = root / target
    ok = not p.exists()
    return ok, f"{target} {'absent (ok)' if ok else 'STILL EXISTS (violation)'}"


def check_content_absent(root: Path, target: str, value: str) -> Tuple[bool, str]:
    f = root / target
    if not f.exists():
        # File not present means the content is absent — that's fine.
        return True, f"{target} not found (content absent by default)"
    text = f.read_text(encoding="utf-8", errors="replace")
    found = value in text
    ok = not found
    return ok, f"'{value}' {'FOUND in' if found else 'absent from'} {target}"


def check_single_define(root: Path, target: str, value: str) -> Tuple[bool, str]:
    f = root / target
    if not f.exists():
        return False, f"{target} not found"
    text = f.read_text(encoding="utf-8", errors="replace")
    # Match: #define MACRO_NAME (optional whitespace, then value / end-of-token)
    pattern = re.compile(r"^\s*#\s*define\s+" + re.escape(value) + r"\b", re.MULTILINE)
    hits = pattern.findall(text)
    ok = len(hits) == 1
    return ok, f"'{value}' defined {len(hits)} time(s) in {target} (expected exactly 1)"


def check_no_include_from(root: Path, src_dir: str, forbidden_prefix: str) -> Tuple[bool, str]:
    """Scan all .hpp/.h/.cpp in src_dir for #include paths starting with forbidden_prefix."""
    dir_path = root / src_dir
    if not dir_path.exists():
        return True, f"{src_dir} not found (skip)"
    include_re = re.compile(r'#\s*include\s+[<"](' + re.escape(forbidden_prefix) + r'/[^>"]*)[>"]')
    violations = []
    for ext in ("*.cpp", "*.hpp", "*.h"):
        for f in dir_path.rglob(ext):
            # Skip 3rdparty and build dirs
            parts = f.parts
            if any(p in ("3rdparty", "build_tests", "build_analysis") for p in parts):
                continue
            text = f.read_text(encoding="utf-8", errors="replace")
            for m in include_re.finditer(text):
                rel = f.relative_to(root)
                violations.append(f"  {rel}: #include <{m.group(1)}>")
    ok = len(violations) == 0
    detail = (
        f"No {forbidden_prefix}/ includes from {src_dir}/ (ok)"
        if ok
        else f"{len(violations)} violation(s) in {src_dir}/:\n" + "\n".join(violations[:10])
    )
    return ok, detail


STATIC_TEST_DIRS = (
    "tests/unit",
    "tests/integration",
    "tests/stress",
    "experimental/tests/unit",
)
TEST_MACRO_RE = re.compile(r"^\s*TEST(?:_F|_P)?\s*\(", re.MULTILINE)
ADD_TEST_RE = re.compile(r"^\s*add_test\s*\(", re.MULTILINE | re.IGNORECASE)
TOTAL_TESTS_RE = re.compile(r"Total Tests:\s*(\d+)")


def count_static_tests(root: Path) -> int:
    """Count TEST/TEST_F/TEST_P definitions in test dirs, plus 1 for SdkContractSync."""
    total = 0
    for rel in STATIC_TEST_DIRS:
        directory = root / rel
        if not directory.is_dir():
            continue
        for source in directory.rglob("*.cpp"):
            text = source.read_text(encoding="utf-8", errors="replace")
            total += len(TEST_MACRO_RE.findall(text))
    # tests/CMakeLists.txt registers scripts/check_sdk_contract.py via add_test().
    return total + 1


def count_build_dir_tests(build: Path) -> Tuple[Optional[int], str]:
    """Count tests from CTestTestfile.cmake / *_tests.cmake or `ctest -N`."""
    files: List[Path] = []
    ctest_file = build / "CTestTestfile.cmake"
    if ctest_file.is_file():
        files.append(ctest_file)
    files.extend(sorted(build.glob("*_tests.cmake")))
    total = 0
    for f in dict.fromkeys(files):
        text = f.read_text(encoding="utf-8", errors="replace")
        total += len(ADD_TEST_RE.findall(text))
    if total > 0:
        return total, f"{total} add_test() entries in {build}"

    try:
        proc = subprocess.run(
            ["ctest", "--test-dir", str(build), "-N"],
            capture_output=True, text=True, timeout=30, check=False,
        )
        match = TOTAL_TESTS_RE.search(proc.stdout + "\n" + proc.stderr)
        if match:
            return int(match.group(1)), f"`ctest --test-dir {build} -N` Total Tests"
    except (OSError, subprocess.TimeoutExpired):
        pass
    return None, ""


def count_tests(root: Path, build_dir: Optional[str] = None) -> Tuple[Optional[int], str]:
    """Return (test_count, source_description); test_count is None on explicit bad dir."""
    if build_dir:
        candidate = Path(build_dir)
        if not candidate.is_absolute() and not candidate.exists():
            candidate = root / build_dir
        if not candidate.is_dir():
            return None, f"--build-dir {build_dir} does not exist"
        count, source = count_build_dir_tests(candidate)
        if count is not None:
            return count, source
        return None, f"no tests found in --build-dir {candidate}"

    for name in ("build_tests", "build"):
        candidate = root / name
        if candidate.is_dir():
            count, source = count_build_dir_tests(candidate)
            if count is not None:
                return count, source
    return count_static_tests(root), "static TEST/TEST_F/TEST_P count + 1 (SdkContractSync)"


def check_test_count_min(root: Path, _target: str, value: str,
                         build_dir: Optional[str] = None) -> Tuple[bool, str]:
    minimum = int(value)
    count, source = count_tests(root, build_dir)
    if count is None:
        return False, f"cannot determine test count: {source}"
    ok = count >= minimum
    return ok, f"test count {count} {'>=' if ok else '<'} minimum {minimum} (source: {source})"


# ─────────────────────────── dispatch ───────────────────────────────────────

DISPATCH = {
    "line_count": check_line_count,
    "file_exists": check_file_exists,
    "path_absent": check_path_absent,
    "content_absent": check_content_absent,
    "single_define": check_single_define,
    "no_include_from": check_no_include_from,
    "test_count_min": check_test_count_min,
}

# ─────────────────────────── main ───────────────────────────────────────────

def _self_test() -> int:
    """Hermetic self-tests using temporary repo roots (no external build needed)."""
    failures = 0

    def check(name: str, cond: bool, detail: str = "") -> None:
        nonlocal failures
        if not cond:
            failures += 1
            print(f"FAIL [{name}] {detail}")

    def run_main(argv: List[str]) -> Tuple[int, str]:
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf), contextlib.redirect_stderr(buf):
            rc = main(argv)
        return rc, buf.getvalue()

    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)

        # 1. Missing baseline fails by default.
        rc, out = run_main(["--repo-root", str(root)])
        check("missing baseline returns non-zero", rc != 0, f"rc={rc}")
        check("missing baseline prints ::error::", "::error::" in out, out)

        # 2. Missing baseline allowed with explicit bootstrap flag.
        rc, out = run_main(["--repo-root", str(root), "--allow-missing-baseline"])
        check("allow-missing-baseline returns 0", rc == 0, f"rc={rc}")

        # 3. Static counter counts TEST/TEST_F/TEST_P in all four dirs + 1.
        for rel in STATIC_TEST_DIRS:
            (root / rel).mkdir(parents=True, exist_ok=True)
        (root / "tests/unit/a.cpp").write_text(
            "TEST(A, One) {}\n  TEST_F(B, Two) {}\n// TEST(NotCounted, Inline)\n",
            encoding="utf-8",
        )
        (root / "tests/integration/b.cpp").write_text("TEST_P(C, Three) {}\n", encoding="utf-8")
        (root / "experimental/tests/unit/d.cpp").write_text("TEST(D, Four) {}\n", encoding="utf-8")
        static_count = count_static_tests(root)
        check("static counter counts macros + SdkContractSync", static_count == 5, str(static_count))

        baseline = root / "DOCS/compliance_baseline.md"
        baseline.parent.mkdir(parents=True, exist_ok=True)
        baseline.write_text("<!-- CHECK:T-01:test_count_min:tests/CMakeLists.txt:5 -->\n", encoding="utf-8")
        rc, out = run_main(["--repo-root", str(root)])
        check("static count >= minimum passes", rc == 0, out)
        baseline.write_text("<!-- CHECK:T-01:test_count_min:tests/CMakeLists.txt:6 -->\n", encoding="utf-8")
        rc, out = run_main(["--repo-root", str(root)])
        check("test count below minimum fails", rc == 1, f"rc={rc}\n{out}")

        # 4. Build-dir CTest files take precedence over static counting.
        bdir = root / "build_tests"
        bdir.mkdir()
        (bdir / "CTestTestfile.cmake").write_text('add_test([=[SdkContractSync]=] "python")\n', encoding="utf-8")
        (bdir / "aurora_tests[1]_tests.cmake").write_text(
            "".join(f'add_test([=[t{i}]=] "bin")\n' for i in range(10)), encoding="utf-8",
        )
        baseline.write_text("<!-- CHECK:T-01:test_count_min:auto:11 -->\n", encoding="utf-8")
        rc, out = run_main(["--repo-root", str(root), "--build-dir", str(bdir)])
        check("build-dir add_test count works (11 tests)", rc == 0, out)
        baseline.write_text("<!-- CHECK:T-01:test_count_min:auto:12 -->\n", encoding="utf-8")
        rc, _ = run_main(["--repo-root", str(root), "--build-dir", str(bdir)])
        check("build-dir below minimum fails", rc == 1, f"rc={rc}")

        # 5. Explicit nonexistent --build-dir fails rather than silently falling back.
        rc, _ = run_main(["--repo-root", str(root), "--build-dir", str(root / "no_such_build")])
        check("nonexistent explicit --build-dir fails", rc == 1, f"rc={rc}")

    if failures:
        print(f"self-test FAILED ({failures} case(s))")
        return 1
    print("self-test OK (9 cases)")
    return 0


def main(argv: Optional[List[str]] = None) -> int:
    parser = argparse.ArgumentParser(description="AuroraOS compliance baseline checker")
    parser.add_argument("--repo-root", default=".", help="Path to repository root")
    parser.add_argument("--build-dir", default=None,
                        help="CTest build directory for test_count_min (default: probe build_tests, build)")
    parser.add_argument("--allow-missing-baseline", action="store_true",
                        help="Bootstrap escape hatch: exit 0 when compliance_baseline.md is absent")
    parser.add_argument("--self-test", action="store_true",
                        help="Run built-in self-tests and exit")
    args = parser.parse_args(argv)

    if args.self_test:
        return _self_test()

    root = Path(args.repo_root).resolve()
    # The repo stores docs under DOCS/ (uppercase).  Look there first, then
    # fall back to docs/ for forks that may use the lowercase layout.
    # Resolve case-sensitively so Linux CI (case-sensitive fs) finds it.
    baseline_candidates = [
        root / "DOCS" / "compliance_baseline.md",
        root / "docs" / "compliance_baseline.md",
    ]
    baseline = next((p for p in baseline_candidates if p.exists()), None)

    if baseline is None:
        if args.allow_missing_baseline:
            print(
                f"INFO: compliance_baseline.md not found (checked {baseline_candidates[0]} and {baseline_candidates[1]}); "
                "skipping (--allow-missing-baseline)."
            )
            return 0
        print(
            f"::error::compliance_baseline.md not found (checked {baseline_candidates[0]} and {baseline_candidates[1]}). "
            "Compliance gate requires a baseline (use --allow-missing-baseline only for bootstrap)."
        )
        return 1

    checks = parse_checks(baseline)
    if not checks:
        print("::error::No CHECK: annotations found in compliance_baseline.md")
        return 1

    passed = 0
    failed = 0
    warned = 0

    print(f"AuroraOS Compliance Check — {len(checks)} rules\n{'=' * 60}")

    for rule_id, kind, target, value in checks:
        fn = DISPATCH.get(kind)
        if fn is None:
            print(f"  [{rule_id}] SKIP  unknown check kind '{kind}'")
            warned += 1
            continue
        try:
            if kind == "test_count_min":
                ok, detail = fn(root, target, value, build_dir=args.build_dir)  # type: ignore[misc]
            else:
                ok, detail = fn(root, target, value)
        except Exception as exc:  # noqa: BLE001
            ok, detail = False, f"exception: {exc}"

        status = "PASS" if ok else "FAIL"
        icon = "OK " if ok else "ERR"
        print(f"  [{rule_id}] {icon} {status}  {detail}")
        if ok:
            passed += 1
        else:
            failed += 1

    print(f"\n{'=' * 60}")
    print(f"Results: {passed} passed, {failed} failed, {warned} skipped")

    if failed > 0:
        print("\n::error::Compliance baseline check FAILED — see details above.")
        return 1

    print("\nCompliance baseline check PASSED.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
