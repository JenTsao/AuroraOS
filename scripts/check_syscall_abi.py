#!/usr/bin/env python3
"""Verify ABI constant and descriptor struct consistency of the host syscall stub.

The host test suite prepends tests/stubs/ to its include path so that
tests/stubs/syscall.hpp replaces syscall/syscall.hpp. That stub is maintained by
hand and replaces every SVC wrapper with a no-op function. If the real syscall
numbers or ABI descriptor layouts change without updating the stub, host unit
tests keep compiling and passing while exercising stale ABI contracts.

What is compared (between tests/stubs/syscall.hpp and syscall/syscall.hpp):
  1. Numeric ABI constants defined in the stub vs the real header:
       - ``#define NAME value`` (function-like and valueless macros ignored)
       - ``constexpr`` / ``inline constexpr`` integral definitions
       - ``enum`` / ``enum class`` enumerator values (including implicit +1)
     Values may be hex/octal/decimal with U/L suffixes or simple integer
     expressions (+, -, *, /, |, &, ^, <<, >>, %, ~ and references to other
     already-defined constants). They are evaluated with a safe AST walker,
     never via Python eval() on raw text.
  2. Struct field lists (names, in declaration order) for every ``struct``
     defined in the stub.

Failure policy (exit code 1):
  - A constant defined in BOTH headers has different numeric values.
  - The stub defines a ``SYS_*`` constant that no longer exists in the real
    header (removed/renamed syscall ABI number).
  - A struct defined in the stub is missing from the real header or its field
    names/order differ.
  - The stub parses to zero numeric constants (guards against parser/file error).

Non-fatal diagnostics:
  - A real-header constant missing from the stub is allowed (the stub only
    mirrors the syscall subset exercised by host tests); counted in INFO output.
  - A non-``SYS_*`` constant defined only in the stub is reported as WARN.

The SDK mirror (sdk/include/auroraos/syscall/syscall.hpp) is byte-checked
against the real header by scripts/check_sdk_contract.py, so it is not
duplicated here.

Exit codes: 0 = consistent, 1 = ABI drift detected, 2 = file/IO error.
Offline check: ``python3 scripts/check_syscall_abi.py --self-test``.
"""

import argparse
import ast
import os
import re
import sys
import tempfile

DEFAULT_REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))

_ALLOWED_BINOPS = {
    ast.Add: lambda a, b: a + b,
    ast.Sub: lambda a, b: a - b,
    ast.Mult: lambda a, b: a * b,
    ast.FloorDiv: lambda a, b: a // b,
    ast.Div: lambda a, b: a // b,
    ast.Mod: lambda a, b: a % b,
    ast.LShift: lambda a, b: a << b,
    ast.RShift: lambda a, b: a >> b,
    ast.BitOr: lambda a, b: a | b,
    ast.BitAnd: lambda a, b: a & b,
    ast.BitXor: lambda a, b: a ^ b,
}
_ALLOWED_UNARY = {
    ast.UAdd: lambda a: +a,
    ast.USub: lambda a: -a,
    ast.Invert: lambda a: ~a,
}


def _strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def _preprocess_int_expr(expr: str) -> str:
    s = expr.strip()
    # Remove C integer suffixes on numeric literals (0x0Au -> 0x0A).
    s = re.sub(r"\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]+\b", r"\1", s)
    # Convert C octal literals like 077 -> 0o77 (leave 0 and 0x alone).
    s = re.sub(r"\b0([0-7]+)\b", r"0o\1", s)
    # Strip simple C-style integer casts such as (uint32_t) or (unsigned int).
    s = re.sub(r"\(\s*(?:unsigned\s+)?(?:u?int(?:8|16|32|64)_t|unsigned|int|long|short|uint32_t)\s*\)", "", s)
    return s


def eval_int_expr(expr: str, names: dict) -> int:
    """Evaluate an integer-only constant expression using an AST whitelist."""
    py_expr = _preprocess_int_expr(expr)
    tree = ast.parse(py_expr, mode="eval")

    def _eval(node):
        if isinstance(node, ast.Expression):
            return _eval(node.body)
        if isinstance(node, ast.Constant) and isinstance(node.value, int) and not isinstance(node.value, bool):
            return int(node.value)
        if isinstance(node, ast.Name):
            if node.id in names:
                return int(names[node.id])
            raise ValueError(f"unknown identifier {node.id}")
        if isinstance(node, ast.UnaryOp) and type(node.op) in _ALLOWED_UNARY:
            return _ALLOWED_UNARY[type(node.op)](_eval(node.operand))
        if isinstance(node, ast.BinOp) and type(node.op) in _ALLOWED_BINOPS:
            return _ALLOWED_BINOPS[type(node.op)](_eval(node.left), _eval(node.right))
        raise ValueError(f"unsupported expression element {type(node).__name__}")

    return int(_eval(tree))


