#!/usr/bin/env bash
# ==============================================================================
# Script: run_wdbench_paths_benchmark.sh
# Purpose: Benchmark Raw Ring vs Ring + 2 Filters (SP + PO) on WDBench Paths
#
# Memory Safety:
# - Designed specifically for remote execution on machines with ~31 GiB RAM.
# - Loads the 15.5 GB Ring index exactly once; filters are mapped in <500 MB.
# - Enforces virtual memory limit via ulimit to prevent any system freeze/thrash.
# ==============================================================================

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

# Configurable parameters (override via env variables or arguments)
WDBENCH_DIR="${1:-${WDBENCH_DIR:-$HOME/msc/wdbench}}"
STRATEGY="${STRATEGY:-nodewise}" # nodewise or selective
RESULT_LIMIT="${RESULT_LIMIT:-1000000}"
TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-10}"
MAX_QUERIES="${MAX_QUERIES:-0}" # 0 = run all 660 queries; e.g. 50 for quick test
ONLY_BOUNDED="${ONLY_BOUNDED:-0}" # 1 = skip 2-variable queries (avoids unbounded expansions)
OUTPUT_DIR="${OUTPUT_DIR:-${WDBENCH_DIR}/results}"
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
OUTPUT_CSV="${OUTPUT_DIR}/paths_benchmark_${STRATEGY}_${TIMESTAMP}.csv"

INDEX_PATH="${WDBENCH_DIR}/truthy_direct_properties.dat.ring"
P_PATH="${WDBENCH_DIR}/truthy_direct_properties.dat.P"
SO_PATH="${WDBENCH_DIR}/paths_entities.SO"
QUERIES_PATH="${WDBENCH_DIR}/WDBench/Queries/paths.txt"
SP_FILTER="${WDBENCH_DIR}/paths.sp.binfuse"
PO_FILTER="${WDBENCH_DIR}/paths.po.binfuse"
BENCH_BIN="${REPO_DIR}/build/bench/bench_wdbench_paths"
BUILD_FILTERS_BIN="${REPO_DIR}/build/bench/build_paths_filters"

echo "======================================================================"
echo "          WDBench Paths Benchmark: Raw Ring vs Ring + 2 Filters        "
echo "======================================================================"
echo "  WDBench Directory:  ${WDBENCH_DIR}"
echo "  Queries File:       ${QUERIES_PATH}"
echo "  Strategy:           ${STRATEGY}"
echo "  Result Limit:       ${RESULT_LIMIT}"
echo "  Timeout per Query:  ${TIMEOUT_SECONDS}s"
echo "  Queries to Run:     $([ "${MAX_QUERIES}" -eq 0 ] && echo "All (660)" || echo "${MAX_QUERIES}")"
echo "  Results CSV:        ${OUTPUT_CSV}"
echo "======================================================================"

# 1. Memory Safety Check
echo -e "\n[System Memory Check]"
free -h
AVAILABLE_KB=$(awk '/MemAvailable/ {print $2}' /proc/meminfo)
if [ "${AVAILABLE_KB}" -lt 16000000 ]; then
    echo "WARNING: Less than 16 GB of available RAM detected (${AVAILABLE_KB} KB)."
    echo "The Ring index requires ~15.5 GB. Execution may experience memory pressure."
    read -r -p "Do you want to proceed anyway? [y/N] " response
    case "$response" in
        [yY][eE][sS]|[yY]) ;;
        *) echo "Aborted by user."; exit 1 ;;
    esac
else
    echo "Memory check PASSED: $(awk '/MemAvailable/ {printf "%.1f GB", $2/1048576}' /proc/meminfo) available."
fi

# Set virtual memory limit (28 GB) as hard safety net against any remote OOM lockup
ulimit -v 29360128 || true

# 2. Check Prerequisites
mkdir -p "${OUTPUT_DIR}"

if [ ! -f "${INDEX_PATH}" ]; then
    echo "ERROR: Ring index not found at ${INDEX_PATH}" >&2
    exit 1
fi

if [ ! -f "${QUERIES_PATH}" ]; then
    echo "ERROR: Queries file not found at ${QUERIES_PATH}" >&2
    exit 1
fi

if [ ! -f "${P_PATH}" ]; then
    echo "ERROR: Predicates dictionary not found at ${P_PATH}" >&2
    exit 1
fi

# Ensure compact paths_entities.SO exists
if [ ! -f "${SO_PATH}" ]; then
    echo "Compact entity dictionary not found. Extracting 425 query entities from SO dictionary..."
    python3 -c "
import sys
entities = set()
with open('${QUERIES_PATH}') as f:
    for line in f:
        line = line.strip()
        if not line: continue
        parts = line.split(',', 1)[1].strip().split()
        if not parts[0].startswith('?'): entities.add(parts[0])
        if not parts[-1].startswith('?'): entities.add(parts[-1])

found = {}
with open('${WDBENCH_DIR}/truthy_direct_properties.dat.SO') as f:
    for line in f:
        sp = line.find(' ')
        if sp != -1 and line[sp+1:].strip() in entities:
            found[line[sp+1:].strip()] = line[:sp]
            if len(found) == len(entities): break

with open('${SO_PATH}', 'w') as out:
    for u, i in found.items():
        out.write(f'{i} {u}\n')
print(f'Extracted {len(found)} entities into ${SO_PATH}')
"
fi

# 3. Ensure Filters Exist
if [ ! -f "${SP_FILTER}" ] || [ ! -f "${PO_FILTER}" ]; then
    echo -e "\n[Filter Generation]"
    echo "Binary fuse filters (SP and PO) not found. Building now (this takes ~3-4 min)..."
    if [ ! -f "${BUILD_FILTERS_BIN}" ]; then
        echo "Building filter generator binary..."
        cmake --build "${REPO_DIR}/build" --target build_paths_filters -j2
    fi
    "${BUILD_FILTERS_BIN}" "${WDBENCH_DIR}"
fi

# 4. Ensure Benchmark Executable Exists
if [ ! -f "${BENCH_BIN}" ]; then
    echo "Building benchmark executable..."
    cmake --build "${REPO_DIR}/build" --target bench_wdbench_paths -j2
fi

# 5. Run the Benchmark
echo -e "\n[Running Benchmark]"
EXTRA_ARGS=("--strategy=${STRATEGY}")
if [ "${ONLY_BOUNDED}" -eq 1 ]; then
    EXTRA_ARGS+=("--only-bounded")
fi

"${BENCH_BIN}" \
    "${WDBENCH_DIR}" \
    "${RESULT_LIMIT}" \
    "${TIMEOUT_SECONDS}" \
    "${MAX_QUERIES}" \
    "${OUTPUT_CSV}" \
    "${EXTRA_ARGS[@]+"${EXTRA_ARGS[@]}"}"

echo -e "\n======================================================================"
echo "Benchmark completed successfully!"
echo "Raw CSV output: ${OUTPUT_CSV}"
echo "======================================================================"
