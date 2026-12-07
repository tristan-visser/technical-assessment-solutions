"""Cold-kernel execution and output verification tests for transactions_analysis.ipynb."""

from __future__ import annotations

import base64
import re
from pathlib import Path

import nbformat
import pytest
from nbclient import NotebookClient

NOTEBOOK_PATH = Path(__file__).parent / "transactions_analysis.ipynb"
PNG_MAGIC = b"\x89PNG\r\n\x1a\n"
STYLER_ID_RE = re.compile(r"T_[0-9a-f]{5}")


def _code_cells(nb: nbformat.NotebookNode) -> list[nbformat.NotebookNode]:
    return [cell for cell in nb.cells if cell.cell_type == "code"]


def _cell_html(cell: nbformat.NotebookNode) -> list[str]:
    return [
        output["data"]["text/html"]
        for output in cell.get("outputs", [])
        if output.get("output_type") in ("display_data", "execute_result")
        and "text/html" in output.get("data", {})
    ]


def _cell_stdout(cell: nbformat.NotebookNode) -> str:
    return "".join(
        output.get("text", "")
        for output in cell.get("outputs", [])
        if output.get("output_type") == "stream" and output.get("name") == "stdout"
    )


def _normalize_styler_html(html: str) -> str:
    """Replace random pandas Styler table UUIDs for deterministic HTML comparison."""
    return STYLER_ID_RE.sub("T_UUID", html)


@pytest.fixture(scope="module")
def executed_notebook() -> nbformat.NotebookNode:
    """Execute the notebook from scratch on a clean kernel."""
    nb = nbformat.read(NOTEBOOK_PATH, as_version=4)
    NotebookClient(
        nb,
        timeout=120,
        kernel_name="python3",
        resources={"metadata": {"path": str(NOTEBOOK_PATH.parent)}},
    ).execute()
    return nb


def test_clean_cold_execution(executed_notebook: nbformat.NotebookNode) -> None:
    code_cells = _code_cells(executed_notebook)
    assert [cell.execution_count for cell in code_cells] == list(range(1, len(code_cells) + 1))
    for idx, cell in enumerate(code_cells, start=1):
        for output in cell.get("outputs", []):
            assert output.get("output_type") != "error", f"Cell {idx} raised an error"
            if output.get("output_type") == "stream":
                assert output.get("name") != "stderr", (
                    f"Cell {idx} wrote to stderr: {output.get('text')!r}"
                )


def test_data_quality_summary(executed_notebook: nbformat.NotebookNode) -> None:
    stdout = _cell_stdout(_code_cells(executed_notebook)[0])
    assert "Loaded 100 transactions (2024-02-23 to 2025-02-14)" in stdout
    assert "98 unique customers (2 repeat)" in stdout
    assert "0 nulls, 100 unique IDs, dates sorted=False" in stdout
    assert "35/36 JPY rows carry fractional decimals" in stdout
    assert "2/16 groups show float64 drift" in stdout


def test_task1_first_five_rows(executed_notebook: nbformat.NotebookNode) -> None:
    html_outputs = _cell_html(_code_cells(executed_notebook)[1])
    assert len(html_outputs) == 1
    html = html_outputs[0]
    tbody = html.split("<tbody>", maxsplit=1)[1]
    assert tbody.count("<tr>") == 5
    for txn_id in ("TXN10000", "TXN10001", "TXN10002", "TXN10003", "TXN10004"):
        assert txn_id in html
    assert "TXN10005" not in html
    for amount in ("1,341.36", "3,939.00", "549.40", "4,362.11", "4,294.38"):
        assert amount in html