def extract_constants(text: str) -> dict:
    """Extract numeric macros, constexpr variables and enum values."""
    clean = _strip_comments(text)
    constants = {}

    def try_add(name: str, expr: str) -> None:
        try:
            constants[name] = eval_int_expr(expr, constants)
        except (ValueError, SyntaxError, ZeroDivisionError, OverflowError):
            # Non-integer or unresolved symbolic macro (e.g. string literal).
            pass

    # Two passes so constants referencing a later constant still resolve.
    raw_entries = []
    for line in clean.splitlines():
        m = re.match(r"^\s*#\s*define\s+([A-Za-z_]\w*)(?!\()\s+(.+?)\s*$", line)
        if m:
            raw_entries.append((m.group(1), m.group(2)))

    for m in re.finditer(
        r"\b(?:inline\s+|static\s+|extern\s+)?constexpr\s+[A-Za-z_][\w\s:*<>]*?\s+([A-Za-z_]\w*)\s*=\s*([^;]+);",
        clean,
    ):
        raw_entries.append((m.group(1), m.group(2)))

    enum_bodies = []
    for m in re.finditer(
        r"\benum(?:\s+class)?(?:\s+[A-Za-z_]\w*)?(?:\s*:\s*[A-Za-z_]\w*)?\s*\{([^}]*)\}",
        clean,
        flags=re.S,
    ):
        enum_bodies.append(m.group(1))

    for _ in range(3):
        for name, expr in raw_entries:
            if name not in constants:
                try_add(name, expr)
        for body in enum_bodies:
            next_val = 0
            for item in body.split(","):
                item = item.strip()
                if not item:
                    continue
                im = re.match(r"^([A-Za-z_]\w*)(?:\s*=\s*(.+))?$", item, flags=re.S)
                if not im:
                    continue
                ename, eexpr = im.group(1), im.group(2)
                if eexpr is not None:
                    try:
                        val = eval_int_expr(eexpr, constants)
                        constants[ename] = val
                        next_val = val + 1
                    except (ValueError, SyntaxError, ZeroDivisionError, OverflowError):
                        pass
                else:
                    constants[ename] = next_val
                    next_val += 1
    return constants


def extract_structs(text: str) -> dict:
    """Extract struct name -> ordered list of field names."""
    clean = _strip_comments(text)
    structs = {}
    for m in re.finditer(r"\bstruct\s+([A-Za-z_]\w*)\s*\{([^}]*)\}\s*;", clean, flags=re.S):
        sname, body = m.group(1), m.group(2)
        fields = []
        for decl in body.split(";"):
            decl = decl.strip()
            if not decl or decl.startswith(("static ", "using ", "typedef ")):
                continue
            decl = re.sub(r"^(public|private|protected)\s*:\s*", "", decl)
            fm = re.search(r"([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?\s*$", decl)
            if fm:
                fields.append(fm.group(1))
        structs[sname] = fields
    return structs


def compare_abi(stub_text: str, real_text: str):
    """Return (errors, warnings, summary) comparing stub against real header."""
    errors = []
    warnings = []

    stub_consts = extract_constants(stub_text)
    real_consts = extract_constants(real_text)
    stub_structs = extract_structs(stub_text)
    real_structs = extract_structs(real_text)

    if not stub_consts:
        errors.append("stub contains zero parseable numeric constants (file missing or parser mismatch)")

    shared_consts = 0
    for name in sorted(stub_consts):
        sval = stub_consts[name]
        if name in real_consts:
            shared_consts += 1
            rval = real_consts[name]
            if sval != rval:
                errors.append(
                    f"constant drift: {name} stub={sval} (0x{sval:X}) vs real={rval} (0x{rval:X})"
                )
        elif name.startswith("SYS_"):
            errors.append(
                f"orphan syscall constant in stub: {name}={sval} (0x{sval:X}) does not exist in real header"
            )
        else:
            warnings.append(f"stub-only non-SYS constant ignored: {name}={sval}")

    real_only = len(set(real_consts) - set(stub_consts))
    stub_only = len(set(stub_consts) - set(real_consts))

    shared_structs = 0
    for sname in sorted(stub_structs):
        sfields = stub_structs[sname]
        if sname not in real_structs:
            errors.append(f"stub struct {sname} is missing from the real header")
            continue
        shared_structs += 1
        rfields = real_structs[sname]
        if sfields != rfields:
            errors.append(f"struct layout drift for {sname}: stub fields={sfields} vs real fields={rfields}")

    summary = (
        f"shared constants checked: {shared_consts} (real-only not in stub: {real_only}, stub-only: {stub_only}); "
        f"shared structs checked: {shared_structs} (stub structs total: {len(stub_structs)})"
    )
    return errors, warnings, summary


