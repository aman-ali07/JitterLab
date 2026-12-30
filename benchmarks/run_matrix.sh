#!/usr/bin/env bash
# JitterLab benchmark matrix runner. Every artifact is produced by a real benchmark execution.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
# shellcheck source=benchmarks/common.sh
source "$SCRIPT_DIR/common.sh"

OUT="${JITTERLAB_RESULTS_DIR:-$JITTERLAB_STAGE_ROOT_DEFAULT}"
DURATION="${JITTERLAB_MATRIX_DURATION:-5}"
SEED="${JITTERLAB_MATRIX_SEED:-20261229}"

if ! [[ "$DURATION" =~ ^[0-9]+$ ]] || (( DURATION < 1 || DURATION > 600 )); then
  echo "error: JITTERLAB_MATRIX_DURATION must be an integer in [1, 600]" >&2
  exit 1
fi
if ! [[ "$SEED" =~ ^[0-9]+$ ]]; then
  echo "error: JITTERLAB_MATRIX_SEED must be an unsigned integer" >&2
  exit 1
fi

jitterlab_require_tmp_subdir "$OUT"
jitterlab_ensure_release_binary "$ROOT"
echo "binary: $BIN"

rm -rf -- "$OUT"
mkdir -p "$OUT"
COMMANDS="$OUT/commands.txt"
: > "$COMMANDS"

run_case() {
  local name="$1"
  shift
  local json="$OUT/${name}.json"
  local csv="$OUT/${name}.csv"
  local table="$OUT/${name}.txt"
  local -a cmd=("$BIN" benchmark --duration "$DURATION" --seed "$SEED" "$@" \
    --json-out "$json" --csv-out "$csv")
  printf '%s\n' "${cmd[*]}" >> "$COMMANDS"
  if ! "${cmd[@]}" > "$table" 2>&1; then
    echo "error: benchmark failed for $name; see $table" >&2
    tail -n 20 "$table" >&2 || true
    exit 1
  fi
  [[ -s "$json" ]] || { echo "missing JSON output for $name" >&2; exit 1; }
  [[ -s "$csv" ]] || { echo "missing CSV output for $name" >&2; exit 1; }
  jitterlab_validate_report "$BIN" "$json"
  echo "ok  $name"
}

python="$(jitterlab_python)"
CPU_MODEL="$(lscpu | awk -F: '/Model name/ {sub(/^ +/, "", $2); print $2; exit}' 2>/dev/null || true)"
if [[ -z "$CPU_MODEL" ]]; then
  CPU_MODEL="unknown"
fi
"$python" - "$OUT/environment.json" \
  "$(date -u +%Y-%m-%dT%H:%M:%SZ)" \
  "$(hostname)" \
  "$(uname -srmo)" \
  "$(nproc)" \
  "$CPU_MODEL" \
  "${CXX:-c++}" \
  "$(${CXX:-c++} --version | head -1)" \
  "$(cmake --version | head -1)" \
  "$(ninja --version)" \
  "Release" \
  "${JITTERLAB_SANITIZE:-none}" \
  "$BIN" \
  "$(sha256sum "$BIN" | awk '{print $1}')" \
  "$(git -C "$ROOT" rev-parse HEAD 2>/dev/null || echo unknown)" \
  "$(git -C "$ROOT" status --porcelain 2>/dev/null | wc -l)" \
  "$DURATION" \
  "$SEED" <<'PY'
import json
import sys

(
    out_path,
    generated_utc,
    hostname,
    uname_text,
    cpu_count,
    cpu_model,
    cxx,
    compiler,
    cmake_version,
    ninja_version,
    cmake_build_type,
    sanitize,
    binary,
    binary_sha256,
    git_commit,
    git_dirty,
    matrix_duration_s,
    matrix_seed,
) = sys.argv[1:]

document = {
    "generated_utc": generated_utc,
    "hostname": hostname,
    "uname": uname_text,
    "cpu_count": int(cpu_count),
    "cpu_model": cpu_model,
    "cxx": cxx,
    "compiler": compiler,
    "cmake": cmake_version,
    "ninja": ninja_version,
    "cmake_build_type": cmake_build_type,
    "sanitize": sanitize,
    "binary": binary,
    "binary_sha256": binary_sha256,
    "git_commit": git_commit,
    "git_dirty": int(git_dirty),
    "matrix_duration_s": int(matrix_duration_s),
    "matrix_seed": int(matrix_seed),
}
with open(out_path, "w", encoding="utf-8") as handle:
    json.dump(document, handle, indent=2, sort_keys=True)
    handle.write("\n")
PY

echo "running matrix: duration=${DURATION}s seed=${SEED} -> ${OUT}"

# Baseline and the FR-03 impairment points (raw topology).
run_case baseline_raw --rate 1000 --payload 256
run_case loss_1_raw --rate 1000 --payload 256 --loss 1
run_case loss_2_raw --rate 1000 --payload 256 --loss 2
run_case loss_5_raw --rate 1000 --payload 256 --loss 5
run_case loss_10_raw --rate 1000 --payload 256 --loss 10
run_case jitter_20_raw --rate 1000 --payload 256 --jitter 20
run_case reorder_10_raw --rate 1000 --payload 256 --reorder 10
run_case burst_loss_5_len_4_raw --rate 1000 --payload 256 --burst-loss 5 --burst-length 4

# Rate and payload factors.
run_case rate_100_raw --rate 100 --payload 256
run_case rate_5000_raw --rate 5000 --payload 256
run_case payload_64_raw --rate 1000 --payload 64
run_case payload_1000_raw --rate 1000 --payload 1000
run_case payload_1428_raw --rate 1000 --payload 1428

# Raw vs buffered comparison factor with fixed traffic/impairment/seed.
IMPAIR=(--rate 1000 --payload 256 --loss 5 --jitter 20 --reorder 10)
run_case compare_raw "${IMPAIR[@]}"
run_case compare_buffered_delay_20 "${IMPAIR[@]}" --playout-delay 20
run_case compare_buffered_delay_40 "${IMPAIR[@]}" --playout-delay 40
run_case compare_buffered_delay_80 "${IMPAIR[@]}" --playout-delay 80

# Capacity factor (buffered).
run_case capacity_64_buffered --rate 1000 --payload 256 --loss 5 --jitter 20 --reorder 10 \
  --playout-delay 40 --buffer-capacity 64
run_case capacity_4096_buffered --rate 1000 --payload 256 --loss 5 --jitter 20 --reorder 10 \
  --playout-delay 40 --buffer-capacity 4096
run_case capacity_65536_buffered --rate 1000 --payload 256 --loss 5 --jitter 20 --reorder 10 \
  --playout-delay 40 --buffer-capacity 65536

# Reproducibility: same baseline config and seed as baseline_raw; config and planned counts must match.
run_case repro_baseline_raw --rate 1000 --payload 256
jitterlab_compare_plans "$OUT/baseline_raw.json" "$OUT/repro_baseline_raw.json"

echo "matrix complete: $(grep -c ' benchmark ' "$COMMANDS") runs"
