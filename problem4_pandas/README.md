# Problem 4: Transaction Ledger Analysis

Jupyter notebook analysis of `transactions.csv` built on `pandas 3.1` and PyArrow `decimal128(18, 2)`.

## Quick Start

[`transactions_analysis.ipynb`](./transactions_analysis.ipynb) is shipped pre-executed from a clean kernel (`execution_count` 1..5), so you can inspect all tables and the chart immediately on GitHub, VS Code, or Jupyter without running anything.

To execute and verify locally (Python 3.12+), from `problem4_pandas/`:

**Option 1: `uv` (recommended, uses [`uv.lock`](./uv.lock))**

```bash
uv sync
uv run pytest                  # executes the notebook on a clean kernel and verifies outputs
uv run ruff check .            # lints both the notebook and test suite
uv run ruff format --check .   # verifies formatting
uv run jupyter lab transactions_analysis.ipynb
```

**Option 2: standard `venv` + `pip`**

```bash
python3 -m venv .venv          # Windows: py -3 -m venv .venv
source .venv/bin/activate      # Windows PowerShell: .venv\Scripts\Activate.ps1
pip install -r requirements.txt
pytest
jupyter lab transactions_analysis.ipynb
```

## Summary of Results

1. **First 5 rows:** `TXN10000` through `TXN10004` (`2024-03-27` to `2025-02-05`, amounts `549.40` to `4,362.11`).
2. **Amount by `Transaction_Type` and `Currency`:**
   - Exact per-currency totals (no cross-currency sum without FX rates):
     - `EUR`: `61,256.37` (Completed: `20,585.38`)
     - `GBP`: `50,002.78` (Completed: `13,615.64`)
     - `JPY`: `96,140.00` (Completed: `30,248.91`)
     - `USD`: `35,255.04` (Completed: `8,714.97`)
   - Three of 16 buckets have `0.00` settled volume (`Deposit/GBP`, `Payment/GBP`, `Transfer/USD`).
3. **Transfer count:** **27** records (`27.0%` of 100 transactions: `6` Completed, `10` Pending, `11` Failed).

## Notable Implementation Choices

- **Exact monetary arithmetic:** `Amount` is ingested as string and cast directly to PyArrow `decimal128(18, 2)` via pandas 3.1 `pd.col()`, preventing IEEE-754 float64 drift seen in `2/16` groups (`Deposit/GBP` and `Deposit/JPY`) under default float aggregation.
- **No silent group loss:** Explicit `CategoricalDtype` columns with `observed=False` keep zero-count settled buckets explicit rather than dropping them.
- **Data-quality audit:** Validates domain membership before categorical casting and flags `35/36` `JPY` rows containing fractional decimals (violating ISO 4217's 0-minor-unit rule) without mutating source values.

## Files

- [`transactions_analysis.ipynb`](./transactions_analysis.ipynb) - Pre-executed 7-cell Jupyter notebook (5 code cells, 2 markdown cells).
- [`transactions.csv`](./transactions.csv) - Unmodified input ledger (100 rows x 8 columns).
- [`test_notebook.py`](./test_notebook.py) - Cold-kernel `nbclient` + `pytest` verification suite.
- [`pyproject.toml`](./pyproject.toml) / [`uv.lock`](./uv.lock) - Reproducible `uv` environment and Ruff configuration.
- [`requirements.txt`](./requirements.txt) - Standard `pip` fallback matching [`pyproject.toml`](./pyproject.toml).
