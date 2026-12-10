# Geo-Invert common data format — SP profile

Spec version: **0.2.1** (mirrors `format_version` in the file)
Status: draft for review
Schema: `docs/schemas/survey.schema.json` (JSON Schema, draft 2020-12)
Examples: `docs/examples/sp_example.json` (synthetic),
`docs/examples/sp_group2_real.json` and `docs/examples/sp_group3_real.json`
(real field data with GPS joined)

Version 0.2 was revised against the five real SP workbooks in
`data/field-2026/General SP DATA/` and their GPS files in
`data/field-2026/General GPS Coordinates/` (see §6.2 for what they contain).
It supersedes 0.1. This task specifies data only: no parser code, no C++, no routes.

Version 0.2.1 is additive and backwards compatible: it adds
`unmatched_station_ids` on joined sources, documents the parser's warning
conventions (§6.1, §6.6), and defines what consumers may do with coordinates
from unconfirmed joins (§5.1). Files labelled `0.2` remain valid.

## 1. Design rules

1. **SI units, stated explicitly.** Every file carries a `survey.units` block
   (`"length": "m"`, `"potential": "mV"`). Nothing is implied.
2. **Values are stored AS RECORDED.** No sign normalisation, no rounding beyond
   JSON number representation, no correction applied to the raw readings.
3. **Raw readings are immutable.** Each station keeps its list of raw readings;
   nothing overwrites them.
4. **Derived values are labelled as derived.** Anything the parser computes
   lives under `derived` and is never mixed with recorded data. In particular
   the station average is recomputed by the parser from the raw readings; the
   spreadsheet's average column is never trusted or copied.
5. **Initial readings are inert.** They are stored exactly as recorded and are
   not applied to stations or used in any calculation.
6. **GPS is separate and optional per station**, joined by the station S/N. A
   join is never silent: when the S/N ranges of the two files differ it is
   either not made or recorded with `confirmed: false` (see §5.1). The CRS may
   be unknown and is then explicitly `null`.
