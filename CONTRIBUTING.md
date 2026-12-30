# Contributing to JitterLab

Thanks for taking a look at JitterLab. Issues, bug reports, documentation fixes,
and focused pull requests are welcome.

## Before you start

Read [`README.md`](README.md), [`docs/NON_GOALS.md`](docs/NON_GOALS.md), and
[`AGENTS.md`](AGENTS.md). JitterLab v1 is a loopback-only measurement engine;
it intentionally does **not** claim production RTP, guaranteed delivery, packet
recovery, congestion control, or hardware acceleration. Please keep changes
inside that scope unless an accepted ADR in [`docs/DECISIONS.md`](docs/DECISIONS.md)
changes it.

## Development setup

Requirements: Linux, CMake ≥ 3.20, Ninja, a C++17 compiler, and Python 3 for
the benchmark scripts. GoogleTest is fetched at a pinned version when not
installed system-wide. Presets build under `/tmp/opencode` so the repository
stays clean.

```sh
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
```

Sanitizer gates:

```sh
cmake --preset asan-ubsan
cmake --build --preset asan-ubsan
ctest --preset asan-ubsan

cmake --preset tsan
cmake --build --preset tsan
setarch "$(uname -m)" -R ctest --preset tsan   # required on some kernels
```

## What a good contribution looks like

- **Small and scoped.** One behavior change per pull request; no unrelated
  refactors or speculative abstractions.
- **Tested.** New behavior needs a test that fails before the change and passes
  after. If a test was never observed red, say so in the pull request.
- **Honest.** Never hardcode or fabricate benchmark/demo numbers. Simulated
  impairment and observed wire metrics stay in separate labelled fields.
- **Boundary-validated.** Reject invalid input loudly; do not swallow errors or
  add unbounded state.
- **Documented.** Update the relevant spec under `docs/` when behavior or an
  interface changes, and record observed evidence in `docs/PROGRESS.md` when
  running a verification gate.
- **Formatted to match the code.** C++17, project targets compile with `-Werror`
  (`-Wall -Wextra -Wpedantic`), no new dependencies without pinning and a clear
  justification.

## Pull request checklist

- [ ] The diff matches the stated change; nothing extra.
- [ ] Tests were run and the exact command/result is in the PR description.
- [ ] New/changed behavior has a test (red→green or explicitly noted).
- [ ] Docs/ADRs updated if interfaces or behavior changed.
- [ ] No fabricated metrics, swallowed errors, hardcoded secrets, or unbounded state.
- [ ] If AI tools were used, disclose how they were used and confirm you
      understand and verified the change.

## Reporting bugs

Open an issue with the platform/toolchain, exact command, expected vs. actual
result, and any relevant log or report excerpt. Do not attach secrets or private
data. For security issues, follow [`SECURITY.md`](SECURITY.md) instead.

## License

By contributing, you agree that your contributions are licensed under the
[MIT License](LICENSE).
