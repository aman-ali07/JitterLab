#!/usr/bin/env bash
# Shared helpers for the JitterLab benchmark scripts. Sourced, never executed directly.

# Default scratch staging root for benchmark/evaluation artifacts (never inside /home).
JITTERLAB_STAGE_ROOT_DEFAULT="/tmp/opencode/jitterlab-results"

# Refuse destructive paths outside the approved /tmp/opencode scratch area.
jitterlab_require_tmp_subdir() {
  local path="$1"
  local resolved
  if [[ -z "$path" ]]; then
    echo "error: refusing to use an empty path" >&2
    return 1
  fi
  if ! resolved="$(realpath -m -- "$path")"; then
    echo "error: invalid path: $path" >&2
    return 1
  fi
  case "$resolved" in
    /tmp/opencode/*) ;;
    *)
      echo "error: refusing to use path outside /tmp/opencode: $path (resolved: $resolved)" >&2
      return 1
      ;;
  esac
}

jitterlab_python() {
  if [[ -n "${JITTERLAB_PYTHON:-}" ]]; then
    printf '%s\n' "$JITTERLAB_PYTHON"
  elif [[ -x /usr/bin/python3 ]]; then
    printf '%s\n' /usr/bin/python3
  else
    command -v python3
  fi
}

# Resolve BIN (default: Release build under /tmp/opencode) and build it if missing or
# JITTERLAB_REBUILD=1. Sets BUILD_DIR and BIN for the caller.
jitterlab_ensure_release_binary() {
  local root="$1"
  : "${JITTERLAB_BUILD_DIR:=/tmp/opencode/jitterlab-build-release}"
  BUILD_DIR="$JITTERLAB_BUILD_DIR"
  BIN="${JITTERLAB_BIN:-$BUILD_DIR/jitterlab}"
  if [[ -x "$BIN" && "${JITTERLAB_REBUILD:-0}" != "1" ]]; then
    return 0
  fi
  if [[ "${JITTERLAB_SKIP_BUILD:-0}" == "1" ]]; then
    echo "error: jitterlab binary not found or not executable: $BIN" >&2
    return 1
  fi
  if [[ "$BIN" != "$BUILD_DIR/jitterlab" ]]; then
    echo "error: cannot rebuild custom JITTERLAB_BIN '$BIN'; build it or unset JITTERLAB_REBUILD" >&2
    return 1
  fi
  echo "building Release binary in $BUILD_DIR"
  mkdir -p "$BUILD_DIR"
  local log="$BUILD_DIR/build.log"
  if ! cmake -S "$root" -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release > "$log" 2>&1 ||
     ! cmake --build "$BUILD_DIR" --target jitterlab >> "$log" 2>&1; then
    echo "error: Release build failed; see $log" >&2
    tail -n 30 "$log" >&2 || true
    return 1
  fi
  if [[ ! -x "$BIN" ]]; then
    echo "error: build did not produce $BIN" >&2
    return 1
  fi
}

# A completed report must pass schema, status, and accounting validation.
jitterlab_validate_report() {
  local bin="$1"
  local json="$2"
  if ! "$bin" report --input "$json" --format json >/dev/null; then
    echo "error: report validation failed for $json" >&2
    return 1
  fi
}

# Compare the full config block and deterministic planned counts of two reports.
jitterlab_compare_plans() {
  local first="$1"
  local second="$2"
  local python
  python="$(jitterlab_python)"
  "$python" - "$first" "$second" <<'PY'
import json
import sys


def summary(path):
    with open(path, "r", encoding="utf-8") as handle:
        doc = json.load(handle)
    traffic = doc["traffic"]
    return {
        "config": doc["config"],
        "offered": traffic["offered"],
        "planned_loss_drops": traffic["planned_loss_drops"],
        "planned_burst_drops": traffic["planned_burst_drops"],
        "planned_reorder_eligible_pairs": traffic["planned_reorder_eligible_pairs"],
        "planned_reorder_pairs": traffic["planned_reorder_pairs"],
    }


first = summary(sys.argv[1])
second = summary(sys.argv[2])
if first == second:
    print(
        "config and planned counts identical: offered=%d planned_loss_drops=%d "
        "planned_burst_drops=%d planned_reorder_eligible_pairs=%d "
        "planned_reorder_pairs=%d"
        % (
            first["offered"],
            first["planned_loss_drops"],
            first["planned_burst_drops"],
            first["planned_reorder_eligible_pairs"],
            first["planned_reorder_pairs"],
        )
    )
    sys.exit(0)
print("config/plan mismatch between %s and %s:" % (sys.argv[1], sys.argv[2]), file=sys.stderr)
for key in (
    "config",
    "offered",
    "planned_loss_drops",
    "planned_burst_drops",
    "planned_reorder_eligible_pairs",
    "planned_reorder_pairs",
):
    if first[key] != second[key]:
        print("  %s: %r != %r" % (key, first[key], second[key]), file=sys.stderr)
sys.exit(1)
PY
}
