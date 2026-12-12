-- 0002_upload_auth.sql — Brief 1 of docs/stage2-upload-auth.md.
--
-- Baseline: infra/init.sql created users, projects, surveys, readings and
-- jobs when the container was first initialised. This file EXTENDS that
-- schema (it is never a re-creation) and is idempotent: every statement is
-- guarded with IF NOT EXISTS so running it again is a no-op.
-- Apply order: the migration runner tracks applied files in schema_migrations.
--
-- Owner decisions referenced below are from docs/stage2-upload-auth.md,
-- "Owner decisions and amendments (2026-12-10)".

-- users: explicit hashing algorithm + deactivation (design §2.1, decision 12)
ALTER TABLE users
    ADD COLUMN IF NOT EXISTS password_algo TEXT NOT NULL DEFAULT 'argon2id',
    ADD COLUMN IF NOT EXISTS is_active BOOLEAN NOT NULL DEFAULT TRUE;

-- surveys: upload-form fields + lifecycle (design §2.1).
-- name = title, location = site, method = method already exist; polarity and
-- nominal spacing come from the upload form (data-format.md §6.6); nominal
-- spacing is a QC reference only and is never stored as station distance.
ALTER TABLE surveys
    ADD COLUMN IF NOT EXISTS polarity_convention TEXT,
    ADD COLUMN IF NOT EXISTS nominal_spacing_m NUMERIC(8,2)
        CHECK (nominal_spacing_m IS NULL OR nominal_spacing_m > 0),
    ADD COLUMN IF NOT EXISTS status TEXT NOT NULL DEFAULT 'draft',
        -- draft | uploaded | parsing | parsed | parse_failed | ready
    ADD COLUMN IF NOT EXISTS format_version TEXT,
    ADD COLUMN IF NOT EXISTS created_by UUID REFERENCES users(id);

-- readings: the uploaded-files table (design §2.1). raw_file_path is kept for
-- legacy rows (decision 14) and can be dropped once confirmed empty.
ALTER TABLE readings
    ADD COLUMN IF NOT EXISTS kind TEXT NOT NULL DEFAULT 'sp_workbook',
        -- sp_workbook | gps_workbook
    ADD COLUMN IF NOT EXISTS original_filename TEXT,
    ADD COLUMN IF NOT EXISTS sha256 CHAR(64),
    ADD COLUMN IF NOT EXISTS s3_bucket TEXT,
    ADD COLUMN IF NOT EXISTS s3_key TEXT,
    ADD COLUMN IF NOT EXISTS size_bytes BIGINT,
    ADD COLUMN IF NOT EXISTS content_type TEXT,
    ADD COLUMN IF NOT EXISTS uploaded_by UUID REFERENCES users(id);

-- unique file per survey/kind/hash: duplicate uploads reuse the existing row
-- (decision 5). A unique INDEX (not a constraint) so IF NOT EXISTS works.
CREATE UNIQUE INDEX IF NOT EXISTS readings_unique_file
    ON readings (survey_id, kind, sha256);

-- jobs: typed queue payloads (design §2.1, decisions 2/3)
ALTER TABLE jobs
    ADD COLUMN IF NOT EXISTS type TEXT NOT NULL DEFAULT 'invert',
        -- parse | invert
    ADD COLUMN IF NOT EXISTS payload JSONB,
    ADD COLUMN IF NOT EXISTS attempts INT NOT NULL DEFAULT 0;

-- login sessions: the raw token is never stored, only its SHA-256.
-- Sliding expiry (decision 4): expires_at = last_seen_at + 7 days, capped at
-- created_at + 30 days.
CREATE TABLE IF NOT EXISTS sessions (
    id           UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    user_id      UUID NOT NULL REFERENCES users(id) ON DELETE CASCADE,
    token_hash   CHAR(64) NOT NULL UNIQUE,
    created_at   TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    expires_at   TIMESTAMPTZ NOT NULL,
    revoked_at   TIMESTAMPTZ,
    last_seen_at TIMESTAMPTZ
);

-- parsed v0.2.1 documents: append-only revisions (decision 8). The parser's
-- original output is never edited: parent_id links a revision to the one it
-- supersedes and revision_reason records why the revision exists
-- ('initial parse', 'join confirmed', 're-parse').
CREATE TABLE IF NOT EXISTS parsed_documents (
    id             UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    survey_id      UUID NOT NULL REFERENCES surveys(id) ON DELETE CASCADE,
    reading_id     UUID NOT NULL REFERENCES readings(id),
    gps_reading_id UUID REFERENCES readings(id),
    parent_id      UUID REFERENCES parsed_documents(id),
    revision_reason TEXT NOT NULL DEFAULT 'initial parse',
    format_version TEXT NOT NULL,
    parser_name    TEXT NOT NULL,
    parser_version TEXT NOT NULL,
    source_sha256  CHAR(64) NOT NULL,
    document       JSONB NOT NULL,
    warnings       JSONB NOT NULL DEFAULT '[]',
    created_at     TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS parsed_documents_survey
    ON parsed_documents (survey_id, created_at DESC);

-- join confirmations: who confirmed which join (offset), when. Append-only
-- end to end (decision 8): a confirmation produces a new parsed_documents
-- revision and this table points at both revisions.
CREATE TABLE IF NOT EXISTS join_confirmations (
    id                    UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    survey_id             UUID NOT NULL REFERENCES surveys(id) ON DELETE CASCADE,
    parsed_document_id    UUID NOT NULL REFERENCES parsed_documents(id),
    resulting_document_id UUID NOT NULL REFERENCES parsed_documents(id),
    gps_reading_id        UUID REFERENCES readings(id),
    join_key              TEXT,
    action                TEXT NOT NULL
        CHECK (action IN ('confirm', 'confirm_with_offset', 'reject')),
    applied_offset        INT,  -- gps_sn = station_sn + offset; NULL unless offset action
    confirmed_by          UUID NOT NULL REFERENCES users(id),
    confirmed_at          TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    evidence              JSONB,  -- QC warnings the user saw at decision time
    note                  TEXT
);

-- chart configuration per survey (x-axis rule from data-format.md §6.5)
CREATE TABLE IF NOT EXISTS plot_specs (
    id                    UUID PRIMARY KEY DEFAULT gen_random_uuid(),
    survey_id             UUID NOT NULL REFERENCES surveys(id) ON DELETE CASCADE,
    created_by            UUID REFERENCES users(id),
    kind                  TEXT NOT NULL DEFAULT 'profile',
    x_axis_mode           TEXT NOT NULL
        CHECK (x_axis_mode IN ('distance_m', 'station_id', 'id_x_spacing')),
    include_candidate_gps BOOLEAN NOT NULL DEFAULT FALSE,
    config                JSONB NOT NULL DEFAULT '{}',
    created_at            TIMESTAMPTZ NOT NULL DEFAULT NOW(),
    updated_at            TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
