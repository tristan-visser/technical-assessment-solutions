-- South African clinic test dataset (ZAR cents: 20000 = R200.00).

INSERT INTO doctors (doctor_id, full_name, practice_number, rate_per_15min_cents) VALUES
    (1, 'Dr. Sipho Ndlovu',   'MP-0418920', 20000),
    (2, 'Dr. Annelize Botha', 'MP-0529104', 20000);

INSERT INTO patients (patient_id, full_name, email) VALUES
    (1, 'Thabo Mokoena',        'thabo.mokoena@example.co.za'),
    (2, 'Naledi Dlamini',       'naledi.dlamini@example.co.za'),
    (3, 'Pieter van der Merwe', 'pieter.vdm@example.co.za'),
    (4, 'Zanele Khumalo',       'zanele.khumalo@example.co.za');

INSERT INTO diagnoses (diagnosis_id, code, name, current_fee_cents) VALUES
    (1, 'S52.9', 'Broken arm',            35000),
    (2, 'S09.9', 'Head injury',           45000),
    (3, 'S53.4', 'Sprained elbow',        15000),
    (4, 'Z09',   'Follow-up assessment',  10000),
    (5, 'J11.1', 'Influenza',             12000);

-- Patient 1 (Thabo Mokoena):
--   Oct 31: 30m (R400) + Sprained elbow (R150) = R550; paid R300 -> R250 opening balance.
--   Nov 01 09:15: 20m (2 blocks = R400) + Broken arm (R350) + Head injury (R450) + Sprained elbow (R150) = R1,350.
--   Nov 01 15:30: 15m (1 block  = R200) + Follow-up assessment (R100) = R300.
--   Nov 18 11:00: 30m (2 blocks = R400) + Influenza (R120) = R520.
--   Nov 20 payment: R500 -> Nov charges R2,170; total owing R250 + R2,170 - R500 = R1,920.
--   Dec 01: excluded from November statement.
INSERT INTO consultations
    (consultation_id, doctor_id, patient_id, consulted_on, started_at, duration_minutes, rate_per_15min_cents)
VALUES
    (101, 1, 1, '2026-10-31', '10:00:00', 30, 20000),
    (102, 1, 1, '2026-11-01', '09:15:00', 20, 20000),
    (103, 1, 1, '2026-11-01', '15:30:00', 15, 20000),
    (104, 2, 1, '2026-11-18', '11:00:00', 30, 20000),
    (105, 1, 1, '2026-12-01', '08:00:00', 15, 25000);

INSERT INTO consultation_diagnoses (consultation_id, diagnosis_id, fee_charged_cents) VALUES
    (101, 3, 15000),
    (102, 1, 35000),
    (102, 2, 45000),
    (102, 3, 15000),
    (103, 4, 10000),
    (104, 5, 12000),
    (105, 4, 10000);

INSERT INTO payments (payment_id, patient_id, paid_on, amount_cents, reference) VALUES
    (1, 1, '2026-10-31', 30000, 'EFT-20261031-01'),
    (2, 1, '2026-11-20', 50000, 'EFT-20261120-01'),
    (3, 1, '2026-12-01', 40000, 'EFT-20261201-01');

-- Patient 2 (Naledi Dlamini): Oct 28 visit (R350), zero Nov visits -> R350 balance forward.
INSERT INTO consultations
    (consultation_id, doctor_id, patient_id, consulted_on, started_at, duration_minutes, rate_per_15min_cents)
VALUES
    (201, 2, 2, '2026-10-28', '14:00:00', 15, 20000);

INSERT INTO consultation_diagnoses (consultation_id, diagnosis_id, fee_charged_cents) VALUES
    (201, 3, 15000);

-- Patient 3 (Pieter van der Merwe): Nov 30, 16m (2 blocks = R400) + R150 = R550; paid in full.
INSERT INTO consultations
    (consultation_id, doctor_id, patient_id, consulted_on, started_at, duration_minutes, rate_per_15min_cents)
VALUES
    (301, 1, 3, '2026-11-30', '16:45:00', 16, 20000);

INSERT INTO consultation_diagnoses (consultation_id, diagnosis_id, fee_charged_cents) VALUES
    (301, 3, 15000);

INSERT INTO payments (payment_id, patient_id, paid_on, amount_cents, reference) VALUES
    (4, 3, '2026-11-30', 55000, 'CARD-20261130-01');

-- Patient 4 (Zanele Khumalo): zero visits, zero balance -> suppressed from November statements.

INSERT INTO monthly_bills (bill_id, patient_id, billing_month, total_owing_cents, issued_at) VALUES
    (1, 1, '2026-10-01', 25000, '2026-11-01 06:00:00'),
    (2, 2, '2026-10-01', 35000, '2026-11-01 06:00:00');

-- December tariff increase: November statements must remain unchanged.
UPDATE doctors   SET rate_per_15min_cents = 25000 WHERE doctor_id = 1;
UPDATE diagnoses SET current_fee_cents    = 42000 WHERE diagnosis_id = 1;
