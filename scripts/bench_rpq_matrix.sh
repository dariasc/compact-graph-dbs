#!/usr/bin/env bash

set -euo pipefail

benchmark=${BENCHMARK:-./bench/bench_rpq_query}
data_dir=${DATA_DIR:-/data/darias/crpq/data/ring-rpq}
dataset=${DATASET:-wikidata-enumerated.dat}
queries=${QUERIES:-${data_dir}/queries_1v}
results_dir=${RESULTS_DIR:-${data_dir}/results}
result_limit=${RESULT_LIMIT:-1000000000000}
timeout_seconds=${TIMEOUT_SECONDS:-60}

runs=(
    "uring nodewise"
    # "uring selective"
    # "uring batched"
    # "ring nodewise"
)

mkdir -p "${results_dir}"

for run in "${runs[@]}"; do
    read -r index_kind evaluation <<<"${run}"
    index_path="${data_dir}/${dataset}.${index_kind}"
    result_path="${results_dir}/${index_kind}_${evaluation}"

    printf 'Running %s/%s -> %s\n' "${index_kind}" "${evaluation}" "${result_path}" >&2
    "${benchmark}" \
        "${index_path}" \
        "${queries}" \
        "${index_kind}" \
        "${result_limit}" \
        "${timeout_seconds}" \
        "${evaluation}" \
        >"${result_path}"
done
