# Problem 2: Employee Hierarchy (orgchart)

A zero-dependency C++23 CLI and library for querying employee reporting hierarchies.

## Quick Start

Requires a C++23 compiler on Linux, macOS, or WSL (GCC 13+, Clang 17+, or Apple Clang 15+ for `<expected>` and `<format>`; tested on Linux with GCC 15.2 and Clang 21.1; uses POSIX `isatty` for TTY color detection).

```bash
make
./orgchart Harry
```

Output for the built-in 5-employee hierarchy (`Joe -> Harry -> {Chang, Mary -> Alfonse}`):

```text
Chang
Mary
Alfonse
```

Other targets:

```bash
make test      # 11 test suites (70k+ assertions: unit, CSV/CLI, 100k-deep chain, differential edit-distance, random-forest BFS oracle)
make sanitize  # Build and run the test suite under ASan + UBSan (+ LSan on Linux)
make clang     # Clean build and test under clang++
make bench     # Compare flat Euler-tour layout against a pointer-chasing heap tree (100k nodes)
```

## Design

Instead of heap-allocated node objects (`struct Node { string name; vector<Node*> children; }`) traversed recursively per query, `orgchart` compiles the hierarchy into an immutable DFS pre-order Euler tour stored in flat Structure-of-Arrays (SoA) buffers:

```text
DFS index:      0 (Joe)  1 (Harry)  2 (Chang)  3 (Mary)  4 (Alfonse)
parent_dfs_:    none     0          1          1         3
subtree_end_:   5        5          3          5         5
depth_:         0        1          2          2         3
```

Because each subtree occupies the contiguous half-open range `[u, subtree_end_[u])`, Harry's subordinates are `[2, 5)`, subordinate count is `subtree_end_[u] - u - 1`, and `reports_to(Alfonse=4, Harry=1)` is `1 < 4 && 4 < 5`.

Build pipeline (`OrgChart::Builder::build()`):

1. Validate records and resolve manager links via `std::unordered_map` (`O(N)` expected), catching empty IDs/names, self-management, duplicate IDs, unknown managers, and 32-bit/4 GiB capacity limits with CSV line numbers.
2. Detect reporting cycles in worst-case `O(N)` time by walking upward over the functional parent graph with 3-state coloring (catches disconnected cycles with no root and reports the exact cycle path).
3. Build a temporary Compressed Sparse Row (CSR) adjacency array preserving input sibling order, then run an iterative DFS (`O(N)`) to populate the 4-byte integer topology arrays (`parent_dfs_`, `subtree_end_`, `depth_`, `direct_reports_`) and packed `std::string` arenas addressed by `{offset, length}` slices.
4. Sort a case-folded name index, and build an exact ID index only when IDs differ from display names (skipping both ID storage and ID sorting on 2-column inputs).

### Complexity

Where `N` = employees, `s` = subordinates of `u`, `m` = matching duplicates, `deg(u)` = direct reports of `u`, and string lengths are bounded by `L`. Total memory is `O(N)`.

| Operation | Mechanism | Time |
| :--- | :--- | :--- |
| Build + validate + index | Hash validation + iterative CSR/Euler tour + sorted index | `O(N log N)` expected |
| All subordinates of `u` | Contiguous slice `[u + 1, subtree_end[u])` | `O(1)` slice, `O(s)` scan |
| Depth-limited subordinates | Jump `u = subtree_end[u]` at relative depth `== max_depth` | `O(visible)` node visits |
| Subordinate count / `reports_to` | `subtree_end[u] - u - 1` / `mgr < emp && emp < subtree_end[mgr]` | `O(1)` |
| Direct reports of `u` | Jump `child = subtree_end[child]` | `O(deg(u))` |
| Lookup by name | Binary search over sorted folded name index | `O(log N + m)` |
| Lookup by ID | Binary search over exact ID index (or folded index if IDs equal names) | `O(log N)` (`O(log N + m)` on 2-col) |

### Benchmark (`make bench`)

Measured on Linux (`12th Gen Intel Core i7-1255U`, `g++ 15.2 -O2`) on a 100,000-employee 2-column synthetic tree (span 2..7, max depth 8, 24-byte non-SSO names, shuffled allocation order). Query timings are the median of 5 alternating trials with cross-checked traversal checksums and hit counts; build time is a single-run measurement. Exact timings vary with CPU and power governor; run `make bench` to measure locally.

