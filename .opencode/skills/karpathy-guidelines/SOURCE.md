# karpathy-guidelines — vendored source

This skill is vendored **locally and verbatim** for JitterLab so the project does not depend on a global install or network access at runtime.

| Field | Value |
|---|---|
| Upstream repository | https://github.com/multica-ai/andrej-karpathy-skills |
| Upstream skill path | `skills/karpathy-guidelines/SKILL.md` |
| Pinned commit | `2c606141936f1eeef17fa3043a72095b4765b9c2` |
| Installed | 2026-12-29 |
| Local skill ID | `karpathy-guidelines` (path-derived from the directory name) |
| License | MIT (declared in `SKILL.md` frontmatter and upstream `.claude-plugin/plugin.json`; upstream has no standalone LICENSE file at this commit) |
| Original author | forrestchang / Multica (`multica-ai`) |

## Vendored files

| File | Source | SHA-256 |
|---|---|---|
| `SKILL.md` | upstream `skills/karpathy-guidelines/SKILL.md` | `6e22cc54cb02a5e98ae42d06d9d7292db0c1b43894831b32879beb0166b2aea7` |
| `EXAMPLES.md` | upstream root `EXAMPLES.md` | `9bc0ba934077a0514bab0fc7a4ffad37ecd40bfddf57f29d0b8cef5e5b3d1f28` |

`SKILL.md` is copied byte-for-byte and must not be edited locally. Project-specific rules belong in `AGENTS.md`, not in the vendored skill.

## How OpenCode finds it

OpenCode automatically searches `.opencode/skills/<id>/SKILL.md` when the working directory is inside the project. Launch OpenCode from `/home/aman/projects/jitterlab` (or use it as the workspace root) and the skill is available as `karpathy-guidelines`. No `opencode.jsonc` entry is required.

OpenCode precedence puts project `.opencode/skills/<id>` above global `.config/opencode/skills` and `.agents/skills` for the same ID, so this copy wins when working in JitterLab.

## Updating

Do not update casually; a change to these guidelines is a decision. To update:

1. Fetch upstream and choose a new commit SHA.
2. Verify the diff and license.
3. Replace `SKILL.md` and `EXAMPLES.md` verbatim.
4. Update the commit/SHA-256 table above and record the change in `docs/PROGRESS.md`.
