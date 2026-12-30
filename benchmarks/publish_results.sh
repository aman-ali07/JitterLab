#!/usr/bin/env bash
# Publish only the allowlisted, verified matrix staging bundle into benchmarks/results/v1/.
# Source defaults to /tmp/opencode/jitterlab-results (JITTERLAB_RESULTS_DIR) and must be under
# /tmp/opencode. No arbitrary files are copied; every report is validated with
# `jitterlab report` and bound to its SHA-256 in manifest.json.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
# shellcheck source=benchmarks/common.sh
source "$SCRIPT_DIR/common.sh"

if [[ $# -gt 1 ]]; then
  echo "usage: benchmarks/publish_results.sh [SOURCE_DIR]" >&2
  exit 1
fi

SRC="${1:-${JITTERLAB_RESULTS_DIR:-$JITTERLAB_STAGE_ROOT_DEFAULT}}"
jitterlab_require_tmp_subdir "$SRC"

RUN_NAMES=(
  baseline_raw
  loss_1_raw
  loss_2_raw
  loss_5_raw
  loss_10_raw
  jitter_20_raw
  reorder_10_raw
  burst_loss_5_len_4_raw
  rate_100_raw
  rate_5000_raw
  payload_64_raw
  payload_1000_raw
  payload_1428_raw
  compare_raw
  compare_buffered_delay_20
  compare_buffered_delay_40
  compare_buffered_delay_80
  capacity_64_buffered
  capacity_4096_buffered
  capacity_65536_buffered
  repro_baseline_raw
)

jitterlab_ensure_release_binary "$ROOT"
echo "validating source bundle: $SRC (binary: $BIN)"

for required in environment.json commands.txt; do
  if [[ ! -s "$SRC/$required" ]]; then
    echo "error: missing or empty required staging file: $SRC/$required" >&2
    exit 1
  fi
done

for name in "${RUN_NAMES[@]}"; do
  for ext in json csv; do
    file="$SRC/${name}.${ext}"
    if [[ ! -s "$file" ]]; then
      echo "error: missing or empty allowlisted staging file: $file" >&2
      exit 1
    fi
  done
  jitterlab_validate_report "$BIN" "$SRC/${name}.json"
done

python="$(jitterlab_python)"
BIN_SHA256="$(sha256sum "$BIN" | awk '{print $1}')"
"$python" - "$SRC/environment.json" "$BIN_SHA256" <<'PY'
import json
import sys

path, binary_sha256 = sys.argv[1], sys.argv[2]
with open(path, "r", encoding="utf-8") as handle:
    env = json.load(handle)
if not isinstance(env, dict):
    raise SystemExit("error: environment.json must contain a JSON object")
required = (
    "generated_utc",
    "hostname",
    "uname",
    "cpu_count",
    "cpu_model",
    "cxx",
    "compiler",
    "cmake",
    "ninja",
    "cmake_build_type",
    "sanitize",
    "binary",
    "binary_sha256",
    "git_commit",
    "git_dirty",
    "matrix_duration_s",
    "matrix_seed",
)
for key in required:
    if key not in env:
        raise SystemExit("error: environment.json missing key: %s" % key)
if env.get("cmake_build_type") != "Release":
    raise SystemExit("error: environment.json is not from a Release build")
if env.get("sanitize") != "none":
    raise SystemExit("error: environment.json sanitizer selection is not none")
if env.get("binary_sha256") != binary_sha256:
    raise SystemExit("error: environment.json binary_sha256 does not match Release binary")
PY

command_count="$(grep -c ' benchmark ' "$SRC/commands.txt" || true)"
if [[ "$command_count" -ne "${#RUN_NAMES[@]}" ]]; then
  echo "error: commands.txt has $command_count benchmark lines; expected ${#RUN_NAMES[@]}" >&2
  exit 1
fi

STAGE="$(mktemp -d /tmp/opencode/jitterlab-publish-XXXXXX)"
cleanup() {
  rm -rf -- "$STAGE"
}
trap cleanup EXIT

cp -- "$SRC/environment.json" "$STAGE/environment.json"
cp -- "$SRC/commands.txt" "$STAGE/commands.txt"
for name in "${RUN_NAMES[@]}"; do
  cp -- "$SRC/${name}.json" "$STAGE/${name}.json"
  cp -- "$SRC/${name}.csv" "$STAGE/${name}.csv"
done

"$python" - "$STAGE" "${RUN_NAMES[@]}" <<'PY'
import datetime
import hashlib
import json
import os
import sys

stage = sys.argv[1]
run_names = sys.argv[2:]


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


files = []
for name in ["environment.json", "commands.txt"]:
    files.append({"path": name, "sha256": sha256_file(os.path.join(stage, name))})
reports = []
for name in run_names:
    report_file = name + ".json"
    csv_file = name + ".csv"
    report_sha = sha256_file(os.path.join(stage, report_file))
    csv_sha = sha256_file(os.path.join(stage, csv_file))
    files.append({"path": report_file, "sha256": report_sha})
    files.append({"path": csv_file, "sha256": csv_sha})
    reports.append(
        {
            "report_file": report_file,
            "report_sha256": report_sha,
            "csv_file": csv_file,
            "csv_sha256": csv_sha,
        }
    )

files.sort(key=lambda entry: entry["path"])
manifest = {
    "schema_version": 1,
    "bundle": "benchmarks/results/v1",
    "generated_utc": datetime.datetime.now(datetime.timezone.utc).strftime(
        "%Y-%m-%dT%H:%M:%SZ"
    ),
    "files": files,
    "reports": reports,
}
with open(os.path.join(stage, "manifest.json"), "w", encoding="utf-8") as handle:
    json.dump(manifest, handle, indent=2, sort_keys=True)
    handle.write("\n")
PY

verify_bundle() {
  local directory="$1"
  "$python" - "$directory" <<'PY'
import hashlib
import json
import os
import sys

directory = sys.argv[1]


def sha256_file(path):
    digest = hashlib.sha256()
    with open(path, "rb") as handle:
        for chunk in iter(lambda: handle.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


with open(os.path.join(directory, "manifest.json"), "r", encoding="utf-8") as handle:
    manifest = json.load(handle)


def safe_name(name):
    return (
        isinstance(name, str)
        and name
        and "/" not in name
        and "\\" not in name
        and name not in (".", "..")
        and ".." not in name.split(".")
    )


allowed = {"environment.json", "commands.txt"}
for entry in manifest.get("files", []):
    path = entry.get("path")
    if not safe_name(path):
        raise SystemExit("error: unsafe manifest path: %r" % (path,))
    allowed.add(path)
    actual = sha256_file(os.path.join(directory, path))
    if actual != entry.get("sha256"):
        raise SystemExit("error: SHA-256 mismatch for %s" % path)

report_names = set()
for report in manifest.get("reports", []):
    report_file = report.get("report_file")
    report_sha = report.get("report_sha256")
    csv_file = report.get("csv_file")
    csv_sha = report.get("csv_sha256")
    for name in (report_file, csv_file):
        if not safe_name(name) or name not in allowed:
            raise SystemExit("error: report file not in allowlisted manifest: %r" % (name,))
    if "." not in report_file or "." not in csv_file:
        raise SystemExit("error: malformed report/csv binding")
    report_names.add(report_file)
    if sha256_file(os.path.join(directory, report_file)) != report_sha:
        raise SystemExit("error: report_sha256 mismatch for %s" % report_file)
    if sha256_file(os.path.join(directory, csv_file)) != csv_sha:
        raise SystemExit("error: csv_sha256 mismatch for %s" % csv_file)

for name in os.listdir(directory):
    if name == "manifest.json":
        continue
    if name not in allowed:
        raise SystemExit("error: unexpected file in bundle: %s" % name)
if len(report_names) != 21:
    raise SystemExit("error: expected 21 bound reports, found %d" % len(report_names))
PY
}

verify_bundle "$STAGE"

DEST="$ROOT/benchmarks/results/v1"
EXPECTED_DEST="$ROOT/benchmarks/results/v1"
if [[ "$DEST" != "$EXPECTED_DEST" ]]; then
  echo "error: refusing to publish to unexpected destination: $DEST" >&2
  exit 1
fi
rm -rf -- "$DEST"
mkdir -p "$DEST"

cp -- "$STAGE/manifest.json" "$DEST/manifest.json"
cp -- "$STAGE/environment.json" "$DEST/environment.json"
cp -- "$STAGE/commands.txt" "$DEST/commands.txt"
for name in "${RUN_NAMES[@]}"; do
  cp -- "$STAGE/${name}.json" "$DEST/${name}.json"
  cp -- "$STAGE/${name}.csv" "$DEST/${name}.csv"
done

verify_bundle "$DEST"
echo "published verified bundle: $DEST (${#RUN_NAMES[@]} reports + CSVs)"