| Metric | Pointer Tree | Flat Euler Tour | Ptr / Flat |
| :--- | ---: | ---: | ---: |
| Subtree scan (2,000 queries, 162,761 visited) | `7.14 ms` | `0.95 ms` | `7.50x` |
| `reports_to()` (100,000 pairs, 22 hits) | `78.1 ns` | `9.9 ns` | `7.92x` |
| Memory footprint (2-column payload*) | `10.02 MiB` | `8.01 MiB` | `1.25x` |
| Build time (single run)** | `41.77 ms` | `132.09 ms` | `0.32x` |

\* Flat Euler Tour includes the sorted folded-name index (3-column inputs with distinct IDs add ID storage and an ID index); Pointer Tree counts pure node, vector, and string payload without allocator headers or any lookup index.
\*\* Flat Euler Tour build includes `Builder::add()`, validation, cycle detection, flattening, and index sorting; Pointer Tree measures bare node insertion from integer parent indices.

## CLI Usage

```bash
# Built-in 5-employee sample
./orgchart Harry
./orgchart Harry --tree
./orgchart Harry --json
./orgchart Harry --depth 1
./orgchart --all --tree
./orgchart --chain Alfonse
./orgchart --reports-to Alfonse Harry

# Typo suggestion on stderr (exit code 1)
./orgchart Hary

# Load 2-column (employee,manager) or 3-column (id,name,manager_id) CSV, or '-' for stdin
./orgchart -f data/company.csv --all --tree
./orgchart -f data/company.csv "Chris Chen"   # lists ambiguous matches with IDs (exit code 1)
./orgchart -f data/company.csv e04 --tree     # disambiguates by ID
./orgchart -f - Harry < data/sample.csv       # read CSV from stdin
```

Example output for `./orgchart -f data/company.csv --all --tree`:

```text
Jane Patel [e01] (9 subordinates: 2 direct, 7 indirect)
├── Tom Kowalczyk [e02]
│   ├── Chris Chen [e04]
│   │   ├── Rachel Okafor [e06]
│   │   └── Ben Lindqvist [e07]
│   └── O'Brien, Meg [e05]
└── Samir Haddad [e03]
    ├── Chris Chen [e08]
    │   └── Dan Park [e09]
    └── Laura Gomez [e10]
```

Run `./orgchart --help` for all options (`--format`, `--ascii`, `--no-color`, `--` end-of-flags).

## Trade-Offs and Limitations

- No recursion exists anywhere in the library or renderers; stack safety is verified on a 100,000-deep chain (with `--tree` capped at depth 2,500 in tests to avoid multi-gigabyte indentation output).
- Duplicate display names require explicit IDs (3-column CSV). Missed lookups rank exact prefix matches first, then banded UTF-8-codepoint Damerau-Levenshtein (OSA) edit distance, breaking ties by longest common prefix.
- The compiled chart is an immutable snapshot: reporting changes require an `O(N log N)` rebuild rather than `O(1)` pointer rewiring.
- The CSV loader supports quoting, escaped quotes, UTF-8 BOM, `#` comments, optional headers, and LF/CRLF/CR endings (trimming outer ASCII whitespace on all fields), but keeps parsing line-oriented and rejects multi-line quoted fields as unterminated quotes.
- Case folding is ASCII-only; full Unicode normalization can be plugged into `append_folded_name()` in [`src/fuzzy.cpp`](./src/fuzzy.cpp).

## Files

- [`Makefile`](./Makefile) - Build, test, sanitizer, Clang, and benchmark targets
- [`include/orgchart/`](./include/orgchart/) and [`src/`](./src/) - Core Euler-tour library, CSV loader, fuzzy matcher, renderers, and CLI
- [`tests/test_main.cpp`](./tests/test_main.cpp) - 11 automated test suites (70k+ assertions)
- [`bench/bench.cpp`](./bench/bench.cpp) - Flat Euler-tour vs. pointer-tree benchmark
- [`data/`](./data/) - Sample 2-column ([`sample.csv`](./data/sample.csv)) and 3-column ([`company.csv`](./data/company.csv)) CSVs
