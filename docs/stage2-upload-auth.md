# Stage 2 — Upload Route & Auth: Design Proposal

Date: 2026-12-09
Branch: `task/sp-upload-parse` (this document is read-only output: `/tmp/upload-auth-design.md`; no repo file modified, nothing committed)
Author: prepared from a read-only inspection

Inputs read: `backend/src/main.cpp`, `backend/src/sp_parser.hpp`,
`infra/docker-compose.yml`, `infra/init.sql`, `infra/seaweedfs-s3.json`,
`inversion-service/app.py`, `inversion-service/requirements.txt`,
`vault/02`, `vault/05`, `vault/06`, `vault/08`,
`docs/data-format.md` §6.6 (v0.2.1), vcpkg port catalog checks (real output
in the appendix).

---

## 0. Where things stand today (verified, not assumed)

| Piece | State |
|---|---|
| Auth | `POST /api/auth/login` and `POST /api/upload` are **literal placeholders** in `backend/src/main.cpp` (return `{"message": "auth coming soon"}` / `"upload coming soon"`). No session, no password check, no middleware. |
| Database | `infra/init.sql` already creates `users`, `projects`, `surveys`, `readings`, `jobs` (all UUID-keyed). **The backend never connects to PostgreSQL today** — no DB client is linked; the schema is only mounted into the container. |
| Object storage | SeaweedFS with S3 on :9000, identity `geocalc`/`geocalc_pass` (dev credentials per vault/08 rule 8), full Read/Write/List/Admin on one identity. No bucket creation step exists. |
| Queue | Redis 7-alpine, no config, no password, no queue keys. The `jobs` table exists but nothing enqueues. |
| Python service | FastAPI with only `/health` and `/echo`; called through `InversionClient` (cpp-httplib, `INVERSION_HOST`/`INVERSION_PORT`, 400/502 handling). |
| Parser | `sp_parser` (C++, previous step) produces v0.2.1 JSON + warnings; `parse_sp_workbook(sp, gps?, options)` with `nominal_spacing_m` (QC only) and `polarity_convention` (required for schema-valid output; omit → warn + intentionally invalid, §6.6). |
| Frontend | React shell with placeholder survey routes; Vite proxies `/api` → backend :8080 (vault/02). |

Consequence: the data model in §2 is **ALTERs to the existing tables plus new
tables** — nothing is duplicated. Because vault/08 rule 4 forbids touching
`infra/` without a brief, everything in §2 is a *proposal* for the migration
brief, not a change made here.

## 0.5 Owner decisions (answered 2026-12-10 — binding for the briefs in §5)

| # | Question | Decision |
|---|---|---|
| 1 | Project association | **Auto-create one default project per user; hide projects in the UI for now.** |
| 2 | Worker model | **Same binary run in `--worker` mode as a separate process** (isolates crashes, reuses the parser). |
| 3 | Job retries | **2 attempts, then final.** Show the error to the user; no alerting. |
| 4 | Session lifetime | **7-day sliding expiry with a 30-day absolute cap.** |
| 5 | Duplicate uploads | **Return the existing file and job — no error, no re-parse.** |
| 6 | Size limits | **25 MiB per file, 60 MiB per request, configurable from the environment.** |
| 7 | Who confirms joins | **The survey creator only, for now.** |
| 8 | Document revisions | **Append-only — including confirmations** (a confirmation produces a new revision). |
| 9 | Object storage | **Bucket `geo-invert-uploads`; immutable objects keyed by sha256.** |
| 10 | Suggestion thresholds | **Keep 80 % / 0.5 m. No low-confidence suggestions. Show the per-station distance comparison so the user can judge.** |
| 11 | Unsupported methods | **Visible but disabled, marked "coming soon".** |
| 12 | Identity | **Email + password; users created by the CLI** (no self-registration). Revisit GitHub SSO later. |
| 13 | Migrations | **Run automatically at startup, under the (advisory) lock.** |
| 14 | `readings.raw_file_path` | **Keep for now; drop later once confirmed empty.** |

---

## 1. Auth

### 1.1 What exists today

