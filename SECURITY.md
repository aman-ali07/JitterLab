# Security Policy

## Supported versions

Security fixes are provided for the latest tagged release (currently `v1.x`).

| Version | Supported |
|---|---|
| 1.x | ✅ |
| < 1.0 | ❌ |

## Reporting a vulnerability

Please **do not** open a public issue for security problems. Use GitHub's
private vulnerability reporting:

https://github.com/aman-ali07/JitterLab/security/advisories/new

Include the affected version/commit, platform and toolchain, reproduction steps
or a proof-of-concept, and the impact you believe it has. You should receive an
acknowledgement within a few days; please allow time for a fix before public
disclosure.

## Scope

JitterLab is a loopback-only measurement engine and is explicitly **not** a
production transport (see [`docs/NON_GOALS.md`](docs/NON_GOALS.md)). Still in
scope:

- Memory safety issues, undefined behavior, or data races in the engine.
- Parsing/validation defects that accept malformed JSON, CSV, CLI input, or wire
  packets contrary to the documented contracts.
- Report integrity/accounting errors that could misrepresent measured results.
- Accidental writes outside the documented `/tmp/opencode` staging area.

Out of scope: claims that the project lacks production RTP features, congestion
control, packet recovery, or non-loopback networking — those are documented
non-goals, not vulnerabilities.

## Safe harbor

Good-faith research that follows this policy will not be pursued or reported as
malicious. Please avoid privacy violations, data destruction, and disruption of
other users' systems.
