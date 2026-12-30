#!/usr/bin/env bash
# JitterLab live demo: Release build, raw baseline, buffered candidate, report/compare, reproducibility.
# All numbers shown come from live runs executed by this script.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
# shellcheck source=benchmarks/common.sh
source "$SCRIPT_DIR/common.sh"

OUT="${JITTERLAB_DEMO_OUT:-$JITTERLAB_STAGE_ROOT_DEFAULT/demo}"
DURATION="${JITTERLAB_DEMO_DURATION:-15}"
SEED="${JITTERLAB_DEMO_SEED:-20261229}"
RATE=1000

step() { printf '\n=== %s ===\n' "$*"; }

jitterlab_require_tmp_subdir "$OUT"

if ! [[ "$DURATION" =~ ^[0-9]+$ ]]; then
  echo "error: JITTERLAB_DEMO_DURATION must be an integer number of seconds" >&2
  exit 1
fi
if (( DURATION < 1 )); then
  DURATION=1
fi
if (( DURATION > 60 )); then
  DURATION=60
fi

if [[ "${JITTERLAB_DEMO_SKIP_BUILD:-0}" == "1" ]]; then
  export JITTERLAB_SKIP_BUILD=1
fi
jitterlab_ensure_release_binary "$ROOT"
echo "binary: $BIN"

rm -rf -- "$OUT"
mkdir -p "$OUT"

step "1/5 Raw baseline: real UDP loopback, sender-side impairment (loss 5%, jitter 20ms, reorder 10%)"
"$BIN" benchmark --rate "$RATE" --duration "$DURATION" --payload 256 --seed "$SEED" \
  --loss 5 --jitter 20 --reorder 10 \
  --json-out "$OUT/raw.json" --csv-out "$OUT/raw.csv"

step "2/5 Buffered candidate: same traffic/seed/impairment, playout delay 40ms"
"$BIN" benchmark --rate "$RATE" --duration "$DURATION" --payload 256 --seed "$SEED" \
  --loss 5 --jitter 20 --reorder 10 --playout-delay 40 \
  --json-out "$OUT/buffered.json" --csv-out "$OUT/buffered.csv"

step "3/5 Validate saved JSON reports and render the canonical buffered report"
jitterlab_validate_report "$BIN" "$OUT/raw.json"
jitterlab_validate_report "$BIN" "$OUT/buffered.json"
"$BIN" report --input "$OUT/buffered.json"

step "4/5 Compare baseline vs candidate"
"$BIN" report --input "$OUT/buffered.json" --compare "$OUT/raw.json"

step "5/5 Reproducibility: repeat the raw run with the same seed and compare config + planned counts"
"$BIN" benchmark --rate "$RATE" --duration "$DURATION" --payload 256 --seed "$SEED" \
  --loss 5 --jitter 20 --reorder 10 \
  --json-out "$OUT/raw_repeat.json" >/dev/null
jitterlab_validate_report "$BIN" "$OUT/raw_repeat.json"
jitterlab_compare_plans "$OUT/raw.json" "$OUT/raw_repeat.json"

echo
echo "Demo artifacts: $OUT"
echo "Note: configured impairment is simulated at the sender before sendto; observed counters and"
echo "timing are measured from real loopback UDP and the monotonic clock. Buffering trades added"
echo "latency and possible late/expired drops for ordering; it is not universally better."