- `main.cpp:41-47`: `POST /api/auth/login` returns `{"message": "auth coming soon"}` for **any** body.
- `main.cpp:50-56`: `POST /api/upload` likewise.
- `infra/init.sql`: `users (id UUID, email UNIQUE, password_hash TEXT, full_name, created_at)` — the column we need is already there, but nothing writes or checks it.
- No session store, no cookie handling, no per-request identity anywhere.

### 1.2 Options

| | A. Server-side sessions | B. JWT (HS256) | C. HTTP Basic / gateway auth |
|---|---|---|---|
| Mechanism | login verifies password → 32-byte random token in `HttpOnly` cookie; `sessions` table stores SHA-256(token); protected routes load the session | signed token (HMAC with server secret) sent as `Authorization: Bearer` | credentials on every request, or delegated to an external proxy |
| Revocation | **immediate** (delete/expire row) | hard — needs a denylist, which reintroduces state | not applicable |
| Per-request cost | 1 indexed DB lookup | none (verify signature) | none |
| Secret management | none (random tokens) | a signing secret to store/rotate | n/a |
| Logout | delete row | awkward (denylist or short-expiry + refresh) | n/a |
| Fits first-party SPA | yes | overkill | poor UX |
| Extra vcpkg deps | none beyond DB client | none (Crow/OpenSSL can sign) | none |

### 1.3 Password hashing

- **Use the vcpkg `argon2` port (20190702, the reference implementation) — Argon2id**, the OWASP-recommended default. Parameters stored in the standard PHC string (`$argon2id$v=19$m=19456,t=2,p=1$<salt>$<hash>`) inside the existing `users.password_hash` column, so costs can be raised later without a schema change. Verify with constant-time comparison (`argon2_verify`). Per-user random 16-byte salt.
- OWASP-minimum starting parameters: `m=19456 KiB (19 MiB), t=2, p=1`; these live in the PHC string, not in code.
- Alternatives present in the catalog: `libxcrypt` 4.5.2 (bcrypt/yescrypt) and OpenSSL (PBKDF2-HMAC-SHA-256 / scrypt). Both acceptable fallbacks; **hand-rolled hashing (SHA-256 + salt, etc.) is off the table.**
- Add `users.password_algo TEXT NOT NULL DEFAULT 'argon2id'` so the algorithm is explicit and per-row (migration-friendly).
- Session tokens: 32 bytes from `getrandom(2)` (Linux; `<sys/random.h>`), cookie carries the raw token, DB stores `SHA-256(token)` — the `sha256_hex()` helper already exists in `backend/src/sha256.cpp`, so a token leak of the DB does not leak usable cookies.

### 1.4 Recommendation

**Option A (server-side session cookie) with Argon2id password hashing.**
Per decision 4, sessions use a **7-day sliding expiry** (every authenticated
request pushes `expires_at` out to `last_seen_at + 7 days`) with a **30-day
absolute cap** from `created_at`; the cookie `Max-Age` tracks the sliding
window. Per decision 12 there is **no self-registration**: users are created
by a CLI tool (`backend/tools/user_add`) that hashes the password and inserts
the row. Reasons:

1. **Revocability is real.** Auth is being added incrementally (vault/05); being able to kill a session row immediately (lost laptop, bug, compromised cookie) is worth one DB lookup per request at this scale (a handful of users).
2. **Zero CORS friction** (see §1.5): the cookie is first-party through the Vite proxy in dev and through Crow serving the built SPA in production. JWT in `localStorage` would trade that for XSS exposure; JWT in a cookie needs CSRF protection anyway, at which point sessions are simpler.
3. **The infrastructure already exists**: `users.password_hash`, PostgreSQL, and a SHA-256 helper are all in place; Argon2id is one vcpkg line.
4. JWT's statelessness buys nothing for a first-party SPA and makes logout/rotation genuinely harder. Basic auth has no logout and no clean audit trail.

Concretely: `POST /api/auth/login {email, password}` → 200 + `Set-Cookie: geo_session=<token>; HttpOnly; SameSite=Lax; Path=/; Max-Age=604800` (+ `; Secure` when the request is HTTPS) → `GET /api/auth/me` → `POST /api/auth/logout` (deletes the session row + clears the cookie). Protected routes call a small `require_user(req)` guard that returns 401 with the standard error envelope when the session is missing/expired/revoked. Crow 1.3.5 supports real middleware (`crow::App<AuthMiddleware>`); an explicit guard helper is recommended for readability — either is acceptable, one must be chosen per brief.

