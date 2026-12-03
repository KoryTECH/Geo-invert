# Review Request: Stage 2 — SP data format v0.2 (real-data revision, post-fix)

**Branch:** `task/sp-data-format`
**Brief:** `vault/06 Stage 2 SP Data Format Brief.md` (v0.1) plus the v0.2
revision against `data/field-2026/` (five SP workbooks + five GPS files)

Nothing committed or pushed; the v0.2 changes are on the branch working tree.

## What changed in this round

1. **GPS join provenance.** `provenance.joined_sources[]` now accepts optional
   `join_key` (string), `matched_station_ids` (integer array),
   `unmatched_source_ids` (integer array) and `confirmed` (boolean); schema and
   spec §5.1.
2. **Join rule.** A parser must never join GPS silently when the S/N ranges of
   the two files differ (Groups 1, 4 and 5 differ); an unconfirmed join is
   stored with `confirmed: false`. The spec records the Group 2 evidence and
   the consistent Group 3 join, and adds the recommended QC check comparing
   consecutive GPS spacing with the nominal spacing (the validator warns above
   50% deviation from the median).
3. **Group 2 example.** GPS kept only for S/N 0–12, omitted for S/N 13 and
   above, `confirmed: false`, reason in `survey.notes`. **Group 3 example.**
   GPS kept, join fields recorded with `confirmed: true`; `operator` removed
   and the group name moved into `survey.notes`.
4. **`scripts/validate_examples.py`** (new; `jsonschema` + standard library
   only): validates every `docs/examples/*.json` with format checking,
   recomputes `derived.average_mv`, fails on duplicate station ids, and warns
   (not fails) on GPS steps deviating more than 50% from the median.
5. **Spec validation section** now uses this script; all `/tmp/opencode`
   references are gone. The spec states that the real-data workbooks are not
   in the repo (gitignored) and that the examples were generated from them by
   a throwaway script outside the repo.
6. **Design note** (§6.5), marked “to be confirmed by the project owner”:
   the upload form asks for nominal spacing when a file has no distance
   column; the chart x-axis uses `distance_m` when present, otherwise station
   id times the confirmed spacing; 10 m is never assumed silently.
7. **Cleanup:** station 9 changelog note removed from the synthetic example;
   `.gitignore` now anchors `/data/` to the repo root; Group 3 `operator`
   removed.
8. **`scripts/review-bundle.sh`** runs `git fetch origin` first and diffs
   against `origin/main` instead of `main`.

## Commands run and real output

### Validator (fresh venv, `jsonschema` only)

```console
$ python3 -m venv /tmp/validate-sp
$ /tmp/validate-sp/bin/pip install --quiet jsonschema
$ /tmp/validate-sp/bin/pip show jsonschema | head -2
Name: jsonschema
Version: 4.26.0
$ /tmp/validate-sp/bin/python scripts/validate_examples.py
schema OK: docs/schemas/survey.schema.json (draft 2020-12)
VALID: sp_example.json  stations=20 gps=0 averages_recomputed=20
VALID: sp_group2_real.json  stations=21 gps=13 averages_recomputed=21
VALID: sp_group3_real.json  stations=21 gps=21 averages_recomputed=21
OK: 3 example(s) valid
EXIT: 0
```

The venv deliberately does **not** contain `openpyxl`, which shows the
validator needs only `jsonschema` and the standard library.

I also exercised the failure and warning paths on throwaway copies outside the
repo. A duplicate station id fails (`FAIL dup.json: duplicate station id(s):
[13]`, exit 1), and a GPS point 1,091 m from its neighbour prints
`WARN ... GPS step 12->13 = 1091.36 m deviates 10981% from median 9.85 m`
without failing that file.

### Real-data generator (throwaway, outside the repo)

```console
$ /tmp/opencode/xlsx-venv/bin/python /tmp/opencode/build_real_examples.py
wrote /workspaces/Geo-invert/docs/examples/sp_group2_real.json (8717 bytes)
Group 2: 21 stations, GPS joined for 13 (S/N 0-12), omitted for S/N 13-20, max |recomputed avg - sheet avg| = 0.000e+00
wrote /workspaces/Geo-invert/docs/examples/sp_group3_real.json (8768 bytes)
Group 3: 21 stations, GPS joined for 21 (confirmed=True)
```

### Review bundle