7. **No invented geophysics conventions.** Anything ambiguous is listed in
   [Open questions](#10-open-questions-for-the-geophysicist), not silently
   decided.

## 2. Top-level object

| Field            | Type   | Required | Meaning                                                                 |
|------------------|--------|----------|-------------------------------------------------------------------------|
| `format_version` | string | yes      | `"0.2.1"` for this spec; `"0.2"` files remain valid.                    |
| `method`         | string | yes      | `"sp"` now; `"ves"`, `"hp"`, `"ert2d"`, `"ip"`, `"ert3d"` reserved.     |
| `survey`         | object | yes      | Survey metadata (§3).                                                   |
| `instrument`     | object | no       | Instrument metadata (§4). Optional because the real sheets do not record it. |
| `provenance`     | object | yes      | Source-file provenance (§5).                                            |
| `data`           | object | yes      | Method-specific data block (§6 for SP; reserved methods see §8).        |

Unknown fields are rejected by the schema (`additionalProperties: false`) so
format drift fails loudly.

## 3. Survey metadata (`survey`)

| Field      | Type           | Required | Meaning                                                          |
|------------|----------------|----------|------------------------------------------------------------------|
| `title`    | string         | yes      | Human-readable survey title. Falls back to the source file stem when the sheet records no title (§6.6). |
| `date`     | string         | no       | Survey date, RFC 3339 `full-date`. The real sheets record no date. |
| `operator` | string         | no       | Operator / crew. Not recorded in the real sheets.                |
| `site`     | string         | no       | Site name, taken from the upload form — never guessed from sheet titles (§6.6). Only Group 3 records one ("Okitipupa, Ode Aye"). |
| `crs`      | string or null | yes      | CRS identifier (e.g. `"EPSG:32632"`), or `null` when unknown. The real GPS files do not state a CRS. |
| `units`    | object         | yes      | `{"length": "m", "potential": "mV"}`; both constants are enforced. |
| `notes`    | string         | no       | Free-text survey notes.                                          |

Optional `date`/`operator`/`site` reflect the source data honestly instead of
forcing invented values.

`site` and `polarity_convention` describe the survey, not the cell layout, so
they come from the **upload form**, not from heuristics (§6.6).

## 4. Instrument metadata (`instrument`, optional)

| Field            | Type   | Required (if block present) | Meaning                    |
|------------------|--------|-----------------------------|----------------------------|
| `name`           | string | yes                         | Instrument name/model.     |
| `electrode_type` | string | yes                         | Electrode type.            |
| `notes`          | string | no                          | Free-text notes.           |

## 5. Provenance (`provenance`)

| Field            | Type   | Required | Meaning                                            |
|------------------|--------|----------|----------------------------------------------------|
| `source_file`    | string | yes      | Name of the primary source file.                   |
| `parser_name`    | string | yes      | Name of the parser that produced the file.         |
| `parser_version` | string | yes      | Version of that parser.                            |
| `source_sha256`  | string | yes      | SHA-256 of the source file, 64 lowercase hex chars. |
| `parsed_at`      | string | no       | Parse timestamp, RFC 3339 date-time.               |
| `joined_sources` | array  | no       | Additional files merged in, e.g. GPS coordinates: each `{role, file, sha256, join_key?, matched_station_ids?, unmatched_source_ids?, unmatched_station_ids?, confirmed?}` (§5.1). |

### 5.1 Joined sources and join confirmation

`provenance.joined_sources[]` records every extra file merged into a record
(currently the GPS workbook). Each entry has:

| Field                  | Type      | Required | Meaning                                                        |
|------------------------|-----------|----------|----------------------------------------------------------------|
| `role`                 | string    | yes      | What the file contributes, e.g. `"gps"`.                       |
| `file`                 | string    | yes      | Source file name.                                              |
| `sha256`               | string    | yes      | SHA-256 of that file.                                          |
| `join_key`             | string    | no       | Field used to match records, e.g. `"station_id"` (sheet S/N).  |
| `matched_station_ids`  | integer[] | no       | Station ids from the primary file that were matched.           |
| `unmatched_source_ids` | integer[] | no       | Ids present in the joined file with no matching station.       |
| `unmatched_station_ids` | integer[] | no       | Station ids from the primary file that were left without GPS by this join. |
| `confirmed`            | boolean   | no       | `true` only when the join was explicitly confirmed.            |

Rules:

1. **Exact S/N matching is attempted first.** The parser joins exactly
   matching S/N values and records `join_key`, `matched_station_ids`,
   `unmatched_source_ids` and `unmatched_station_ids`.
2. **Never join GPS silently when the S/N ranges of the two files differ.**
   Groups 1, 4 and 5 differ (see §6.2). Any range mismatch sets
   `confirmed: false`.
3. **Do not guess a fix for a mismatch.** Record the evidence (as in §6.2) and
   leave the data unresolved. Offsets suggested by the evidence (e.g. Group 5,
   §6.2) are never applied by the parser.
4. **GPS coordinates on an unconfirmed join are CANDIDATES only.** Consumers —
   charts, maps, QC and reports — must not use `gps` values from a join with
   `confirmed: false` until the user has confirmed the join. `confirmed: true`
   is a claim that the ranges and spacing were checked and agree.

## 6. SP data block (`data`, when `method` is `"sp"`)

| Field                 | Type   | Required | Meaning                                                                 |
|-----------------------|--------|----------|-------------------------------------------------------------------------|
| `polarity_convention` | string | yes      | Explicit statement of the sign convention. Supplied via the upload form; required for a schema-valid file (§6.6). The real files conflict (Group 2 positive, the others negative). |
| `initial_readings`    | object | no       | `{label, values}` exactly as recorded; never applied (see §6.3).        |
| `notes`               | string | no       | Free-text data notes (e.g. a verbatim sheet note).                      |
| `stations`            | array  | yes      | Station records, at least one.                                          |

Each station record:

| Field        | Type    | Required | Meaning                                                                     |
|--------------|---------|----------|-----------------------------------------------------------------------------|
| `id`         | integer | yes      | Station S/N exactly as in the sheet (starts at 0 or 1 depending on the file). |
| `distance_m` | number  | no       | Distance along the line in meters. Three of five real files lack it.        |
| `gps`        | object  | no       | `{easting, northing, elevation}` in meters, joined by S/N.                  |
| `readings`   | array   | yes      | Raw readings as recorded, typically two; each `raw_mv` (number) required, `time`, `quality`, `note` optional. |
| `derived`    | object  | yes      | `average_mv` (required, derived), optional `corrected_mv` + `correction`.   |
| `note`       | string  | no       | Free-text station note.                                                     |

### 6.1 Raw readings and the derived average

- `readings` holds the raw values in the order recorded. No merging, no sign
  flipping, no filtering.
- `derived.average_mv` is the **arithmetic mean of `readings[].raw_mv`**,
  recomputed by the parser. It is labelled derived by living under `derived`
  and must never be copied from the spreadsheet average column.
- `derived.corrected_mv` exists only together with `derived.correction` (the
  schema enforces the pairing). Corrections never replace raw readings or the
  derived average.
- `time` on a reading is optional; the real workbooks record no timestamps.
- `quality` on a reading is optional (`ok`, `suspect`, `rejected`); the real
  workbooks record no quality flags.
- **Typed-average warning threshold:** if the spreadsheet's average differs
  from the recomputed `derived.average_mv` by more than **0.01 mV**, the parser
  emits a warning naming the station (hand-typed averages can drift; cached
  `=AVERAGE()` values can carry float artifacts). The recomputed value always
  wins; the spreadsheet value is never copied.
- **Text-encoded numbers:** numeric cells stored as text (Group 4's GPS uses
  `'0692733'`, `'42m'`, `'48'`) are converted — spurious leading zeros and one
  trailing `m` are stripped — and each affected column emits one warning
  summarising the conversions (e.g. `column 'Easting (Zone 31N)': 18
  text-encoded numeric value(s) converted`). Canonical numbers (`0.5`) are
  never warned about.

### 6.2 What the real SP files contain (basis for v0.2)

| File | S/N range | Readings/station | Distance | Initial readings | Sign | GPS join |
|---|---|---|---|---|---|---|
| Group 1 `SELF POTENTIAL_GROUP 1.xlsx` | 1–20 | 2 | absent | 3 values: −215.4, −218.4, −267.4 ("Mv" typo) | all negative | GPS S/N 0–20; extra S/N 0, ranges differ |
| Group 2 `Group 2 Self Potential.xlsx` | 0–20 | 2 | absent | 2 values: 259.7, 254.6 (sheet avg 257.15) | all positive | GPS S/N 0–24; S/N 13 missing, 21–24 unmatched, mismatch after S/N 12 |
| Group 3 `Group 3 SP.xlsx` | 0–20 | 1 | 0–200 m (10 m) | none | all negative | GPS S/N 0–20, complete; consistent join |
| Group 4 `Group 4 SP.xlsx` | 0–17 | 2 | absent | 1 value: 259.7 | station values negative | GPS S/N 1–18; ranges differ, station 0 unjoined |
| Group 5 `Group 5 SP.xlsx` | 1–21 (S/N 22 empty) | 1 | 0–200 m (10 m) | none | all negative | GPS S/N 0–20; ranges differ, S/N offset by one |

Other observations that shaped the schema:

- **Sign conflict:** Group 2 values are positive; Groups 1, 3, 4 and 5 are
  negative. Group 4 even has a positive initial reading (259.7) while all its
  station values are negative.
- **Station 0:** reads +273.8 mV (Group 2), −260 mV (Group 3) and −259.7 mV
  (Group 4) — roughly ±260 mV in all three. Listed as an open question.
- **No timestamps, instrument metadata, date or operator** anywhere; only
  Group 3 records a site and a note about the reference electrode.
- **Spreadsheet averages** match the arithmetic mean of the two readings
  (Group 4 S/N 5 shows a float artifact `-255.64999999999998`). Parsers still
  recompute; the example generator checked this.
- **S/N is not a reliable join key across all files:** Group 4 GPS starts at 1
  while SP starts at 0; Group 5 GPS starts at 0 while SP starts at 1; Group 1
  GPS has an extra S/N 0. Group 2's GPS has an extra range, a missing S/N, and
  after S/N 12 its labels and positions disagree. v0.2 therefore never joins
  GPS silently across differing ranges (§5.1); the parser attaches all exact
  S/N matches with `confirmed: false`, and the hand-curated Group 2 example
  additionally limits GPS to the unambiguous prefix 0–12 (see below).

**Group 2 GPS mismatch (recorded, not fixed).** GPS S/N 13 is missing from the
GPS file, but the step from S/N 12 to 14 is 11.2 m — a normal spacing. Later
steps are not normal: S/N 16→17 is ≈20.6 m and S/N 19→20 is ≈21.5 m. The
station labels and the GPS positions disagree after S/N 12, and the field data
do not show which is wrong. Two behaviours follow (§5.1):

- **The parser** attaches every exact S/N match — S/N 0–12 *and* 14–20 — lists
  `unmatched_source_ids: [21–24]` and `unmatched_station_ids: [13]`, and sets
  `confirmed: false`. Those coordinates are candidates only (§5.1).
- **The hand-curated example** `docs/examples/sp_group2_real.json` keeps GPS
  only for S/N 0–12 and explains why in `survey.notes`: the normal 12→14 step
  suggests the GPS point labelled 14 is in fact station 13 — a plausible but
  unconfirmed hypothesis, so the curated example limits GPS to the unambiguous
  prefix and records both unmatched lists.

**Group 3 GPS join is consistent.** GPS S/N 0–20 matches the SP S/N 0–20
exactly; consecutive steps average 10.0 m (range ≈8.1–12.4 m) and the line
totals 200.2 m, matching the recorded 10 m spacing from 0 to 200 m. That join
is recorded as `confirmed: true`.

**Group 5's GPS distance column suggests a +1 offset (evidence, not applied).**
The GPS file carries its own `Distance (m)` column, and GPS STN n sits at SP
S/N n+1's distance (GPS STN 0 is at 0 m, where the SP sheet's S/N 1 is at 0 m;
the parser reports 20 such disagreements and keeps the SP distances). Together
with the shifted S/N ranges this is consistent evidence for a +1 join — but it
is input for the join-confirmation step only. The parser does not apply it: it
reports the exact S/N matches with `confirmed: false`.