### 1.5 Codespaces / CORS constraints

- **Dev (today):** the browser only ever talks to the Vite dev server (:5173), which proxies `/api` → backend :8080 (vault/02). From the browser's point of view everything is one origin → session cookies are first-party, **no CORS anywhere**. Codespaces forwards :5173 as `https://<codespace>-5173.app.github.dev`; the proxy runs inside the codespace, so this holds there too.
- **Production (proposed):** serve the built React bundle as static files from Crow itself → still one origin, still no CORS.
- **If split origins are ever needed** (e.g. `…-8080.app.github.dev` hit directly): cookies must be `SameSite=None; Secure`, and the backend must answer `Access-Control-Allow-Origin: <exact origin>` + `Access-Control-Allow-Credentials: true` + explicit `Access-Control-Allow-Headers` — wildcard `*` is illegal with credentials. This is the path to avoid; the proxy/static-file approach removes the whole class of bugs.
- CSRF: `SameSite=Lax` + JSON-only bodies + requiring a custom header (`X-Requested-With: fetch`) on state-changing routes is adequate for a same-origin SPA; no token-in-page scheme needed.

---

## 2. Data model (extends `infra/init.sql` — nothing duplicated)

The existing tables already cover users, grouping (projects), survey identity, raw files, and jobs. The proposal **ALTERs those** and adds four new tables. All keys are UUID, `TIMESTAMPTZ`, and `ON DELETE CASCADE` consistent with the existing style.

### 2.1 ALTERs to existing tables

```sql
-- users: explicit algorithm + deactivation
ALTER TABLE users
  ADD COLUMN IF NOT EXISTS password_algo TEXT NOT NULL DEFAULT 'argon2id',
  ADD COLUMN IF NOT EXISTS is_active   BOOLEAN NOT NULL DEFAULT TRUE;

-- surveys: upload-form fields + lifecycle
-- (name = title, location = site, method = method already exist)
ALTER TABLE surveys
  ADD COLUMN IF NOT EXISTS polarity_convention TEXT,
  ADD COLUMN IF NOT EXISTS nominal_spacing_m   NUMERIC(8,2)
      CHECK (nominal_spacing_m IS NULL OR nominal_spacing_m > 0),
  ADD COLUMN IF NOT EXISTS status         TEXT NOT NULL DEFAULT 'draft',
      -- draft | uploaded | parsing | parsed | parse_failed | ready
  ADD COLUMN IF NOT EXISTS format_version TEXT,
  ADD COLUMN IF NOT EXISTS created_by     UUID REFERENCES users(id);

-- readings: this is the uploaded-files table; give it real file metadata
ALTER TABLE readings
  ADD COLUMN IF NOT EXISTS kind             TEXT NOT NULL DEFAULT 'sp_workbook',
      -- sp_workbook | gps_workbook
  ADD COLUMN IF NOT EXISTS original_filename TEXT,
  ADD COLUMN IF NOT EXISTS sha256           CHAR(64),
  ADD COLUMN IF NOT EXISTS s3_bucket        TEXT,
  ADD COLUMN IF NOT EXISTS s3_key           TEXT,
  ADD COLUMN IF NOT EXISTS size_bytes       BIGINT,
  ADD COLUMN IF NOT EXISTS content_type     TEXT,
  ADD COLUMN IF NOT EXISTS uploaded_by      UUID REFERENCES users(id);
-- raw_file_path is kept for existing rows; new rows use s3_key (owner question: drop later?)
ALTER TABLE readings
  ADD CONSTRAINT readings_unique_file UNIQUE (survey_id, kind, sha256);

-- jobs: make it queue-agnostic and typed
ALTER TABLE jobs
  ADD COLUMN IF NOT EXISTS type    TEXT NOT NULL DEFAULT 'invert',
      -- parse | invert
  ADD COLUMN IF NOT EXISTS payload JSONB,
  ADD COLUMN IF NOT EXISTS attempts INT NOT NULL DEFAULT 0;
```

### 2.2 New tables

