-- Monthly patient statement for a single patient and [month_start, next_month_start).
-- Omits all diagnosis columns; computes opening balance, monthly totals, and amount owing
-- without join fan-out. Emits 1 balance-forward row if a patient has no visits in the month
-- but carries a non-zero balance (or made a payment), and 0 rows for inactive zero-balance accounts.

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