### 6.3 Initial readings

`data.initial_readings` is `{ "label": string, "values": [number, ...] }`.
The values are stored exactly as recorded (Group 1 has three, Group 2 two,
Group 4 one) and are never applied to stations. Their physical meaning is an
open question (§10.1).

### 6.4 GPS

`gps` is optional per station and contains `easting`, `northing`, `elevation`
(meters). It is joined by station `id` (the sheet S/N), and the join is
described in `provenance.joined_sources` (§5.1): `join_key`,
`matched_station_ids`, `unmatched_source_ids`, `unmatched_station_ids` and
`confirmed`.

- **Exact S/N matching is attempted; differing S/N ranges are never joined
  silently.** Groups 1, 4 and 5 have different ranges in the SP and GPS files
  (§6.2); a parser joins only exact matches, sets `confirmed: false`, and
  lists `unmatched_source_ids` and `unmatched_station_ids`.
- **Unconfirmed joins use `confirmed: false`, and their coordinates are
  candidates only.** Only a join whose ranges and spacing were checked and
  found consistent may set `confirmed: true`. Charts, maps, QC and reports
  must not use `gps` values from a join with `confirmed: false` until the
  user confirms the join.
- **Recommended QC check:** compute the distance between consecutive GPS
  points and compare it with the nominal station spacing (or, when no nominal
  spacing is known, with the median GPS step). Flag steps that deviate by more
  than 50% as outliers for review. This check is what exposed the Group 2
  mismatch (12→14 = 11.2 m but 16→17 ≈20.6 m and 19→20 ≈21.5 m);
  `scripts/validate_examples.py` prints it as a warning, not a failure.