```console
$ bash scripts/review-bundle.sh
From https://github.com/KoryTECH/Geo-invert
   cb667e9..ed12041  main       -> origin/main
```

The script wrote `/tmp/review.md` after fetching `origin`.

### Working-tree diff (excluding this review file)

```console
$ git diff HEAD --stat -- . ':(exclude)vault/reviews/sp-data-format.md'
 .gitignore                        |   1 +
 docs/data-format.md               | 382 ++++++++++++++++++++++-----------
 docs/examples/sp_example.json     | 263 +++++++++++------------
 docs/examples/sp_group2_real.json | 429 ++++++++++++++++++++++++++++++++++++++
 docs/examples/sp_group3_real.json | 417 ++++++++++++++++++++++++++++++++++++
 docs/schemas/survey.schema.json   | 151 +++++++++-----
 scripts/review-bundle.sh          |   5 +-
 scripts/validate_examples.py      | 144 +++++++++++++
 8 files changed, 1490 insertions(+), 302 deletions(-)
```

### Git state

```console
$ git status --short
 M .gitignore
 M docs/data-format.md
 M docs/examples/sp_example.json
 A docs/examples/sp_group2_real.json
 A docs/examples/sp_group3_real.json
 M docs/schemas/survey.schema.json
 M scripts/review-bundle.sh
 A scripts/validate_examples.py
 M vault/reviews/sp-data-format.md
```

Branch commits: `f3ef5a7` (v0.1 format + vault) and `ba6f15f` (review-bundle
script). This round adds no commits; `git add -N` was used for the three new
files so they appear in the diff. Nothing pushed.

## GPS join evidence recorded in the spec

- **Group 2:** GPS S/N 13 is missing, but 12→14 is 11.2 m (normal). S/N 16→17
  is 20.6 m and 19→20 is 21.5 m. Labels and positions disagree after S/N 12;
  the source does not show which is wrong, so the example omits GPS for S/N 13
  and above and sets `confirmed: false`. No fix is guessed.
- **Group 3:** 21 GPS points (S/N 0–20), consecutive steps average 10.0 m,
  total 200.2 m, matching the recorded 10 m spacing over 0–200 m →
  `confirmed: true`.
- **Groups 1, 4, 5:** S/N ranges differ; the spec rule forbids silent joins.

## Deviations and notes

- **The previous version of this review file was still the old v0.1 text**,
  even though the last report said it had been updated. It has been rewritten
  from scratch against the post-fix state.
- **The real field workbooks are not in the repository** (`/data/` is
  gitignored). The two real-data examples were generated from them by a
  throwaway script outside the repo; the committed JSON is the evidence.
- **Group 2's incomplete GPS is deliberate**, not a failed join: only S/N 0–12
  are joined and `confirmed: false` records that. `unmatched_source_ids`
  contains 14–24 (source ids with no matched station); S/N 13 is absent from
  the source itself, which is explained in `survey.notes`.
- **The review bundle now diffs `origin/main`.** Because this branch is based
  on an older `main` (`848c647`) and `origin/main` has since moved to
  `ed12041`, the bundle includes unrelated upstream deletions/renames. The
  task's own diff is the 8-file stat above.
- **Group 4 and Group 5 are analysed but are not example files**; the brief
  asked for Group 2 and Group 3.
- `instrument`, `date`, `operator` and `site` remain optional; `crs` is
  required but nullable. v0.1's `base_station`/`x`/`y`/`line_id` are gone.
- `vault/05 Status and Next.md` was not updated (outside this task's allowed
  file list).

## Open questions

Full list in `docs/data-format.md` §10 (12 items). The ones most relevant to
this review:

1. **Group 2 after S/N 12** — which is wrong, the labels or the GPS? Should GPS
   beyond S/N 12 be joined at all? What join key should be used for Groups 1,
   4 and 5, whose ranges differ?
2. **CRS/datum of the GPS files** (eastings/northings ≈692,000/≈729,000; one
   file says “Zone 31N”, no EPSG/datum).
3. **Nominal spacing and repeatability** — the design note (§6.5) asks the
   project owner to confirm the upload-form behaviour; 10 m must never be
   assumed silently.

## Diff

The full working-tree diff is in the review bundle (`/tmp/review.md`) and can
be reproduced with:

```console
$ git diff origin/main
```

Note that this two-dot diff includes the upstream changes described above.
The task's own changes are the 8 files in the stat.
