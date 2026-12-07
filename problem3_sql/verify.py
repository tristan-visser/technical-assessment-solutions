#!/usr/bin/env python3
"""Self-contained SQLite verification suite for Problem 3."""

from __future__ import annotations

import pathlib
import re
import sqlite3
import sys
import xml.etree.ElementTree as ET

ROOT = pathlib.Path(__file__).resolve().parent

EXPECTED_TABLES = {
    "doctors",
    "patients",
    "diagnoses",
    "consultations",
    "consultation_diagnoses",
    "payments",
    "monthly_bills",
}

ALLOWED_COLUMNS = [
    "patient_id",
    "patient_name",
    "billing_month",
    "consultation_date",
    "consultation_cost_zar",
    "opening_balance_zar",
    "month_charges_zar",
    "month_payments_zar",
    "total_amount_owing_zar",
]

INVALID_CASES = [
    ("non-integer duration (STRICT)", "INSERT INTO consultations VALUES (999, 1, 1, '2026-11-05', '09:00:00', 'abc', 20000);"),
    ("zero duration",                 "INSERT INTO consultations VALUES (999, 1, 1, '2026-11-05', '09:00:00', 0, 20000);"),
    ("duration > 1440",               "INSERT INTO consultations VALUES (999, 1, 1, '2026-11-05', '09:00:00', 1441, 20000);"),
    ("invalid date Feb 31",           "INSERT INTO consultations VALUES (999, 1, 1, '2026-02-31', '09:00:00', 15, 20000);"),
    ("keyword date 'now'",            "INSERT INTO consultations VALUES (999, 1, 1, 'now', '09:00:00', 15, 20000);"),
    ("invalid time 24:00:00",         "INSERT INTO consultations VALUES (999, 1, 1, '2026-11-05', '24:00:00', 15, 20000);"),
    ("invalid time 99:99:99",         "INSERT INTO consultations VALUES (999, 1, 1, '2026-11-05', '99:99:99', 15, 20000);"),
    ("case-variant duplicate code",   "INSERT INTO diagnoses VALUES (99, 's52.9', 'Dup', 10000);"),
    ("duplicate consultation diag",   "INSERT INTO consultation_diagnoses VALUES (102, 1, 35000);"),
    ("delete last diagnosis",         "DELETE FROM consultation_diagnoses WHERE consultation_id = 103 AND diagnosis_id = 4;"),
    ("move last diagnosis",           "UPDATE consultation_diagnoses SET consultation_id = 102 WHERE consultation_id = 103 AND diagnosis_id = 4;"),
    ("delete referenced diagnosis",   "DELETE FROM diagnoses WHERE diagnosis_id = 1;"),
    ("duplicate monthly bill",        "INSERT INTO monthly_bills VALUES (99, 1, '2026-10-01', 0, '2026-11-01 07:00:00');"),
    ("non-start-of-month bill",       "INSERT INTO monthly_bills VALUES (98, 3, '2026-11-15', 0, '2026-12-01 07:00:00');"),
    ("invalid bill issued_at",        "INSERT INTO monthly_bills VALUES (97, 3, '2026-11-01', 0, 'not-a-timestamp');"),
]


def load_db() -> sqlite3.Connection:
    conn = sqlite3.connect(":memory:")
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA foreign_keys = ON;")
    conn.executescript((ROOT / "schema.sql").read_text(encoding="utf-8"))
    conn.executescript((ROOT / "seed.sql").read_text(encoding="utf-8"))
    return conn


def run_statement(
    conn: sqlite3.Connection, patient_id: int, month_start: str, next_month_start: str
) -> list[sqlite3.Row]:
    sql = (ROOT / "statement.sql").read_text(encoding="utf-8")
    return conn.execute(
        sql,
        {"patient_id": patient_id, "month_start": month_start, "next_month_start": next_month_start},
    ).fetchall()


def strip_sql_comments(sql: str) -> str:
    return "\n".join(
        line.rstrip()
        for line in sql.splitlines()
        if line.strip() and not line.lstrip().startswith("--")
    ).strip()


