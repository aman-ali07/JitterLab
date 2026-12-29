# JitterLab Progress Board

> Live coordination file. The orchestrator is the only writer while multiple agents are active. Solo agents may update their own claim and evidence row.
> Last updated: 2026-12-29

## Current state

- **Phase:** Planning artifacts complete; implementation not started.
- **Current milestone:** M0 — Skeleton (`docs/ROADMAP.md`).
- **Code status:** No `CMakeLists.txt`, C++ source, build, or tests exist yet.
- **Docs status:** README, AGENTS, and domain docs present under `jitterlab/`.

## Milestone status

| Milestone | Status | Gate evidence |
|---|---|---|
| M0 Skeleton | Not started | — |
| M1 Pure core (protocol + metrics) | Not started | — |
| M2 Impairment planner | Not started | — |
| M3 Jitter buffer | Not started | — |
| M4 Transport + runtime + loopback | Not started | — |
| M5 CLI + benchmark + report | Not started | — |
| M6 Hardening + deliverables | Not started | — |

## Active claims

| Agent | Milestone/Task | Owned files | Status | Started |
|---|---|---|---|---|
| — | — | — | — | — |

Status values: `claimed`, `in-progress`, `review`, `blocked`, `done`.

## Ready queue (next tasks)

1. **M0-T1** — Create `CMakeLists.txt` (C++17, `jitterlab_core`, `jitterlab` binary, tests option, sanitizer option) and directory skeleton. Gate: clean configure/build from `/tmp/opencode/jitterlab-build`.
2. **M0-T2** — Resolve GoogleTest: `find_package(GTest CONFIG QUIET)` then pinned FetchContent fallback (ADR-013); add one smoke test. Gate: `ctest` runs it; record whether dependency came from system or FetchContent.
3. **M1-T1** — Implement `protocol.hpp/.cpp`: header encode/decode/validate + modular sequence comparison. Gate: golden byte vector + malformed/wrap tests.
4. **M1-T2** — Implement pure metric helpers in `metrics.hpp/.cpp`: nearest-rank percentile, latency stats, jitter recurrence, throughput. Gate: hand-computed tests.
5. **M2-T1** — Implement keyed RNG + impairment planner per `IMPAIRMENT.md`. Gate: fixed-seed decision tests.

Do not claim M1+ runtime tasks until M0 is gated and interfaces are frozen by the orchestrator.

## Frozen interfaces

None yet. The orchestrator must freeze public header signatures from `docs/PROTOCOL.md`, `docs/IMPAIRMENT.md`, `docs/METRICS_AND_REPORTS.md`, and `docs/ARCHITECTURE.md` before releasing parallel lanes A–D.

## Blockers and environment risks

| Blocker/risk | Impact | Mitigation / owner |
|---|---|---|
| GoogleTest not installed; `sudo` needs password | M0 test build | CMake `find_package` + pinned `FetchContent` (network verified reachable) or user installs `libgtest-dev`; ADR-013 |
| `/home` ~99% full (~2 GB free) | Build/test artifacts could fill home | Build only in `/tmp/opencode/jitterlab-build*`; never check build dirs into project |
| No Wireshark/tshark; capture needs root | Packet-capture deliverable | Optional manual capture only; automated tests stay unprivileged loopback; a Lua dissector is deferred |
| No Valgrind | Memory/leak evidence | ASan/UBSan/TSan build variants |
| `python3` on PATH is a Hermes venv without matplotlib | Optional visualization | Use `/usr/bin/python3` only if a Python script needs matplotlib; v1 does not require plots |

## Evidence log

Append entries with date, agent, command, and observed result. Never write a planned check as passed.

| Date | Agent | Action | Evidence |
|---|---|---|---|
| 2026-12-29 | orchestrator | Planning swarm completed (6 explorers + architecture reviewer) | Findings synthesized; no files modified during planning |
| 2026-12-29 | orchestrator | Renamed PRD to JitterLab and created docs pack | `grep` shows 0 legacy-name occurrences in `PRD.md`; docs copied to `jitterlab/docs/PRD.md` |
| 2026-12-29 | orchestrator | Audited and cleaned `/tmp` scratch data | Removed `/tmp/opencode/resume` (~351 MB scratch venv/artifacts, no open file handles); `/tmp` dropped from ~375 MB to ~24 MB |

## Handoff log

### 2026-12-29 — Orchestrator — planning/docs bootstrap

```text
Task: Planning swarm, rename to JitterLab, docs/orchestration pack, /tmp cleanup
Status: done
Files changed: PRD.md (renamed), jitterlab/README.md, jitterlab/AGENTS.md, jitterlab/docs/*.md; removed /tmp/opencode/resume
Behavior: Docs-only scaffold; no engine code written
Evidence:
  - find/swarm results → design decisions captured in docs/DECISIONS.md
  - grep PRD.md → 0 remaining legacy-name occurrences
  - du -sh /tmp → ~24M after cleanup (was ~375M)
Known limits / never-seen-red: No build or tests exist yet; all implementation gates remain open
Docs updated: all docs listed in README
Next recommended task: M0-T1 (CMake skeleton) then M0-T2 (GTest + smoke test)
```

## Update template

```text
### YYYY-MM-DD — <Agent/Role> — <Task ID/title>
Task:
Status: done | partial | blocked
Files changed:
Behavior:
Evidence:
  - <command> → <observed result>
Known limits / never-seen-red:
Docs updated:
Next recommended task:
```
