# Problem 3: Clinical Consultation & Monthly Patient Billing

Relational schema and monthly patient statement SQL for a medical practice where each consultation captures one or more diagnoses and bills `R200` per 15 minutes plus the sum of captured diagnosis fees.

- [`erd.svg`](./erd.svg) - Crow's-Foot ERD (Part a)
- [`schema.sql`](./schema.sql) - Executable SQLite 3.37+ `STRICT` schema with constraints, indexes, and triggers
- [`seed.sql`](./seed.sql) - South African (`ZAR`) test data
- [`statement.sql`](./statement.sql) - Monthly patient statement query (Part b)
- [`verify.py`](./verify.py) - Python 3 stdlib verification suite

## Part (a): Database Design

![Entity Relationship Diagram](./erd.svg)

### Key Decisions & Assumptions

- **Exact integer cents & tariff snapshots:** Monetary values are stored as exact integer `ZAR` cents (`20000` = `R200.00`) to avoid SQLite `NUMERIC` floating-point drift, converting to Rand only in the final `SELECT`. Capture-time snapshots (`consultations.rate_per_15min_cents` and `consultation_diagnoses.fee_charged_cents`) preserve historical statements when live catalog tariffs change, and `ON DELETE RESTRICT` keeps clinical and financial records append-only.
- **15-minute ceiling billing:** The prompt specifies `R200` per 15 minutes without defining partial-block rounding. This model bills per started 15-minute block using exact integer ceiling arithmetic: `((duration_minutes + 14) / 15) * rate_per_15min_cents` (`15m = R200`, `16m = R400`).
- **Diagnosis confidentiality (POPIA):** Diagnoses live in `diagnoses` and `consultation_diagnoses`, separate from billing output. Aggregating diagnosis fees inside the query keeps direct-to-patient statements confidential while preserving structured ICD-10 records internally for clinical notes and medical-scheme claims.
- **True account balance & monthly uniqueness:** `payments` enables true amount owing (`opening + month_charges - month_payments`) rather than current-month charges alone, and `monthly_bills` records each issued statement with `UNIQUE (patient_id, billing_month)` enforcing at most one bill per patient per month.
- **SQLite portability vs. PostgreSQL production:** SQLite `STRICT` is used so the suite runs anywhere with only Python 3's standard library. In PostgreSQL, use native `BIGINT`/`DATE`/`TIMESTAMPTZ`, a stored `tstzrange` + `btree_gist` exclusion constraint (or PostgreSQL 18+ `WITHOUT OVERLAPS`) to prevent doctor double-booking, and `DEFERRABLE INITIALLY DEFERRED` constraint triggers to enforce `1..*` diagnoses at `INSERT` time as well as `DELETE`/`UPDATE`.

## Part (b): Monthly Patient Statement SQL

Exact query text from [`statement.sql`](./statement.sql):

```sql
WITH consultation_costs AS (
    SELECT
        c.consultation_id,
        c.consulted_on,
        c.started_at,
        ((c.duration_minutes + 14) / 15) * c.rate_per_15min_cents
            + COALESCE(SUM(cd.fee_charged_cents), 0) AS cost_cents
    FROM consultations AS c
    LEFT JOIN consultation_diagnoses AS cd
        ON cd.consultation_id = c.consultation_id
    WHERE c.patient_id = :patient_id
      AND c.consulted_on < :next_month_start
    GROUP BY
        c.consultation_id,
        c.consulted_on,
        c.started_at,
        c.duration_minutes,
        c.rate_per_15min_cents
),
statement_totals AS (
    SELECT
        p.patient_id,
        p.full_name AS patient_name,
        COALESCE(chg.prior_charges_cents, 0) - COALESCE(pay.prior_payments_cents, 0) AS opening_balance_cents,
        COALESCE(chg.month_charges_cents, 0) AS month_charges_cents,
        COALESCE(pay.month_payments_cents, 0) AS month_payments_cents
    FROM patients AS p
    CROSS JOIN (
        SELECT
            SUM(CASE WHEN consulted_on <  :month_start THEN cost_cents ELSE 0 END) AS prior_charges_cents,
            SUM(CASE WHEN consulted_on >= :month_start THEN cost_cents ELSE 0 END) AS month_charges_cents
        FROM consultation_costs
    ) AS chg
    CROSS JOIN (
        SELECT
            SUM(CASE WHEN paid_on <  :month_start THEN amount_cents ELSE 0 END) AS prior_payments_cents,
            SUM(CASE WHEN paid_on >= :month_start THEN amount_cents ELSE 0 END) AS month_payments_cents
        FROM payments
        WHERE patient_id = :patient_id
          AND paid_on < :next_month_start
    ) AS pay
    WHERE p.patient_id = :patient_id
      AND :month_start < :next_month_start
)
SELECT
    t.patient_id,
    t.patient_name,
    :month_start AS billing_month,
    c.consulted_on AS consultation_date,
    ROUND(c.cost_cents / 100.0, 2) AS consultation_cost_zar,
    ROUND(t.opening_balance_cents / 100.0, 2) AS opening_balance_zar,
    ROUND(t.month_charges_cents / 100.0, 2) AS month_charges_zar,
    ROUND(t.month_payments_cents / 100.0, 2) AS month_payments_zar,
    ROUND((t.opening_balance_cents + t.month_charges_cents - t.month_payments_cents) / 100.0, 2) AS total_amount_owing_zar
FROM statement_totals AS t
LEFT JOIN consultation_costs AS c
    ON c.consulted_on >= :month_start
WHERE c.consultation_id IS NOT NULL
   OR t.opening_balance_cents <> 0
   OR t.month_payments_cents <> 0
ORDER BY c.consulted_on, c.started_at, c.consultation_id;
```

### Query Notes

Diagnoses are collapsed per consultation in `consultation_costs` and payments are aggregated independently inside `statement_totals`, preventing join fan-out and omitting all diagnosis columns by construction. Statement-level totals repeat on each consultation row for flat mail-merge/PDF rendering (consumers read summary totals once rather than summing across rows). Patients with no visits in the month still receive one balance-forward row (`consultation_date = NULL`) if they carry a non-zero balance or made a payment; inactive `R0.00` accounts and inverted date bounds emit `0` rows.

Both base tables use upper-bounded index seeks (`idx_consultations_patient_date` and `idx_payments_patient_date` on `(patient_id = ? AND date < ?)`). At high multi-year volume per patient, `opening_balance_cents` can instead be seeded from the prior month's `monthly_bills` row to bound both seeks to `[month_start, next_month_start)`.

## Verification

Requires Python 3 with SQLite 3.37+ (standard library only; checks ERD XML, README/SQL sync, billing edge cases, diagnosis non-disclosure, `EXPLAIN QUERY PLAN` index seeks, and 15 invalid-write rejections).

From `problem3_sql/` (or `python3 problem3_sql/verify.py` from the repository root):

```bash
python3 verify.py
```

Sample output (Patient 1, `2026-11`):

```text
Date          Consultation     Opening    Month Chg    Month Pay   Total Owing
------------------------------------------------------------------------------
2026-11-01       R1,350.00     R250.00    R2,170.00      R500.00     R1,920.00
2026-11-01         R300.00     R250.00    R2,170.00      R500.00     R1,920.00
2026-11-18         R520.00     R250.00    R2,170.00      R500.00     R1,920.00
```
