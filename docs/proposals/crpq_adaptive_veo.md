# Proposal: Unified Adaptive Variable Elimination Ordering (VEO) for CRPQs

## 1. Motivation and Problem Statement

In `include/cgd/crpq/algorithm.hpp` (lines 162–244), CRPQ variable ordering is handled by a static function (`initial_variable_order`). This routine relies on heuristic tiering (Step 1 anchor prioritization, Step 2 core join variables, Step 3 lonely variables, Step 4 cartesian/path variables) and feeds into a static sequence (`detail::fixed_ordering`).

Furthermore, path cursor cost and intervals in `include/cgd/crpq/detail/path_cursor.hpp` (lines 308–310) rely on arbitrary constants:
```cpp
uint64_t producer_cost(var_type) {
    return bound_session() != nullptr ? 16 : std::numeric_limits<uint64_t>::max() / 4;
}
```

In contrast, the standard BGP engine in `cgd::ltj::veo::adaptive` (`include/cgd/ltj/veo/adaptive.hpp`) is principled, dynamic, and free of magic numbers:
* Variables are connected in a hypergraph (co-occurrence in patterns).
* Variable weights reflect real candidate cardinalities from the index.
* As variables bind during join descent (`down()`), related variables dynamically re-weight to their restricted sub-trie sizes.

This proposal defines a **Unified Adaptive VEO for CRPQs** that brings path patterns into the standard VEO model.

---

## 2. Core Design Principles

1. **Uniform Hypergraph Model:** All patterns—ternary triples $(s, p, o)$ and binary paths $(s, \text{automaton}, o)$—are relations that register participating variables and edges in a `related` adjacency graph.
2. **Cardinality from the Index (No Magic Numbers):** Weights are derived strictly from graph topology, root degrees, or candidate counts.
3. **Dynamic Re-weighting:** When an endpoint of an RPQ atom is bound by the join, the atom transitions from an unanchored state ($\infty$) to an anchored traversal whose weight is the root vertex's immediate degree in the index.
4. **Zero Regressions:** The algorithm must preserve all existing CRPQ semantics, passing all tests in `tests/crpq/algorithm_tests.cpp`.

---

## 3. Detailed Specification

### 3.1 Pattern Cardinality and States

| Atom Type | Binding State | Weight Calculation | Role in Join |
| :--- | :--- | :--- | :--- |
| **Triple** | Any | Sub-trie interval length (`iter.interval_length()`) | Standard Leapfrog iterator |
| **RPQ Path** | Both unbound (`?u (<p>)+ ?v`) | Total triples $N$ (or $\infty$) | **Deferred:** Never picked first while grounded alternatives exist |
| **RPQ Path** | Forward anchored (`root (<p>)+ ?v`) | Immediate degree $d_{out}(\text{root})$: `index.down_S(root).size()` | **Generator:** Proposes/intersects candidates for `?v` |
| **RPQ Path** | Backward anchored (`?u (<p>)+ target`) | Immediate degree $d_{in}(\text{target})$: `index.down_O(target).size()` | **Generator:** Proposes/intersects candidates for `?u` |
| **RPQ Path** | Both bound (`root (<p>)+ target`) | $1$ | **Filter:** Evaluated as boolean verification via `supports()` |

### 3.2 Hypergraph Construction

Let $V$ be the set of query variables:
1. For each triple pattern $(s, p, o)$:
   - For every pair of variables in $\{s, p, o\}$, add bidirectional edges to `related`.
2. For each path pattern $(s, \text{automaton}, o)$:
   - If both $s$ and $o$ are variables, add bidirectional edge $(s, o)$ to `related`.
3. Join variables have $\text{degree} \ge 2$ across patterns; leaf/lonely variables have $\text{degree} = 1$.

```mermaid
flowchart LR
    subgraph Triple ["Triple Pattern: ?x :knows ?y"]
        X1["?x"] <-->|related| Y1["?y"]
    end
    subgraph Path ["Path Pattern: ?y :subClassOf* ?z"]
        Y2["?y"] <-->|related| Z2["?z"]
    end
    X1 --- Y1
    Y1 <==>|join variable| Y2
    Y2 --- Z2
```

### 3.3 Dynamic State Machine (Adaptive VEO)

The CRPQ adaptive VEO follows the exact state machine of `cgd::ltj::veo::adaptive`:

1. **`next()`**:
   - If there are unbound join variables in `m_not_bound`, pick $v^* = \arg\min_{v \in \text{m\_not\_bound}} \text{weight}(v)$.
   - Otherwise, pick the next lonely variable from `m_lonely`.
   - Move $v^*$ to `m_bound`.

2. **`down()`**:
   - Let $v$ be the newly bound variable.
   - For each unbound variable $r \in \text{related}(v)$:
     - Query all cursors containing $r$ for their new weight given $v$'s binding.
     - For a path cursor touching $(v, r)$, the weight transitions from $\infty \to d(v)$ (root degree in index).
     - For a triple cursor, the weight transitions to the child interval length.
     - If the new minimum weight $w < \text{current\_weight}(r)$, record an update `{r, old_weight}` in `m_versions.top()` and update `weight(r) = w`.

3. **`up()`**:
   - Pop `m_versions.top()` and restore all modified variable weights to their prior values.

4. **`done()`**:
   - Pop $v$ from `m_bound` and return it to `m_not_bound`.

---

## 4. Addressing Past Regressions & Edge Cases

1. **WDBench Query 120 (Anchor Selection):**
   - In `q120`, a constant triple $\{v_0, :p_1, c_{100}\}$ and a constant path $\{v_2, :p_2^*, c_{200}\}$ are both anchored.
   - Under the unified model, whichever anchor has smaller index cardinality (e.g. interval size vs backward root degree) naturally executes first without hardcoded tie-breaking rules.
2. **Path-Only / Cartesian Variables:**
   - Isolated path variables without bindings retain weight $\infty$ and are placed after connected components, preserving the property tested in `algorithm_tests.cpp#L185`.
3. **Zero Magic Numbers:**
   - Eliminates `16` and `max/4` from `include/cgd/crpq/detail/path_cursor.hpp`.
   - Eliminates the 70+ lines of ad-hoc priority loops in `include/cgd/crpq/algorithm.hpp`.

---

## 5. Implementation Roadmap

1. **Cursor Cardinality Trait:** Expose `cursor.interval_length(var)` and `cursor.initial_weight(var, index)` accurately across `mixed_cursor`, using `index.down_S(root).size()` for anchored paths.
2. **Adaptive CRPQ VEO:** Implement `cgd::crpq::veo::adaptive` (and `cgd::crpq::veo::simple`) generic over `mixed_cursor`.
3. **Pluggable Policy:** Add a template parameter / configuration flag to `cgd::crpq::algorithm` to allow running both `fixed_ordering` and `adaptive`.
4. **Verification:**
   - Run Catch2 unit test suite: `ctest --output-on-failure -R crpq`.
   - Run differential comparison on WDBench CRPQ queries.