def test_task2_aggregation_exact_totals(executed_notebook: nbformat.NotebookNode) -> None:
    import csv
    from collections import defaultdict
    from decimal import Decimal

    gross_expected: dict[tuple[str, str], Decimal] = defaultdict(Decimal)
    completed_expected: dict[tuple[str, str], Decimal] = defaultdict(Decimal)
    with (NOTEBOOK_PATH.parent / "transactions.csv").open(newline="", encoding="utf-8") as fh:
        for row in csv.DictReader(fh):
            key = (row["Transaction_Type"], row["Currency"])
            amt = Decimal(row["Amount"])
            gross_expected[key] += amt
            if row["Status"] == "Completed":
                completed_expected[key] += amt

    html_outputs = _cell_html(_code_cells(executed_notebook)[2])
    assert len(html_outputs) == 2
    pivot_html, detail_html = html_outputs

    # Single crisp header row and 5 body rows (4 Transaction_Types + Per-Currency Total).
    assert pivot_html.split("</thead>", maxsplit=1)[0].count("<tr>") == 1
    assert pivot_html.split("<tbody>", maxsplit=1)[1].count("<tr>") == 5

    # Exact per-currency gross totals (cent-accurate via decimal128, no cross-currency sum).
    for expected_total in ("61,256.37", "50,002.78", "96,140.00", "35,255.04"):
        assert expected_total in pivot_html
    assert "242,654.19" not in pivot_html

    # Every one of the 16 gross and completed bucket sums must match pure-Python Decimal output.
    for key, gross_amt in gross_expected.items():
        assert f"{gross_amt:,.2f}" in detail_html
        assert f"{completed_expected[key]:,.2f}" in detail_html
    assert detail_html.count("0.0%") == 3
    assert detail_html.split("<tbody>", maxsplit=1)[1].count("<tr>") == 16


def test_task3_transfer_count(executed_notebook: nbformat.NotebookNode) -> None:
    cell = _code_cells(executed_notebook)[3]
    stdout = _cell_stdout(cell)
    assert "Records with Transaction_Type == 'Transfer': 27 (27.0% of 100 transactions)" in stdout

    html_outputs = _cell_html(cell)
    assert len(html_outputs) == 1
    html = html_outputs[0]
    for expected in ("Completed", "22.2%", "Pending", "37.0%", "Failed", "40.7%"):
        assert expected in html


def test_chart_rendered(executed_notebook: nbformat.NotebookNode) -> None:
    cell = _code_cells(executed_notebook)[4]
    png_payloads = [
        output["data"]["image/png"]
        for output in cell.get("outputs", [])
        if output.get("output_type") == "display_data" and "image/png" in output.get("data", {})
    ]
    assert len(png_payloads) == 1
    raw_png = base64.b64decode(png_payloads[0])
    assert raw_png.startswith(PNG_MAGIC)
    assert len(raw_png) > 25_000  # HiDPI 160-DPI chart payload


def test_saved_notebook_matches_fresh_execution(
    executed_notebook: nbformat.NotebookNode,
) -> None:
    saved = nbformat.read(NOTEBOOK_PATH, as_version=4)
    nbformat.validate(saved)
    saved_cells = _code_cells(saved)
    fresh_cells = _code_cells(executed_notebook)

    assert [cell.execution_count for cell in saved_cells] == list(range(1, len(saved_cells) + 1))
    assert len(saved_cells) == len(fresh_cells)

    for saved_cell, fresh_cell in zip(saved_cells, fresh_cells, strict=True):
        assert saved_cell.get("outputs"), "Saved notebook should ship pre-executed outputs"
        for output in saved_cell["outputs"]:
            assert output.get("output_type") != "error"
            if output.get("output_type") == "stream":
                assert output.get("name") != "stderr"

        assert _cell_stdout(saved_cell) == _cell_stdout(fresh_cell)
        assert [_normalize_styler_html(h) for h in _cell_html(saved_cell)] == [
            _normalize_styler_html(h) for h in _cell_html(fresh_cell)
        ]

    saved_pngs = [
        output["data"]["image/png"]
        for output in saved_cells[4].get("outputs", [])
        if output.get("output_type") == "display_data" and "image/png" in output.get("data", {})
    ]
    assert len(saved_pngs) == 1
    saved_png = base64.b64decode(saved_pngs[0])
    assert saved_png.startswith(PNG_MAGIC)
    assert len(saved_png) > 25_000