def verify_docs() -> None:
    root = ET.fromstring((ROOT / "erd.svg").read_text(encoding="utf-8"))
    assert root.tag.endswith("svg")
    nodes = {(el.text or "").strip() for el in root.iter() if (el.text or "").strip()}
    assert not (EXPECTED_TABLES - nodes), f"missing tables in erd.svg: {EXPECTED_TABLES - nodes}"
    print("[PASS] erd.svg: valid XML containing all 7 schema tables")

    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    blocks = re.findall(r"```sql\n(.*?)\n```", readme, flags=re.DOTALL)
    stmt = strip_sql_comments((ROOT / "statement.sql").read_text(encoding="utf-8"))
    assert any(strip_sql_comments(b) == stmt for b in blocks), "README SQL out of sync with statement.sql"
    print("[PASS] README.md: embedded SQL matches statement.sql")


def main() -> int:
    if sqlite3.sqlite_version_info < (3, 37, 0):
        raise SystemExit(
            f"SQLite 3.37+ is required for STRICT tables (found {sqlite3.sqlite_version})"
        )
    verify_docs()
    conn = load_db()

    diag_tokens = {
        val.lower()
        for row in conn.execute("SELECT code, name FROM diagnoses").fetchall()
        for val in (row["code"], row["name"])
    }

    # Patient 1: multi-diagnosis, Nov 01 lower bound, same-day ordering, tariff immutability.
    rows_p1 = run_statement(conn, 1, "2026-11-01", "2026-12-01")
    assert list(rows_p1[0].keys()) == ALLOWED_COLUMNS
    for row in rows_p1:
        for val in row:
            if isinstance(val, str):
                assert not any(tok in val.lower() for tok in diag_tokens), f"diagnosis leaked: {val}"

    assert [
        (
            r["consultation_date"],
            r["consultation_cost_zar"],
            r["opening_balance_zar"],
            r["month_charges_zar"],
            r["month_payments_zar"],
            r["total_amount_owing_zar"],
        )
        for r in rows_p1
    ] == [
        ("2026-11-01", 1350.0, 250.0, 2170.0, 500.0, 1920.0),
        ("2026-11-01",  300.0, 250.0, 2170.0, 500.0, 1920.0),
        ("2026-11-18",  520.0, 250.0, 2170.0, 500.0, 1920.0),
    ]
    print("[PASS] patient 1: multi-diagnosis, Nov 01 bound, same-day ordering, tariff immutability")

    # Patient 2: zero visits in month, unpaid carried balance R350.
    rows_p2 = run_statement(conn, 2, "2026-11-01", "2026-12-01")
    assert len(rows_p2) == 1
    assert (
        rows_p2[0]["consultation_date"],
        rows_p2[0]["consultation_cost_zar"],
        rows_p2[0]["opening_balance_zar"],
        rows_p2[0]["total_amount_owing_zar"],
    ) == (None, None, 350.0, 350.0)
    print("[PASS] patient 2: zero-visit balance forward")

    # Patient 3: 16-min ceiling (2 blocks = R400) + R150 diagnosis = R550; paid in full.
    rows_p3 = run_statement(conn, 3, "2026-11-01", "2026-12-01")
    assert len(rows_p3) == 1
    assert (
        rows_p3[0]["consultation_date"],
        rows_p3[0]["consultation_cost_zar"],
        rows_p3[0]["total_amount_owing_zar"],
    ) == ("2026-11-30", 550.0, 0.0)
    print("[PASS] patient 3: 16-min ceiling boundary + Nov 30 bound + paid in full")

    # Patient 4: inactive zero-balance account suppressed.
    assert run_statement(conn, 4, "2026-11-01", "2026-12-01") == []
    print("[PASS] patient 4: inactive zero-balance suppressed")

    # Edge cases on an isolated DB: unknown patient, inverted dates, same-month prepayment,
    # multi-visit + multi-payment fan-out, and identical-timestamp tie-breaking.
    edge = load_db()
    assert run_statement(edge, 999, "2026-11-01", "2026-12-01") == []
    assert run_statement(edge, 1, "2026-12-01", "2026-11-01") == []
    assert run_statement(edge, 1, "2026-11-01", "2026-11-01") == []

    edge.execute("INSERT INTO payments VALUES (90, 4, '2026-11-05', 20000, 'EFT-PREPAY-01');")
    prepay = run_statement(edge, 4, "2026-11-01", "2026-12-01")
    assert len(prepay) == 1
    assert (
        prepay[0]["consultation_date"],
        prepay[0]["opening_balance_zar"],
        prepay[0]["month_payments_zar"],
        prepay[0]["total_amount_owing_zar"],
    ) == (None, 0.0, 200.0, -200.0)

    edge.execute("INSERT INTO payments VALUES (91, 4, '2026-11-20', 10000, 'EFT-PREPAY-02');")
    edge.execute("INSERT INTO consultations VALUES (402, 2, 4, '2026-11-10', '09:00:00', 15, 20000);")
    edge.execute("INSERT INTO consultation_diagnoses VALUES (402, 4, 10000), (402, 3, 15000);")
    edge.execute("INSERT INTO consultations VALUES (401, 1, 4, '2026-11-10', '09:00:00', 30, 20000);")
    edge.execute("INSERT INTO consultation_diagnoses VALUES (401, 4, 10000);")
    fanout = run_statement(edge, 4, "2026-11-01", "2026-12-01")
    assert [(r["consultation_cost_zar"], r["month_charges_zar"], r["month_payments_zar"], r["total_amount_owing_zar"]) for r in fanout] == [
        (500.0, 950.0, 300.0, 650.0),
        (450.0, 950.0, 300.0, 650.0),
    ]
    print("[PASS] edge cases: unknown ID, inverted dates, prepayment, fan-out stress, tie-break")

    # Query plan checks: SEARCH (not SCAN) on consultations, payments, and diagnosis FK index.
    plan = [
        r["detail"]
        for r in conn.execute(
            "EXPLAIN QUERY PLAN\n" + (ROOT / "statement.sql").read_text(encoding="utf-8"),
            {"patient_id": 1, "month_start": "2026-11-01", "next_month_start": "2026-12-01"},
        ).fetchall()
    ]
    assert any("SEARCH" in s and "idx_consultations_patient_date" in s for s in plan), plan
    assert any("SEARCH" in s and "idx_payments_patient_date" in s for s in plan), plan
    fk_plan = [
        r["detail"]
        for r in conn.execute(
            "EXPLAIN QUERY PLAN SELECT 1 FROM consultation_diagnoses WHERE diagnosis_id = 1"
        ).fetchall()
    ]
    assert any("SEARCH" in s and "idx_consultation_diagnoses_diagnosis" in s for s in fk_plan), fk_plan
    print("[PASS] query plan: SEARCH on consultations, payments, and diagnosis_id FK index")

    # Integrity constraints and triggers.
    for label, sql in INVALID_CASES:
        try:
            conn.execute(sql)
        except sqlite3.IntegrityError:
            continue
        raise AssertionError(f"expected IntegrityError for: {label}")
    print(f"[PASS] constraints: all {len(INVALID_CASES)} invalid writes rejected")

    print("\nSample output (Patient 1 - Thabo Mokoena, 2026-11):")
    print(f"{'Date':<12} {'Consultation':>13} {'Opening':>11} {'Month Chg':>12} {'Month Pay':>12} {'Total Owing':>13}")
    print("-" * 78)
    for r in rows_p1:
        print(
            f"{r['consultation_date']:<12} "
            f"{'R' + format(r['consultation_cost_zar'], ',.2f'):>13} "
            f"{'R' + format(r['opening_balance_zar'], ',.2f'):>11} "
            f"{'R' + format(r['month_charges_zar'], ',.2f'):>12} "
            f"{'R' + format(r['month_payments_zar'], ',.2f'):>12} "
            f"{'R' + format(r['total_amount_owing_zar'], ',.2f'):>13}"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
