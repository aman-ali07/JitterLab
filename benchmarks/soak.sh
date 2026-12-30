#!/usr/bin/env bash
# Opt-in long-run soak: runs Loopback.LongRunOptIn and records its output under /tmp/opencode.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=benchmarks/common.sh
source "$SCRIPT_DIR/common.sh"

LOG="${JITTERLAB_SOAK_LOG:-$JITTERLAB_STAGE_ROOT_DEFAULT/soak.log}"
jitterlab_require_tmp_subdir "$LOG"
mkdir -p "$(dirname "$LOG")"

TEST_BIN="${JITTERLAB_TEST_BIN:-}"
if [[ -z "$TEST_BIN" ]]; then
  for candidate in \
    /tmp/opencode/jitterlab-build-release/jitterlab_tests \
    /tmp/opencode/jitterlab-build/jitterlab_tests; do
    if [[ -x "$candidate" ]]; then
      TEST_BIN="$candidate"
      break
    fi
  done
fi
if [[ -z "$TEST_BIN" || ! -x "$TEST_BIN" ]]; then
  echo "error: test binary not found; build jitterlab_tests or set JITTERLAB_TEST_BIN" >&2
  exit 1
fi

export JITTERLAB_LONG_RUN=1
if [[ -n "${JITTERLAB_LONG_RUN_DURATION:-}" ]]; then
  export JITTERLAB_LONG_RUN_DURATION
fi

echo "running Loopback.LongRunOptIn with $TEST_BIN (duration=${JITTERLAB_LONG_RUN_DURATION:-10}s, log: $LOG)"
set +e
"$TEST_BIN" --gtest_filter='Loopback.LongRunOptIn' --gtest_color=no 2>&1 | tee "$LOG"
status=${PIPESTATUS[0]}
set -e
exit "$status"
