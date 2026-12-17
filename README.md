## Compact Graph Indices

This repository provides an implementation of both the CLTJ and Ring compact graph indices alongside the Leapfrog Triejoin algorithm. It also includes a CRPQ-capable variant of Leapfrog Triejoin and a wavelet matrix that splits by byte for the Ring.

## Building the code

Clone the repository recursively to include our external dependencies:

```
git clone --recursive <repo-url>
mkdir build
cd build
cmake .. -DCMAKE_BUILD_TYPE#Release
make -j4
```

By default, this builds the benchmark binaries (`build/bench/`) and data conversion tools (`build/tools/`). Available CMake options include:

- `-DBUILD_BENCHMARKS=ON|OFF` (default `ON`): build the benchmark executables.
- `-DBUILD_TOOLS=ON|OFF` (default `ON`): build the data conversion tools.
- `-DBUILD_TESTING=ON|OFF` (default `OFF`): build the Catch2 test suite (`build/tests/`), which can then be run with `ctest --output-on-failure`.
- `-DENABLE_SSE42=ON|OFF` (default `ON`) and `-DENABLE_MARCH_NATIVE=ON|OFF` (default `ON`): enable SSE4.2 and native architecture tuning when supported by the compiler.

## Binaries

### Benchmarks (`build/bench/`)

All benchmark binaries accept an `<index-kind>` argument selecting the underlying index representation:

- CLTJ variants: `cltj` (compact tries), `xcltj` (metatrie), `uncltj` (uncompressed tries)
- Ring variants: `ring` (bidirectional wavelet-tree Ring), `c-ring` (RRR-compressed Ring), `ring-sel` (plain bitvector Ring), `uring` (unidirectional Ring), `c-uring` (RRR-compressed unidirectional Ring)
- Byte-split SIMD Ring variants: `b-ring`, `b-uring`, `cb-ring` (compressed), `cb-uring` (compressed unidirectional)

Query benchmarks output one line per query in the format `<query_number>;<result_count>;<elapsed_ns>`.

- `bench_build`: Builds a compact graph index from a numeric triple dataset (`<s> <p> <o>` per line) and serializes it to `<dataset>.<index-kind>`.
  Usage: `bench_build <dataset> <index-kind>`
- `bench_query`: Evaluates Basic Graph Pattern (BGP) queries using Leapfrog Triejoin over a serialized index. `<query-type>` is `normal` (distinct) or `star` (count/size); optional arguments configure the timeout in seconds (default `600`), variable elimination ordering (`adaptive` or `simple`), and cardinality predictor (`scalar` or `intersection`, Ring variants only).
  Usage: `bench_query <index> <queries> <limit> <index-kind> <query-type> [timeout] [adaptive|simple] [scalar|intersection]`
- `bench_rpq_query`: Evaluates Regular Path Queries (RPQs) over a serialized index. Uses `<index>.SO` / `<index>.P` dictionaries (or the index stem without its suffix) unless `--ids` is passed for numeric IDs. Optional arguments set the result limit, timeout in seconds (default `600`), and RPQ evaluation strategy (`nodewise`, `selective`, or `batched`).
  Usage: `bench_rpq_query <index> <queries> <index-kind> [limit] [timeout] [nodewise|selective|batched] [--ids]`
- `bench_crpq_query`: Evaluates Conjunctive Regular Path Queries (CRPQs) combining triple patterns and RPQ atoms over a serialized index. Uses `.SO`/`.P` dictionaries unless `--ids` is passed. Optional arguments configure the result limit, timeout in seconds (default `600`), CRPQ execution strategy (`streaming`, `table_join`, `post_verify`), RPQ evaluation (`nodewise`, `selective`, `batched`), reachability mode (`uni`, `bidi`), VEO (`adaptive`, `global`), cardinality predictor (`scalar`, `intersection`), producer mode (`dynamic`, `always-filter`, `always-producer`), and `--no-guards` to disable guard optimization.
  Usage: `bench_crpq_query <index> <queries> <index-kind> [limit] [timeout] [streaming|table_join|post_verify] [nodewise|selective|batched] [uni|bidi] [adaptive|global] [scalar|intersection] [dynamic|always-filter|always-producer] [--ids] [--no-guards]`

### Tools (`build/tools/`)

- `nt_to_ids`: Parses an RDF N-Triples (`.nt`) file and writes a numeric ID triple file (`<output.dat>`) together with subject/object (`<output.dat>.SO`) and predicate (`<output.dat>.P`) dictionary mapping files.
  Usage: `nt_to_ids <input.nt> <output.dat>`

### Tests (`build/tests/`, requires `-DBUILD_TESTING=ON`)

- `compact-graph-dbs-index-tests`: Tests for CLTJ and Ring indices, descent operations, multiary BWT, and compressed byte rank.
- `compact-graph-dbs-wavelet-intersect-tests`: Tests for wavelet matrix intersection operations.
- `compact-graph-dbs-ltj-tests`: Tests for Leapfrog Triejoin evaluation.
- `compact-graph-dbs-rpq-tests`: Tests for RPQ automata, evaluation algorithms, differential checks, and query sessions.
- `compact-graph-dbs-crpq-tests`: Tests for CRPQ evaluation algorithms and queries.
- `compact-graph-dbs-benchmark-tests`: Tests for the RPQ and CRPQ benchmark query drivers.
- `compact-graph-dbs-rdf-tests`: Tests for N-Triples parsing.
