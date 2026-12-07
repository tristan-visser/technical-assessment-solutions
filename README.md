# Technical Assessment Solutions

Solutions for Problems 2, 3, and 4. Each folder is self-contained with its own README, automated verification suite, and runnable code.

| Problem | Folder | Stack | Key Highlights |
| :--- | :--- | :--- | :--- |
| **Problem 2** - Employee Hierarchy | [`problem2_orgchart/`](./problem2_orgchart/README.md) | C++23 (zero dependencies) | Flat Euler-tour SoA layout, iterative O(N) cycle detection, CLI (`--tree`, `--json`, fuzzy typo suggestions), 11 test suites (70k+ assertions) |
| **Problem 3** - Clinic Schema & Billing SQL | [`problem3_sql/`](./problem3_sql/README.md) | SQLite 3.37+ `STRICT` / Python 3 stdlib | Crow's-Foot [ERD](./problem3_sql/erd.svg), integer-cent tariff snapshots, POPIA-safe monthly statement [SQL](./problem3_sql/statement.sql), automated verification |
| **Problem 4** - Transaction Ledger Analysis | [`problem4_pandas/`](./problem4_pandas/README.md) | Python 3.12+ / pandas 3.1 / PyArrow | Pre-executed [notebook](./problem4_pandas/transactions_analysis.ipynb), exact `decimal128(18, 2)` totals, data-quality audit, HiDPI status breakdown chart |

## Quick Preview (No Setup Needed)

- **Problem 3 ERD:** Open [`problem3_sql/erd.svg`](./problem3_sql/erd.svg) directly on GitHub or in any web browser.
- **Problem 3 SQL:** Read [`problem3_sql/statement.sql`](./problem3_sql/statement.sql) (also embedded in [`problem3_sql/README.md`](./problem3_sql/README.md)).
- **Problem 4 Notebook:** Open [`problem4_pandas/transactions_analysis.ipynb`](./problem4_pandas/transactions_analysis.ipynb) directly on GitHub or VS Code; it ships pre-executed from a clean kernel (cells 1..5) with all styled tables and the chart rendered inline.

## Compile and Run Everything

Run any block below from the repository root (blocks that enter a subfolder run in a subshell so you can copy-paste them sequentially):

### Problem 2 (C++23 on Linux / macOS / WSL)

```bash
(cd problem2_orgchart && make && ./orgchart Harry && make test)
```

### Problem 3 (Python 3 standard library, zero external packages)

```bash
python3 problem3_sql/verify.py
```

### Problem 4 (Python 3.12+ via `uv` or `pip`)

With [`uv`](https://docs.astral.sh/uv/) (recommended):

```bash
(cd problem4_pandas && uv sync && uv run pytest && uv run jupyter lab transactions_analysis.ipynb)
```

Or with standard `venv` + `pip` (from `problem4_pandas/`):

```bash
cd problem4_pandas
python3 -m venv .venv          # Windows: py -3 -m venv .venv
source .venv/bin/activate      # Windows PowerShell: .venv\Scripts\Activate.ps1
pip install -r requirements.txt
pytest
jupyter lab transactions_analysis.ipynb
```