```sql
-- login sessions (raw token never stored; only its SHA-256).
-- Sliding expiry (decision 4): expires_at = last_seen_at + 7 days,
-- capped at created_at + 30 days.
CREATE TABLE IF NOT EXISTS sessions (
  id          UUID PRIMARY KEY DEFAULT gen_random_uuid(),
  user_id     UUID NOT NULL REFERENCES users(id) ON DELETE CASCADE,
  token_hash  CHAR(64) NOT NULL UNIQUE,
  created_at  TIMESTAMPTZ NOT NULL DEFAULT NOW(),
  expires_at  TIMESTAMPTZ NOT NULL,
  revoked_at  TIMESTAMPTZ,
  last_seen_at TIMESTAMPTZ
);

-- the parsed v0.2.1 documents (append-only revisions)
CREATE TABLE IF NOT EXISTS parsed_documents (
  id             UUID PRIMARY KEY DEFAULT gen_random_uuid(),
  survey_id      UUID NOT NULL REFERENCES surveys(id) ON DELETE CASCADE,
  reading_id     UUID NOT NULL REFERENCES readings(id),       -- SP workbook
  gps_reading_id UUID REFERENCES readings(id),                -- GPS workbook
  format_version TEXT NOT NULL,
  parser_name    TEXT NOT NULL,
  parser_version TEXT NOT NULL,
  source_sha256  CHAR(64) NOT NULL,
  document       JSONB NOT NULL,          -- the full v0.2.1 JSON
  warnings       JSONB NOT NULL DEFAULT '[]',
  created_at     TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
CREATE INDEX IF NOT EXISTS parsed_documents_survey
  ON parsed_documents (survey_id, created_at DESC);

-- who confirmed which join (offset), when — audit trail.
-- Append-only (decision 8): a confirmation inserts a NEW parsed_documents
-- revision; this table points at both the decided-on and resulting revisions.
CREATE TABLE IF NOT EXISTS join_confirmations (
  id                    UUID PRIMARY KEY DEFAULT gen_random_uuid(),
  survey_id             UUID NOT NULL REFERENCES surveys(id) ON DELETE CASCADE,
  parsed_document_id    UUID NOT NULL REFERENCES parsed_documents(id),
  resulting_document_id UUID NOT NULL REFERENCES parsed_documents(id),
  gps_reading_id        UUID REFERENCES readings(id),
  join_key              TEXT,
  action                TEXT NOT NULL
      CHECK (action IN ('confirm', 'confirm_with_offset', 'reject')),
  applied_offset        INT,        -- gps_sn = station_sn + offset; NULL unless offset action
  confirmed_by          UUID NOT NULL REFERENCES users(id),
  confirmed_at          TIMESTAMPTZ NOT NULL DEFAULT NOW(),
  evidence              JSONB,      -- QC warnings the user saw at decision time
  note                  TEXT
);

-- chart configuration per survey (x-axis rule from §6.5)
CREATE TABLE IF NOT EXISTS plot_specs (
  id                   UUID PRIMARY KEY DEFAULT gen_random_uuid(),
  survey_id            UUID NOT NULL REFERENCES surveys(id) ON DELETE CASCADE,
  created_by           UUID REFERENCES users(id),
  kind                 TEXT NOT NULL DEFAULT 'profile',
  x_axis_mode          TEXT NOT NULL
      CHECK (x_axis_mode IN ('distance_m', 'station_id', 'id_x_spacing')),
  include_candidate_gps BOOLEAN NOT NULL DEFAULT FALSE,
  config               JSONB NOT NULL DEFAULT '{}',
  created_at           TIMESTAMPTZ NOT NULL DEFAULT NOW(),
  updated_at           TIMESTAMPTZ NOT NULL DEFAULT NOW()
);
```

### 2.2.1 Mapping of upload-form fields → existing columns

| Form field | Column | Note |
|---|---|---|
| method (dropdown) | `surveys.method` (exists) | only `sp` accepted in Stage 2 |
| title | `surveys.name` (exists) | required |
| site | `surveys.location` (exists) | optional |
| polarity_convention | `surveys.polarity_convention` (NEW) | required by §6.6 |
| nominal_spacing_m | `surveys.nominal_spacing_m` (NEW) | optional, QC reference only (§6.5) |

### 2.3 Relations

```
users 1──N sessions
users 1──N projects 1──N surveys 1──N readings (uploaded files: SP + GPS)
                       survey 1──N parsed_documents 1──N join_confirmations
                       survey 1──N jobs (one per file to parse / later invert)
                       survey 1──N plot_specs
readings 1──N jobs (the file a job processes)
```