- `survey.crs` is `null` when the source does not state one — which is the
  case for all five GPS files used here (one file mentions "Zone 31N", but no
  datum or EPSG code).

### 6.5 Nominal spacing and the profile chart — to be confirmed by the project owner

Design note, **to be confirmed by the project owner**:

- When an uploaded SP file has no distance column, the upload form must ask
  for the **nominal station spacing**. It is not inferred from the data.
- The profile chart's x-axis uses `distance_m` when the file provides it;
  otherwise it uses the station id times the confirmed nominal spacing.
- The system must never assume 10 m silently. If the spacing is unknown or
  unconfirmed, the chart either uses station id as the x-axis or asks the user
  first.

### 6.6 Parser conventions (v0.2.1)

These describe what the C++ parser (`sp_parse`) does and warns about; the
upload form supplies what a parser cannot know:

- `survey.title` falls back to the **source file stem** when the sheet records
  no title.
- `survey.site` and `data.polarity_convention` come from the **upload form**,
  never from heuristics over sheet titles or cell contents.
- An output produced without `polarity_convention` omits the field, emits a
  warning, and is **intentionally schema-invalid**; the upload route must
  require it before a record is accepted.
- Typed averages differing from the recomputed value by more than 0.01 mV
  produce a station-level warning (§6.1); the recomputed value always wins.
