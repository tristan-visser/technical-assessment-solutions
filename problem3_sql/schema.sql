-- Clinical consultation and monthly patient billing schema (SQLite 3.37+ STRICT DDL).
-- Monetary amounts are exact integer ZAR cents (20000 = R200.00) to avoid float drift.

PRAGMA foreign_keys = ON;

CREATE TABLE doctors (
    doctor_id            INTEGER PRIMARY KEY,
    full_name            TEXT    NOT NULL CHECK (LENGTH(TRIM(full_name)) > 0),
    practice_number      TEXT    NOT NULL UNIQUE COLLATE NOCASE CHECK (LENGTH(TRIM(practice_number)) > 0),
    rate_per_15min_cents INTEGER NOT NULL DEFAULT 20000 CHECK (rate_per_15min_cents >= 0)
) STRICT;

CREATE TABLE patients (
    patient_id           INTEGER PRIMARY KEY,
    full_name            TEXT    NOT NULL CHECK (LENGTH(TRIM(full_name)) > 0),
    email                TEXT    NOT NULL CHECK (LENGTH(TRIM(email)) > 0)
) STRICT;

CREATE TABLE diagnoses (
    diagnosis_id         INTEGER PRIMARY KEY,
    code                 TEXT    NOT NULL UNIQUE COLLATE NOCASE CHECK (LENGTH(TRIM(code)) > 0),
    name                 TEXT    NOT NULL CHECK (LENGTH(TRIM(name)) > 0),
    current_fee_cents    INTEGER NOT NULL CHECK (current_fee_cents >= 0)
) STRICT;

CREATE TABLE consultations (
    consultation_id      INTEGER PRIMARY KEY,
    doctor_id            INTEGER NOT NULL REFERENCES doctors (doctor_id) ON DELETE RESTRICT,
    patient_id           INTEGER NOT NULL REFERENCES patients (patient_id) ON DELETE RESTRICT,
    consulted_on         TEXT    NOT NULL CHECK (LENGTH(consulted_on) = 10 AND date(consulted_on, '+0 days') IS consulted_on),
    started_at           TEXT    NOT NULL CHECK (LENGTH(started_at) = 8 AND time(started_at, '+0 seconds') IS started_at),
    duration_minutes     INTEGER NOT NULL CHECK (duration_minutes BETWEEN 1 AND 1440),
    -- Snapshot of doctor's rate at capture time so later tariff changes never alter past bills.
    rate_per_15min_cents INTEGER NOT NULL DEFAULT 20000 CHECK (rate_per_15min_cents >= 0)
) STRICT;

CREATE TABLE consultation_diagnoses (
    consultation_id      INTEGER NOT NULL REFERENCES consultations (consultation_id) ON DELETE RESTRICT,
    diagnosis_id         INTEGER NOT NULL REFERENCES diagnoses (diagnosis_id) ON DELETE RESTRICT,
    -- Snapshot of diagnosis fee at capture time for historical bill immutability.
    fee_charged_cents    INTEGER NOT NULL CHECK (fee_charged_cents >= 0),
    PRIMARY KEY (consultation_id, diagnosis_id)
) STRICT;

CREATE TABLE payments (
    payment_id           INTEGER PRIMARY KEY,
    patient_id           INTEGER NOT NULL REFERENCES patients (patient_id) ON DELETE RESTRICT,
    paid_on              TEXT    NOT NULL CHECK (LENGTH(paid_on) = 10 AND date(paid_on, '+0 days') IS paid_on),
    amount_cents         INTEGER NOT NULL CHECK (amount_cents > 0),
    reference            TEXT    NOT NULL CHECK (LENGTH(TRIM(reference)) > 0)
) STRICT;

-- Issued monthly statements. UNIQUE (patient_id, billing_month) enforces at most one
-- bill per patient per calendar month.
CREATE TABLE monthly_bills (
    bill_id              INTEGER PRIMARY KEY,
    patient_id           INTEGER NOT NULL REFERENCES patients (patient_id) ON DELETE RESTRICT,
    billing_month        TEXT    NOT NULL CHECK (LENGTH(billing_month) = 10 AND date(billing_month, 'start of month') IS billing_month),
    total_owing_cents    INTEGER NOT NULL,
    issued_at            TEXT    NOT NULL CHECK (LENGTH(issued_at) = 19 AND datetime(issued_at, '+0 seconds') IS issued_at),
    UNIQUE (patient_id, billing_month)
) STRICT;

CREATE INDEX idx_consultations_patient_date
    ON consultations (patient_id, consulted_on, started_at);

CREATE INDEX idx_consultations_doctor_date
    ON consultations (doctor_id, consulted_on, started_at);

CREATE INDEX idx_consultation_diagnoses_diagnosis
    ON consultation_diagnoses (diagnosis_id);

CREATE INDEX idx_payments_patient_date
    ON payments (patient_id, paid_on);

-- Enforce 1..* diagnoses per consultation on DELETE and UPDATE OF consultation_id.
-- SQLite lacks deferred triggers for INSERT-time checks, so callers insert the
-- consultation and its diagnosis rows in one transaction.
CREATE TRIGGER trg_consultation_keep_diagnosis_delete
BEFORE DELETE ON consultation_diagnoses
FOR EACH ROW
WHEN (SELECT COUNT(*) FROM consultation_diagnoses WHERE consultation_id = OLD.consultation_id) <= 1
BEGIN
    SELECT RAISE(ABORT, 'a consultation must retain at least one diagnosis');
END;

CREATE TRIGGER trg_consultation_keep_diagnosis_update
BEFORE UPDATE OF consultation_id ON consultation_diagnoses
FOR EACH ROW
WHEN OLD.consultation_id <> NEW.consultation_id
 AND (SELECT COUNT(*) FROM consultation_diagnoses WHERE consultation_id = OLD.consultation_id) <= 1
BEGIN
    SELECT RAISE(ABORT, 'a consultation must retain at least one diagnosis');
END;
