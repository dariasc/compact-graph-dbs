#!/usr/bin/env bash
# ==============================================================================
# Script: run_wdbench_bgp_benchmark.sh
# Purpose: Benchmark Raw Ring vs Filtered Ring on WDBench BGP Queries
#
# Memory Safety:
# - Designed specifically for remote execution on machines with ~31 GiB RAM.
# - Loads the 15.5 GB Ring index exactly once; filters are mapped in memory.
# - Enforces virtual memory limit via ulimit to prevent any system freeze/thrash.
# ==============================================================================

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"

# Configurable parameters (override via env variables or arguments)
WDBENCH_DIR="${1:-${WDBENCH_DIR:-$HOME/msc/wdbench}}"
RESULT_LIMIT="${RESULT_LIMIT:-100000}"
TIMEOUT_SECONDS="${TIMEOUT_SECONDS:-10}"
MAX_QUERIES="${MAX_QUERIES:-0}" # 0 = all 681 queries; e.g. 25 or 100 for testing
OUTPUT_DIR="${OUTPUT_DIR:-${WDBENCH_DIR}/results}"
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
OUTPUT_CSV="${OUTPUT_CSV:-${OUTPUT_DIR}/bgp_benchmark_${TIMESTAMP}.csv}"

INDEX_PATH="${WDBENCH_DIR}/truthy_direct_properties.dat.ring"
P_PATH="${WDBENCH_DIR}/truthy_direct_properties.dat.P"
SO_PATH="${WDBENCH_DIR}/multiple_bgps_entities.SO"
QUERIES_PATH="${WDBENCH_DIR}/WDBench/Queries/multiple_bgps.txt"
BENCH_BIN="${REPO_DIR}/build/bench/bench_wdbench_bgp"

echo "======================================================================"
echo "          WDBench BGP Benchmark: Raw Ring vs Filtered Ring            "
echo "======================================================================"
echo "  WDBench Directory:  ${WDBENCH_DIR}"
echo "  Queries File:       ${QUERIES_PATH}"
echo "  Result Limit:       ${RESULT_LIMIT}"
echo "  Timeout per Query:  ${TIMEOUT_SECONDS}s"
echo "  Queries to Run:     $([ "${MAX_QUERIES}" -eq 0 ] && echo "All (681)" || echo "${MAX_QUERIES}")"
echo "  Results CSV:        ${OUTPUT_CSV}"
echo "======================================================================"

# 1. Memory Safety Check
echo -e "\n[System Memory Check]"
free -h
AVAILABLE_KB=$(awk '/MemAvailable/ {print $2}' /proc/meminfo)
if [ "${AVAILABLE_KB}" -lt 10000000 ]; then
    echo "WARNING: Less than 10 GB of available RAM detected (${AVAILABLE_KB} KB)."
    echo "The Ring index requires ~15.5 GB. Execution may experience memory pressure."
    if [ -t 0 ]; then
        read -r -p "Do you want to proceed anyway? [y/N] " response
        case "$response" in
            [yY][eE][sS]|[yY]) ;;
            *) echo "Aborted by user."; exit 1 ;;
        esac
    fi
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

# Ensure compact multiple_bgps_entities.SO exists
if [ ! -f "${SO_PATH}" ]; then
    echo "Compact entity dictionary not found. Extracting query entities from SO dictionary..."
    python3 -c "
import sys, re
entities = set()
with open('${QUERIES_PATH}') as f:
    for line in f:
        line = line.strip()
        if not line: continue
        parts = line.split(',', 1)
        q = parts[1] if len(parts) > 1 else parts[0]
        for m in re.finditer(r'<http://www.wikidata.org/entity/(Q\d+)>', q):
            entities.add(f'<http://www.wikidata.org/entity/{m.group(1)}>')

found = {}
with open('${WDBENCH_DIR}/truthy_direct_properties.dat.SO') as f:
    for line in f:
        line = line.strip()
        if not line: continue
        p = line.split(' ', 1)
        if len(p) == 2 and p[1] in entities:
            found[p[1]] = p[0]
            if len(found) == len(entities): break

with open('${SO_PATH}', 'w') as f:
    for ent, id_ in sorted(found.items(), key=lambda x: int(x[1])):
        f.write(f'{id_} {ent}\n')
print(f'Extracted {len(found)}/{len(entities)} entities to ${SO_PATH}')
"
fi

# 3. Build Benchmark Target if needed
if [ ! -f "${BENCH_BIN}" ]; then
    echo -e "\nBuilding benchmark target ${BENCH_BIN}..."
    cmake --build "${REPO_DIR}/build" --target bench_wdbench_bgp -j 4
fi

# 4. Run Benchmark
echo -e "\n[Launching BGP Benchmark]"
"${BENCH_BIN}" \
    "${WDBENCH_DIR}" \
    "${RESULT_LIMIT}" \
    "${TIMEOUT_SECONDS}" \
    "${MAX_QUERIES}" \
    "${OUTPUT_CSV}"

echo -e "\nBenchmark completed successfully."
echo "Results written to: ${OUTPUT_CSV}"