def check_files(stub_path: str, real_path: str) -> int:
    try:
        with open(stub_path, encoding="utf-8") as f:
            stub_text = f.read()
        with open(real_path, encoding="utf-8") as f:
            real_text = f.read()
    except OSError as exc:
        print(f"::error::ABI check file read error: {exc}")
        return 2

    errors, warnings, summary = compare_abi(stub_text, real_text)
    for w in warnings:
        print(f"WARN: {w}")
    print(f"ABI check summary (stub={stub_path} vs real={real_path}):\n  {summary}")

    if errors:
        for err in errors:
            print(f"::error::{err}")
        print(f"SYSCALL ABI stub check FAILED ({len(errors)} problem(s)).")
        return 1

    print("OK syscall ABI stub check passed.")
    return 0


def run_self_test() -> int:
    base_real = """
#pragma once
#define API_MAGIC 0x5A
constexpr uint8_t SYS_PRINT = 0x01;
inline constexpr uint8_t SYS_YIELD = 0x02;
constexpr uint32_t SYS_FLAGS = 1U << 4;
constexpr uint32_t SYS_ALIAS = SYS_FLAGS | 0x1;
enum class ExtraOp : uint8_t { OP_NONE = 0, OP_FIRST, OP_FLAG = 0x10, OP_NEXT };
struct Desc { uint32_t slot; void* buf; uint32_t len; };
"""
    base_stub = """
#pragma once
// Stub file
inline constexpr uint8_t SYS_PRINT = 0x01;
inline constexpr uint8_t SYS_YIELD = 0x02;
constexpr uint32_t SYS_FLAGS = 0x10;
constexpr uint32_t SYS_ALIAS = SYS_FLAGS | 0x1;
#define API_MAGIC 0x5A
enum ExtraOp { OP_NONE = 0, OP_FIRST, OP_FLAG = 0x10, OP_NEXT };
struct Desc {
    uint32_t slot;
    void* buf;
    uint32_t len;
};
"""

    cases = [
        ("identical constants, enums and structs", base_real, base_stub, 0),
        ("constexpr syscall value drift fails",
         base_real.replace("SYS_YIELD = 0x02", "SYS_YIELD = 0x07"), base_stub, 1),
        ("#define value drift fails",
         base_real.replace("0x5A", "0x5B"), base_stub, 1),
        ("enum value drift fails",
         base_real.replace("OP_FLAG = 0x10", "OP_FLAG = 0x20"), base_stub, 1),
        ("orphan SYS_ constant removed from real fails",
         base_real, base_stub.replace("#define API_MAGIC 0x5A", "#define API_MAGIC 0x5A\nconstexpr uint8_t SYS_REMOVED = 0x30;"), 1),
        ("struct field mismatch fails",
         base_real.replace("uint32_t slot; void* buf;", "uint32_t slot; void* data;"), base_stub, 1),
        ("real-only extra constant allowed (stub subset)",
         base_real + "\nconstexpr uint8_t SYS_EXTRA_REAL = 0x77;\n", base_stub, 0),
        ("non-SYS stub-only constant is warning only",
         base_real, base_stub + "\nconstexpr uint32_t STUB_LOCAL_MAX = 4;\n", 0),
    ]

    failed = 0
    with tempfile.TemporaryDirectory(prefix="abi_selftest_") as tmp:
        real_p = os.path.join(tmp, "syscall.hpp")
        stub_p = os.path.join(tmp, "stub_syscall.hpp")
        for name, real_t, stub_t, expected in cases:
            with open(real_p, "w", encoding="utf-8") as f:
                f.write(real_t)
            with open(stub_p, "w", encoding="utf-8") as f:
                f.write(stub_t)
            rc = check_files(stub_p, real_p)
            ok = (rc == expected)
            print(f"{'PASS' if ok else 'FAIL'} self-test [{name}]: exit={rc} (expected {expected})")
            if not ok:
                failed += 1

    if failed:
        print(f"ABI self-test FAILED ({failed} case(s))")
        return 1
    print("All syscall ABI self-tests passed (offline).")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(
        description="Compare tests/stubs/syscall.hpp ABI constants/structs with syscall/syscall.hpp."
    )
    parser.add_argument("--repo-root", default=DEFAULT_REPO_ROOT, help="repository root directory")
    parser.add_argument("--stub", default=None, help="path to stub syscall.hpp")
    parser.add_argument("--real", default=None, help="path to real syscall.hpp")
    parser.add_argument("--self-test", action="store_true", help="run offline self-tests and exit")
    args = parser.parse_args(argv)

    if args.self_test:
        return run_self_test()

    stub_path = args.stub or os.path.join(args.repo_root, "tests", "stubs", "syscall.hpp")
    real_path = args.real or os.path.join(args.repo_root, "syscall", "syscall.hpp")
    return check_files(stub_path, real_path)


if __name__ == "__main__":
    sys.exit(main())