`parsed_documents` is **append-only**: a re-parse adds a revision; "latest" is
the newest row per survey. Consumers read the latest; `join_confirmations`
references the exact document revision the user decided on (§4).

---

## 3. Upload flow

### 3.1 Route set

| Method & path | Auth | Purpose |
|---|---|---|
| `POST /api/auth/login` | none | verify credentials, create session |
| `POST /api/auth/logout` | session | revoke session |
| `GET  /api/auth/me` | session | current user |
| `POST /api/upload` | session | multipart upload → S3 → queue |
| `GET  /api/jobs/{id}` | session | job status (queued/running/succeeded/failed) |
| `GET  /api/surveys/{id}` | session | survey + latest parsed document |
| `GET  /api/surveys/{id}/joins` | session | candidate joins (§4) |
| `POST /api/surveys/{id}/joins/{index}/confirm` | session | confirm/reject (§4) |
| `GET/POST /api/surveys/{id}/plots` | session | plot specs |

### 3.2 Flow

```
browser ──multipart──▶ POST /api/upload (guard: session)
  1. validate fields + files (table §3.3)          ──fail──▶ 4xx envelope
  2. ensure the user's default project exists (decision 1);
     INSERT surveys (status='uploaded')            (libpqxx)
  3. stream each file to SeaweedFS (bucket geo-invert-uploads, decision 9):
       PUT uploads/{sha256}/{original_filename}    (immutable, sha256-keyed;
       SHA-256 computed while streaming)
  4. INSERT readings rows (kind, sha256, s3_key, size, uploaded_by)
  5. INSERT jobs (type='parse', status='queued', payload={reading_ids, options})
  6. LPUSH geo:jobs {"job_id": <jobs.id>, "type": "parse", ...}
  7. respond 202 {survey_id, job_ids}
worker process (SAME binary in --worker mode, decision 2; BRPOP geo:jobs):
  8. mark job running; GET file(s) from SeaweedFS
  9. parse_sp_workbook(sp, gps?, {polarity_convention, nominal_spacing_m})
 10. INSERT parsed_documents (document JSONB + warnings array)
 11. job succeeded; surveys.status='parsed'  (or 'parse_failed' + error)
  retry policy (decision 3): 2 attempts total, then final; the error is shown
  to the user via the status route; no alerting.
```

Notes:

- **Worker (decision 2):** the backend binary gains a `--worker` mode run as a
  separate process (`backend/build/sp_server --worker`); it consumes the queue
  and links the same `sp_parser` library. Crashes in parsing cannot take the
  API server down, and both processes share one codebase.
- **Retries (decision 3):** a failed job is retried once (2 attempts total,
  `jobs.attempts` counter), then marked final; the error is surfaced to the
  user through the status route. No alerting.
