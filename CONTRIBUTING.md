# Contributing to AuroraOS

Welcome to the AuroraOS project! This document outlines the contribution guidelines, branching rules, commit standards, and the C++ coding standards (based on the C++ Core Guidelines) that all developers and AI agents must follow.

## 1. Branching Model

AuroraOS uses `main` as the single long-lived integration branch (there is no separate `develop` branch):
- `main`: The main integration and stable branch, representing the latest release-ready state.
- `feature/*`: For developing new features. Branch off from `main` and merge back into `main` via pull request.
- `bugfix/*`: For fixing bugs. Branch off from `main` and merge back into `main` via pull request.
- `release/*`: For release preparation. Branch off from `main`; release tags (`v*`) are pushed only on `main` (or release commits merged back into `main`).

## 2. Commit Message Convention

Commits must follow the Conventional Commits format to clearly describe the changes:

**Format:**
```
<type>(<scope>): <subject>
```

**Types:**
- `feat`: A new feature
- `fix`: A bug fix
- `docs`: Documentation only changes
- `style`: Changes that do not affect the meaning of the code (white-space, formatting, etc.)
- `refactor`: A code change that neither fixes a bug nor adds a feature
- `perf`: A code change that improves performance
- `test`: Adding missing tests or correcting existing tests
- `chore`: Changes to the build process or auxiliary tools and libraries

**Defect traceability for `fix` commits (mandatory):**
- Every `fix` commit MUST reference its defect/issue identifier in the commit body or footer — either a GitHub issue trailer such as `Fixes #123` / `Closes #123` (or `Refs: #123` when partial) or a defect-ledger ID such as `Refs: KI-xxx` / `Refs: DS-xx`.
- The commit body (or PR description linked to the commit) MUST name the regression test(s) covering the fix (test name and file path, e.g. `KernelBugfixTest.IpcTimeout` in `tests/unit/test_kernel_bugfixes.cpp`) and report the test command/result actually run.
- Do not create unreferenced `TEMP` / `TEMP-DIAG` diagnostic commits without an issue/ledger reference and a tracked plan to clean them up.
- **Security bugs:** never file a public issue for a security vulnerability. Report it privately via GitHub Private Vulnerability Reporting: <https://github.com/JenTsao/AuroraOS/security/advisories/new> (see `SECURITY.md`).

**Example:**
```
fix(ipc): fix message size check

Reject oversized IPC payloads before copying into the sender buffer.

Fixes #123
Test: IpcMessageSizeTest.RejectsOversizedPayload (tests/unit/test_ipc.cpp)
```
- `fix(ipc): fix message size check` with `Fixes #123` and regression test reference (Correct)
- `Update code` or `fix(ipc): fix crash` with no defect ID and no regression test (Incorrect)

## 3. Pull Request Process

1. Ensure your code strictly follows the coding standards.
2. Add or update tests for your changes. Every bug-fix PR must include a regression test that fails before the fix and passes after it.
3. Update relevant documentation (e.g., `ARCHITECTURE.md`, `README.md`).
4. Submit a PR against the `main` branch using `.github/PULL_REQUEST_TEMPLATE.md`.
5. Fill out the PR template completely:
   - Change type and linked defect IDs (`Fixes #123` or `Refs: KI-xxx` / `DS-xx`) — mandatory for `fix` PRs.
   - Regression test names and paths added/updated.
   - Verification evidence: the exact `ctest` / script commands actually executed and their results (do not claim tests you did not run).
6. The PR must pass CI checks (builds, warning gates, static analysis, tests). Do not merge with failing required checks.
7. **Required status checks for branch protection (`main`):** branch protection rules live in GitHub repository settings rather than YAML, so maintainers MUST configure required status checks to block PR merges on both same-workflow and cross-workflow failures. Recommended required checks (job IDs and their check display names):
   - `build.yml`: `unit-tests`, `compiler-warnings` (matrix checks `Warnings (<board>)`), `compiler-warnings-host` (display name `Warnings (host tests)`), `cppcheck`, `clang-format`, `kconfig-matrix`, `sdk-template`, `firmware-size`, `arch-layers`, `gitleaks`, `build-lm3s6965`, `build-rv32`, `build-cortex-m7` (`compliance-check` only once its baseline gate is non-vacuous).
   - `driver_htl.yml` (cross-workflow gates — must be required so driver/HAL/board PRs cannot bypass them):
     - `driver-host-sanitizers` (display name `Driver Host Tests (ASAN + UBSAN)`)
     - `driver-concurrency-tsan` (display name `Driver Concurrency & Race Tests (TSAN)`)
     - `driver-htl-qemu-arm` (display name `Driver HTL / HIL - ARM Cortex-M3 (QEMU)`)
     - `driver-htl-qemu-rv32` (display name `Driver HTL / HIL - RISC-V RV32 (QEMU)`)
     - `driver-abi-compliance` (display name `Driver ABI & Architecture Compliance`)
   - `codeql.yml`: `codeql` (display name `CodeQL C/C++ (cross-file dataflow)`).
   - Note: matrix jobs report under their expanded matrix `name:` (e.g. `Warnings (lm3s6965-qb)`); select each matrix check (or use a non-matrix aggregate gate) when configuring branch protection rules.