- Text-encoded numeric cells (leading zeros, trailing `m`) are converted with
  a per-column warning (§6.1).
- `confirmed: false` joins produce candidate coordinates only (§5.1).

## 7. Validation

`scripts/validate_examples.py` validates every `docs/examples/*.json` against
the schema (draft 2020-12) with the format checker enabled. It also recomputes
every `derived.average_mv` from `readings[].raw_mv`, fails on duplicate station
ids, and prints warnings (not failures) for GPS steps that deviate by more than
50% from the median step.

`jsonschema` is the only non-stdlib dependency. Run it in a temporary venv
outside the repo (do **not** add it to `inversion-service/requirements.txt`):

```console
$ python3 -m venv /tmp/validate-sp
$ /tmp/validate-sp/bin/pip install jsonschema
$ /tmp/validate-sp/bin/python scripts/validate_examples.py
```

The two real-data examples were generated from the workbooks in
`data/field-2026/`, which are **not in this repository** (the directory is
gitignored). The examples are committed; the one-off generator was a throwaway
script outside the repo. Every average in them was recomputed from the raw
readings, not copied from the spreadsheet average column.

## 8. Extension plan (TODO)

Reserved `method` values `"ves"`, `"hp"`, `"ert2d"`, `"ip"`, `"ert3d"` are
accepted by the schema but their `data` layout is deliberately **not**
specified yet. TODO for a later spec version:

- **VES / HP:** array type (Schlumberger/Wenner/etc. — not chosen here),
  electrode positions (A, M, N, B or half-spacing), injected current (mA or A —
  to be decided), measured voltage (mV or V — to be decided), geometric factor,
  apparent resistivity (Ω·m) and whether it is stored raw, corrected, or both.
- **2D ERT (`ert2d`) / IP:** the above plus per-quadrupole current/potential
  electrode pairs, sequence number, and how IP chargeability values relate to
  the resistance readings.
- **3D ERT (`ert3d`):** electrode grid definition and per-quadrupole mapping
  into the grid.

For reserved methods the schema only requires `data` to be an object.