- The queue exists per vault/02 ("Stage 2 must use the Redis job queue, not
  one blocking request"). Parsing takes seconds, not minutes, but using the
  same queue as the later inversion jobs keeps one pattern.
- The **`jobs` table is the source of truth**; Redis is only transport. On
  backend start, re-enqueue any job still `queued`/`running` older than a
  threshold (crash recovery). Attempt counter in `jobs.attempts`.
- The worker runs `parse_sp_workbook` in-process (the library is already
  linked). A separate worker binary is an alternative (§6).
- Server-side schema validation of the produced document is possible with the
  vcpkg `json-schema-validator` 2.4.0 port (available; appendix) — recommended
  so a broken parser build can never store an invalid document silently.

### 3.3 Required form fields (multipart/form-data)

| Field | Kind | Required | Validation |
|---|---|---|---|
| `method` | dropdown | yes | must be `sp` in Stage 2; `ves/hp/ert2d/ip/ert3d` → 422 "method not yet supported" |
| `title` | text | yes | non-empty after trim, ≤ 200 chars |
| `site` | text | no | ≤ 200 chars |
| `polarity_convention` | text | **yes** | non-empty after trim; this is §6.6 — without it the record cannot validate |
| `nominal_spacing_m` | number | no | > 0 if present; QC reference only, never stored as `distance_m` |
| `sp_workbook` | file | yes | exactly one |
| `gps_workbook` | file | no | at most one |

### 3.4 File validation rules

| Rule | Behaviour |
|---|---|
| extension must be `.xlsx` | else 422 `unsupported_extension` — **`.xls` is rejected** with "legacy .xls is not supported; re-save as .xlsx" |
| filename starting `~$` | 422 `lock_file` ("Excel lock file — re-save the workbook") |
| magic bytes `PK\x03\x04` | else 422 (extension lies about content) |
| per-file size | ≤ 25 MiB → else 413 (limit configurable via env) |
| total request size | ≤ 60 MiB → else 413 |
| zero-byte file | 422 |
| duplicate (survey_id, kind, sha256) | **not an error** (decision 5): return the existing reading id and job, no re-parse — HTTP 200 with `"duplicate": true` in the body |
| original filename | stored for display only; never used to build paths (S3 key uses survey id + hash) |

### 3.5 Error responses

One envelope, extending the existing `error_response` shape in `main.cpp`:

```json
{ "status": "error", "code": "missing_polarity_convention",
  "message": "polarity_convention is required (data-format.md §6.6)",
  "details": [] }
```

| HTTP | Codes |
|---|---|
| 400 | malformed multipart body |
| 401 | `no_session`, `session_expired`, `session_revoked` |
| 403 | `user_inactive` |
| 404 | unknown survey/job |
| 413 | `file_too_large`, `request_too_large` |
| 422 | `missing_polarity_convention`, `unsupported_extension`, `lock_file`, `not_xlsx_content`, `unsupported_method`, `bad_nominal_spacing`, `empty_file` |
| 500/502 | `storage_unavailable`, `queue_unavailable` |

---

## 4. Join-confirmation step

Background: the parser always attempts exact S/N matching and, when the S/N
ranges differ, stores `confirmed: false` plus both unmatched lists
(data-format.md §5.1). Group 5's GPS Distance column suggests a −1 key offset
(gps_sn = station_sn − 1) and Group 2's 12→14 step suggests GPS 14 is station
13 — evidence a human must judge. The parser never applies offsets.

**Convention used everywhere: `gps_sn = station_sn + offset`** (so Group 5's
suggested offset is **−1**, and `offset = 0` is the plain exact match).

### 4.1 List candidate joins

`GET /api/surveys/{id}/joins` — reads the latest `parsed_documents` row and
returns, per `joined_sources[]` entry:

```json
{ "index": 0,
  "file": "GRP 5 GPS  Coordinates.xlsx",
  "sha256": "…",
  "join_key": "S/N",
  "confirmed": false,
  "candidate": true,
  "matched_count": 20,
  "unmatched_source_ids": [0],
  "unmatched_station_ids": [21],
  "offset_suggestion": { "offset": -1,
      "basis": "20/20 matched stations: GPS Distance − SP Distance = +10 m (constant); median GPS step 10.4 m" },
  "per_station_distances": [
      { "station_id": 1, "gps_distance_m": 10, "sp_distance_m": 0 },
      { "station_id": 2, "gps_distance_m": 20, "sp_distance_m": 10 } ],
  "qc_flags": ["GPS distance disagrees with SP distance for station 1 (gps 10 m, sp 0 m)"] }
```

Per decision 10 the suggestion appears **only** when the 80 % / 0.5 m
thresholds are met (no low-confidence variant), and the response carries the
**per-station distance comparison** so the user can judge the offset
themselves.

**Offset suggestion algorithm (server-side, deterministic):** for every
matched station where both the SP `distance_m` and the GPS `Distance` column
exist, compute `delta = gps_distance − sp_distance`. If at least 80 % of the
deltas are within 0.5 m of a constant `d`, and `|d| ≥ half the median GPS
step`, suggest `offset = round(−d / step)` with `step` = median GPS step (or
nominal spacing when provided). Otherwise no suggestion is attached. The
thresholds (80 %, 0.5 m) are owner questions (§6).

### 4.2 Confirm / reject

`POST /api/surveys/{id}/joins/{index}/confirm`

```json
{ "action": "confirm_with_offset", "offset": -1,
  "note": "GPS Distance column lines up shifted by one station" }
```

- `action`: `confirm` (accept exact match, offset 0) | `confirm_with_offset`
  (apply the given offset) | `reject` (drop the candidate join).
- **Authorisation (decision 7):** only the survey creator may confirm or
  reject; anyone else gets 403.
- **Append-only (decision 8):** the confirmation does not mutate the existing
  document. The server **recomputes the join itself** with the offset (never
  trusting client-supplied match lists) and inserts a **new
  `parsed_documents` revision** with the confirmed join applied; the audit row
  in `join_confirmations` records `parsed_document_id` (the revision the user
  decided on), `resulting_document_id` (the new revision), who, when, the
  action, the applied offset, and the QC evidence the user saw.
- On success the response returns the new revision id; subsequent
  `GET /joins` and `GET /api/surveys/{id}` read the latest revision, which
  shows `confirmed: true, candidate: false`.

### 4.3 Gating for consumers

Per §5.1 rule 4, `gps` values inside a document whose join is
`confirmed: false` are **candidates**: `GET /api/surveys/{id}` returns them
unchanged (the data is stored), but every consumer must gate:

- plot specs default `include_candidate_gps = false` → the profile chart plots
  the line without GPS coordinates until the join is confirmed;
- QC/exports must not present candidate coordinates as positions.

The confirmation action is what flips the gate. Re-parsing a workbook creates
a new document revision whose joins start unconfirmed again (the audit trail
shows the prior decision).

---

## 5. Build order — one opencode brief per task

Each brief names its files, stays within vault/08 rules, and ends with a
review request. Acceptance tests are explicit and runnable.

| # | Brief | Scope | Acceptance tests |
|---|---|---|---|
| 1 | **DB access layer** | add `libpqxx` to `backend/vcpkg.json`; `src/db.{hpp,cpp}` (connection from `DATABASE_URL` env); `backend/migrations/*.sql` + a runner applied **automatically at startup under a `pg_advisory_lock`** (decision 13; tracks applied files in a `schema_migrations` table); the ALTERs/new tables of §2 as `0002_upload_auth.sql` | backend starts against the compose Postgres and applies migrations idempotently; second start applies nothing; concurrent starts are serialised by the lock; integration test inserts/reads a row |
| 2 | **Auth core** | Argon2id (`argon2` port) hash/verify + `sessions` table + `login/logout/me` routes + `require_user` guard; update the login placeholder; cookie flags per §1.4; **`backend/tools/user_add` CLI creates users (decision 12 — no register route)** | wrong password → 401; login sets `HttpOnly` cookie; `/api/auth/me` with a valid cookie returns the user; logout revokes (old cookie → 401); `users.password_hash` starts with `$argon2id$`; CLI-created user can log in; hashes never appear in logs |
| 3 | **S3 storage helper** | `minio-cpp` (0.4.0, in catalog) or hand-rolled SigV4 over cpp-httplib; `src/s3.{hpp,cpp}`; bucket **`geo-invert-uploads`** auto-create at startup (decision 9; env: endpoint/key/secret/bucket) | PUT+GET round-trip of a test blob returns identical bytes; SHA-256 matches; delete works; runs against the compose SeaweedFS |
| 4 | **Upload route** | multipart parsing (Crow multipart), field/file validation (§3.3–3.4), S3 PUT while hashing (immutable sha256 keys), `readings` + `jobs` rows, Redis LPUSH, 202; **duplicate → return the existing file and job without re-parse (decision 5)**; **default project auto-created (decision 1)**; size limits from env (decision 6); method dropdown with unsupported methods disabled "coming soon" (decision 11) | happy path: 202 + rows in DB + object in S3 (verified by GET); re-upload of the same file returns the existing ids without a new parse; `.xls`, `~$file`, wrong magic, missing `polarity_convention`, oversized → the exact 4xx codes of §3.5; unauthenticated → 401 |
| 5 | **Parse worker + status** | **`--worker` mode of the same binary, run as a separate process (decision 2)**; Redis BRPOP consumer; download from S3; call `parse_sp_workbook` with the survey's form options; store `parsed_documents` (+ warnings); job/status transitions; **2 attempts then final (decision 3)**; startup re-enqueue | uploading a synthetic fixture ends `parsed` with a document that validates against the schema; a corrupt workbook ends `parse_failed` with the parser error text shown by the status route; `GET /api/jobs/{id}` reports queued→running→succeeded; crash mid-job → re-enqueued on restart |
| 6 | **Join confirmation API** | `GET /joins` with offset suggestion (algorithm §4.1) **and per-station distance comparison**; confirm/reject endpoint; `join_confirmations` audit row; **append-only: confirmation inserts a new parsed_documents revision (decision 8)**; **creator-only authorisation (decision 7)** | a Group-5-shaped fixture lists `offset_suggestion.offset = -1` plus the per-station distance rows; confirm applies the offset, recomputes matched lists, records user/time and produces a new revision that becomes the latest; non-creator → 403; reject keeps the join unset; confirm requires a session |
| 7 | **Plot specs** | store/list plot specs; resolve the x-axis per §6.5 (`distance_m` → else `id_x_spacing` — never silently); `include_candidate_gps` gating | survey with distances → `x_axis_mode = distance_m`; survey without → `id_x_spacing` only after the owner supplies spacing; candidate GPS excluded unless `include_candidate_gps = true` **and** the join is confirmed |
| 8 | **Hardening pass** | unify the error envelope everywhere; static-file serving of the built frontend (single origin, kills CORS); request logging without secrets; rate-limit login attempts | every error route returns the §3.5 envelope; login brute-force throttled; SPA served from Crow at `/` |

Brief 1 must come first (everything needs DB); 2 and 3 are independent of each
other; 4 depends on 2+3; 5 on 4; 6 and 7 on 5; 8 last.

---

## 6. Open questions — answered by the owner (2026-12-10)

All 14 questions were answered; the decisions are recorded in §0.5 and folded
into the sections and briefs above (worker mode, session expiry, duplicate
handling, join-confirmation authorisation, append-only revisions, bucket and
key layout, suggestion thresholds, migrations lock, `raw_file_path` retention).
No open questions remain for this design; anything new that surfaces during
the briefs goes back to the owner before it is guessed at.

---

## Appendix — vcpkg availability checked today (real output)

```console
$ ./vcpkg/vcpkg search argon2 / minio-cpp / libpqxx / json-schema-validator …
argon2                 (port present; version 20190702 "Password-hashing library.")
minio-cpp          0.4.0   The MinIO C++ Client SDK … any Amazon S3 comp…
libpqxx           8.0.2    The official* C++ client API for PostgreSQL.
json-schema-validator 2.4.0  C++ library for validating JSON documents based on a JSON Schema.
aws-sdk-cpp           (port present; heavy)
libxcrypt         4.5.2    modern library for one-way hashing of passwords
openssl               (port present)
libsodium             NOT a port (only a feature of folly) → Argon2id comes from the argon2 port
```

## Owner decisions and amendments (2026-12-10)

- Revisions: parsed_documents is append-only. A join confirmation creates a NEW revision (columns parent_id and revision_reason added); the parser's original output is never edited.
- New brief 5b before the join API: parser options gps_offset and limit_to_station_ids, plus provenance fields applied_offset and confirmed_by_user (additive schema v0.2.2). A single offset cannot fix Group 2 (needs limit_to_station_ids); suggestions only cover cases with a distance column (Group 5).
- Users: no public signup. Brief 2 adds a CLI `backend --create-user <email>`; minimum password length 12. Also check the Origin header on every state-changing request.
- Upload: before xlnt opens a file, read the zip central directory and cap total uncompressed size and entry count. Check Crow's request body limit setting; the body is buffered in memory.
- Worker: same binary in --worker mode as a separate process. Claim jobs with SELECT ... FOR UPDATE SKIP LOCKED. 2 attempts, then parse_failed.
- Migrations: backend/migrations/, applied at startup under a Postgres advisory lock, tracked in schema_migrations; infra/init.sql is the baseline and is not edited.
- Add GET /api/surveys (list) to the route set.
- Answers: one default project per user (hidden in UI); sessions 7 days sliding, 30 days absolute; duplicate upload returns the existing file and job; limits 25 MiB per file, 60 MiB per request (env-configurable); only the survey creator confirms joins; bucket geo-invert-uploads, sha256-keyed immutable objects; offset suggestion keeps 80%/0.5 m and shows no low-confidence suggestions (show the per-station distance comparison instead); unsupported methods visible but disabled; email + password only (SSO later); keep readings.raw_file_path for now.
- Keep Codespaces ports private until brief 8.