8. Required code review focusing on:
   - Architecture impact
   - Security impact (capability and memory-isolation invariants)
   - Performance impact
   - Test coverage
   - Documentation synchronization

---

## 4. AuroraOS C++ Coding Standards

AuroraOS is written in modern C++ (C++17/20/23). All kernel modules, drivers, and low-level components must adhere to the following standards, derived from the [C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines).

### 4.1 Cross-Cutting Principles

1. **RAII everywhere:** Bind resource lifetime to object lifetime. Essential for kernel resource management and preventing leaks in drivers.
2. **Immutability by default:** Start with `const`/`constexpr`; mutability is the exception.
3. **Type safety:** Use the type system to prevent errors at compile time (e.g., strongly typed interfaces in procfs and device drivers).
4. **Express intent:** Names, types, and concepts should communicate purpose. Use `underscore_style` naming consistent with AuroraOS kernels.
5. **Minimize complexity:** Simple code is correct code. Avoid unnecessary abstractions.
6. **Value semantics over pointer semantics:** Prefer returning by value and scoped objects.

### 4.2 Philosophy & Interfaces

- **P.8:** Don't leak any resources (Use RAII).
- **P.10:** Prefer immutable data to mutable data.
- **I.2:** Avoid non-const global variables. No global state in kernel modules.
- **I.4:** Make interfaces precisely and strongly typed.
- **I.11:** Never transfer ownership by a raw pointer or reference.

**Example (Good):**
```cpp
struct PageFrame {
    explicit PageFrame(size_t order) noexcept
        : order_(order), flags_(0) {}
    ~PageFrame() = default;

    size_t order_ = 0;
    uint32_t flags_ = 0;  // immutable where possible
};
```

### 4.3 Functions

- **F.2:** A function should perform a single logical operation.
- **F.4:** If a function might be evaluated at compile time, declare it `constexpr`.
- **F.6:** If your function must not throw, declare it `noexcept`.
- **F.16:** For "in" parameters, pass cheaply-copied types by value and others by `const&`.
- **F.20/F.21:** For "out" values, prefer return values (returning structs) to output parameters.

### 4.4 Classes & Resource Management

- **Rule of Zero (C.20):** If you can avoid defining default operations (copy, move, destructor), do so. Let the compiler generate them.
- **Rule of Five (C.21):** If you define or delete any copy/move/destructor, handle them all.
- **R.1:** Manage resources automatically using RAII.
- **R.3:** A raw pointer (`T*`) is non-owning. Use it as an observer pointer.
- **R.10 / R.11:** Avoid `malloc()`, `free()`, `new`, and `delete`. Use smart pointers or scoped objects.
- **R.20:** Use `std::unique_ptr` or `std::shared_ptr` to represent ownership, preferring `std::unique_ptr`.

### 4.5 Variables & Initialization

- **ES.20:** Always initialize an object.
- **ES.23:** Prefer `{}` initializer syntax.
- **ES.25:** Declare objects `const` or `constexpr` unless modification is intended.
- **ES.45:** Avoid magic constants; use symbolic constants.
- **ES.47:** Use `nullptr` rather than `0` or `NULL`.

### 4.6 Error Handling

- **E.2:** Throw an exception (if exceptions are enabled for the subsystem) or return a Result type to signal that a function can't perform its assigned task.
- **E.6:** Use RAII to prevent leaks on failure.
- **E.12:** Use `noexcept` when throwing is impossible or unacceptable.
- **E.15:** Throw by value, catch by reference.

### 4.7 Standard Library & Enumerations

- **SL.1 / SL.2:** Use the standard library wherever possible (e.g., `std::array`, `std::vector`, `std::string`, `std::string_view`) where bare-metal constraints allow.
- **Enum.3:** Prefer `enum class` over plain `enum` for strong typing.
- **Enum.5:** Don't use ALL_CAPS for enumerators. Use `underscore_style` (e.g., `enum class Color { red, green, blue };`).

### 4.8 Concurrency

- **CP.20:** Use RAII for locks (e.g., `std::lock_guard`, `std::unique_lock`). Never use plain `lock()`/`unlock()`.
- **CP.21:** Use `std::scoped_lock` to acquire multiple mutexes to avoid deadlocks.
- **CP.44:** Always name your lock guards (e.g., `std::lock_guard<std::mutex> lock(mutex_);`).

### 4.9 Naming

- **SF.1:** Use `.cpp` for code files and `.h` for interface files.
- **SF.8:** Use `#include` guards for all `.h` files.
- **NL.8 / NL.10:** Use a consistent naming style. AuroraOS prefers `underscore_style` for variables, functions, and files. Use `PascalCase` for classes/structs where appropriate.
- **NL.9:** Use ALL_CAPS for macro names only.