## 9. Summary of design choices

- A station's recorded data is a **list of raw readings** (typically two),
  stored as recorded; the **average is derived** under `derived.average_mv`
  and recomputed by the parser, never copied from the spreadsheet.
- Station identity is the sheet **S/N (integer)**; distance and GPS are both
  optional because the real files differ.
- GPS is a **separate optional block joined by S/N**, with `survey.crs`
  nullable because no CRS is stated. Every join records its key, matched and
  unmatched ids on both sides, and whether it is confirmed; differing ranges
  are never joined silently, and coordinates from unconfirmed joins are
  candidates only (§5.1, §6.4).
- **Initial readings** are stored verbatim with a label and never applied.
- `polarity_convention` is required with no default, and the real sign conflict
  is documented rather than normalised away.
- Reading `time`, `quality` and `note` are optional; the real sheets have none.
- Provenance records the primary source and any **joined sources** (GPS) with
  their SHA-256 hashes and join metadata.
- `instrument`, `date`, `operator` and `site` are optional because the real
  workbooks mostly do not record them.
- Nominal spacing is **asked for, never assumed**, and the chart x-axis
  prefers `distance_m` (§6.5; to be confirmed by the project owner).

## 10. Open questions for the geophysicist

1. **What do the initial readings mean?** Group 1 has three values, Group 2 two
   (plus a sheet average 257.15), Group 4 one (259.7, positive). They are stored
   but not applied — what are they for, and should they affect anything?
2. **Sign convention and reference electrode.** Group 2 is positive; Groups 1,
   3, 4 and 5 are negative. Group 4's initial reading is positive while its
   station values are negative. Group 3 only says "negative relative to the
   reference electrode". What is the convention, and what/where is the
   reference electrode in each survey?
3. **Why does station 0 read about ±260 mV in Groups 2, 3 and 4?** (+273.8,
   −260, −259.7.) Is it a real anomaly, an offset at the start of the line, an
   instrument zero/reference artefact, or something else?
4. **CRS and datum of the GPS files.** The eastings/northings look projected
   (≈692,000 / ≈729,000); one file says "Zone 31N". Which CRS/EPSG and datum?
   Until confirmed, `survey.crs` is `null`.
5. **Spacing and acceptable repeatability between the first and second
   reading.** Groups 3 and 5 record 10 m spacing; Groups 1, 2 and 4 record no
   distance (GPS exists for 1 and 2). First-vs-second differences reach
   ≈28–29 mV (Group 1 S/N 15, Group 2 S/N 12). What repeatability is
   acceptable, and what should happen to stations that exceed it?
6. **Coordinate order.** GPS files label easting and northing explicitly.
   Confirm that `easting` is X and `northing` is Y in the chosen CRS.
7. **Drift / loop-closure corrections.** None are recorded in the field
   sheets. If corrections are added later, which method should be used
   (linear between loop closures, per-line rate, none in the parser)?
8. **Repeat aggregation.** The parser computes the arithmetic mean of all
   readings. Is the mean the accepted station value? Should rejected readings
   be excluded from the mean, or is filtering a separate QC step?
9. **Quality flags.** The real sheets record none. Who assigns `ok` /
   `suspect` / `rejected` — the parser, the QC stage, or the geophysicist?
10. **Timestamps.** No reading times exist in the source. If added later,
    should they be UTC or local field time?
11. **Source hash algorithm.** SHA-256 is used; is that acceptable to existing
    field workflows?
12. **Group 2 after S/N 12 — which is wrong, the labels or the GPS?** GPS S/N
    13 is missing, yet 12→14 is a normal 11.2 m; 16→17 (≈20.6 m) and 19→20
    (≈21.5 m) are not. The labels and positions disagree after S/N 12. Should
    GPS beyond S/N 12 be joined at all, and how should the mismatch be
    resolved? Related: what join key should be used for Groups 1, 4 and 5,
    whose S/N ranges differ?
