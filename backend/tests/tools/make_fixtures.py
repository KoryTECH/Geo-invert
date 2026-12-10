#!/usr/bin/env python3
"""Generate the synthetic SP/GPS .xlsx fixtures used by backend/tests.

Run from a throwaway venv (openpyxl is only needed here):

    python3 -m venv /tmp/fixture-venv
    /tmp/fixture-venv/bin/pip install openpyxl
    /tmp/fixture-venv/bin/python backend/tests/tools/make_fixtures.py

The fixtures contain NO real field data; every value below is invented.
They are committed so the C++ tests run without a Python environment.
"""
from pathlib import Path

import openpyxl

FIXTURES = Path(__file__).resolve().parents[1] / "fixtures"


def write(name, builder):
    workbook = openpyxl.Workbook()
    builder(workbook)
    path = FIXTURES / name
    workbook.save(path)
    print(f"wrote {path}")


def header_variant(wb):
    """Header row at row 6 with synonym spellings; misleading sheet name."""
    ws = wb.active
    ws.title = "Not The Data Sheet"
    ws["A1"] = "FIELD NOTES 2026"
    ws["A2"] = "crew log, do not parse"
    ws["A5"] = "see table below"
    ws["A6"] = "Station No."
    ws["B6"] = "1st (mV)"
    ws["C6"] = "2nd (mV)"
    ws["D6"] = "Average"  # no unit: parser must warn and assume mV
    for row, (sn, first, second, avg) in enumerate(
        [(5, -210.0, -212.0, -211.0),
         (6, -220.0, -222.0, -221.0),
         (7, -230.0, -231.0, -230.5)], start=7):
        ws.cell(row=row, column=1, value=sn)
        ws.cell(row=row, column=2, value=first)
        ws.cell(row=row, column=3, value=second)
        ws.cell(row=row, column=4, value=avg)


def float_sn(wb):
    """S/N stored as floats; positive readings (positive-sign coverage)."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "First reading (mV)", "Second reading (mV)", "Average (mV)"])
    for sn, first, second, avg in [(0.0, 10.0, 10.2, 10.1),
                                   (1.0, 20.0, 20.4, 20.2),
                                   (2.0, 30.0, 30.6, 30.3)]:
        ws.append([sn, first, second, avg])


def full_row_merged(wb):
    """A title merged across the whole sheet (A:XFD style) above the data."""
    ws = wb.active
    ws.title = "Sheet1"
    ws["A1"] = "TITLE SPANS EVERYTHING"
    ws.merge_cells("A1:XFD1")
    ws["A2"] = "second line"
    ws.append([])  # placeholder row so append() continues below row 2
    ws.append(["S/N", "First reading (mV)", "Second reading (mV)", "Average (mV)"])
    for sn, first, second, avg in [(0, -5.0, -5.2, -5.1),
                                   (1, -6.0, -6.4, -6.2),
                                   (2, -7.0, -7.6, -7.3)]:
        ws.append([sn, first, second, avg])


def prose_initials(wb):
    """Initial readings as prose (including an 'Mv' typo) above the header."""
    ws = wb.active
    ws.title = "Sheet1"
    ws["A1"] = "Initial Readings"
    ws["A2"] = "Reading 1 = -215.4 mV"
    ws["A3"] = "Reading 2 = -218.4 Mv"  # typo preserved verbatim
    ws["A4"] = "Average Initial Reading = -216.9 mV"  # never stored as a value
    ws["A6"] = "S/N"
    ws["B6"] = "First reading (mV)"
    ws["C6"] = "Second reading (mV)"
    ws["D6"] = "Average (mV)"
    ws["A7"] = 0
    ws["B7"] = -10.0
    ws["C7"] = -12.0
    ws["D7"] = -11.0


def missing_spacing(wb):
    """No distance column: distance_m must stay unset (never assumed)."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "First reading (mV)", "Second reading (mV)", "Average (mV)"])
    for sn, first, second, avg in [(0, -1.0, -1.4, -1.2),
                                   (1, -2.0, -2.4, -2.2),
                                   (2, -3.0, -3.4, -3.2)]:
        ws.append([sn, first, second, avg])


def typed_avg_mismatch(wb):
    """One typed average that is badly wrong; recomputed value must win."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "First reading (mV)", "Second reading (mV)", "Average (mV)"])
    ws.append([0, 4.0, 6.0, 100.0])   # typed average wrong by 95 mV
    ws.append([1, 10.0, 20.0, 15.0])  # correct


def no_header(wb):
    """No S/N column anywhere: the parser must fail with a clear error."""
    ws = wb.active
    ws.title = "Sheet1"
    ws["A1"] = "hello"
    ws["B2"] = "world"
    ws["C3"] = 42


def sp_pairable(wb):
    """Base SP sheet (with distances) used as the partner for GPS fixtures."""
    ws = wb.active
    ws.title = "Readings"
    ws.append(["S/N", "First reading (mV)", "Second reading (mV)",
               "Average (mV)", "Distance (m)"])
    rows = [(0, -10.0, -10.5, -10.25, 0),
            (1, -20.0, -20.5, -20.25, 10),
            (2, -30.0, -30.5, -30.25, 20),
            (3, -40.0, -40.5, -40.25, 30),
            (4, -50.0, -50.5, -50.25, 40)]
    for row in rows:
        ws.append(list(row))


def _gps_rows(ws, rows, easting_text=False, northing_text=False,
              elevation_text=False):
    for sn, east, north, elev in rows:
        if easting_text:
            east = f"{east:07d}"
        if northing_text:
            north = f"{north:07d}"
        if elevation_text and isinstance(elev, int):
            elev = f"{elev}m" if sn % 2 == 0 else str(elev)  # mixed encodings
        ws.append([sn, east, north, elev])


def gps_complete(wb):
    """GPS S/N 0-4 exactly matching sp_pairable: confirmed join."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "Easting", "Northing", "Elevation"])
    _gps_rows(ws, [(0, 100, 200, 10), (1, 110, 205, 11), (2, 120, 210, 12),
                   (3, 130, 215, 13), (4, 140, 220, 14)])


def gps_duplicate_sn(wb):
    """S/N 2 appears twice (rows 4 and 6): keep the first, never confirm."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "Easting", "Northing", "Elevation"])
    _gps_rows(ws, [(0, 100, 200, 10), (1, 110, 205, 11), (2, 120, 210, 12),
                   (3, 130, 215, 13), (2, 999, 999, 99), (4, 140, 220, 14)])


def sp_duplicate_sn(wb):
    """SP S/N 1 appears twice (rows 3 and 4): keep the first, never confirm."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "First reading (mV)", "Second reading (mV)", "Average (mV)"])
    ws.append([0, -1.0, -1.4, -1.2])
    ws.append([1, -2.0, -2.4, -2.2])
    ws.append([1, -99.0, -99.4, -99.2])  # duplicate: must be dropped
    ws.append([2, -3.0, -3.4, -3.2])


def gps_coincident(wb):
    """All GPS points at the same spot: median step 0 -> QC skipped, not a div-by-zero."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "Easting", "Northing", "Elevation"])
    _gps_rows(ws, [(0, 100, 200, 10), (1, 100, 200, 10), (2, 100, 200, 10),
                   (3, 100, 200, 10), (4, 100, 200, 10)])


def gps_missing_station(wb):
    """GPS missing S/N 2 and carrying an extra S/N 9: confirmed=false."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "Easting", "Northing", "Elevation"])
    _gps_rows(ws, [(0, 100, 200, 10), (1, 110, 205, 11), (3, 130, 215, 13),
                   (4, 140, 220, 14), (9, 180, 240, 18)])


def gps_range_mismatch(wb):
    """GPS S/N 0-3 vs SP S/N 0-4: SP station 4 stays GPS-less."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "Easting", "Northing", "Elevation"])
    _gps_rows(ws, [(0, 100, 200, 10), (1, 110, 205, 11), (2, 120, 210, 12),
                   (3, 130, 215, 13)])


def gps_text_coords(wb):
    """Coordinates/elevations stored as text with leading zeros and 'm'."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "Easting", "Northing", "Elevation"])
    _gps_rows(ws, [(0, 692100, 729200, 42), (1, 692110, 729205, 48),
                   (2, 692120, 729210, 44), (3, 692130, 729215, 50),
                   (4, 692140, 729220, 46)],
              easting_text=True, northing_text=True, elevation_text=True)


def gps_distance_col(wb):
    """GPS Distance column (QC-only) disagreeing with SP, plus a REMARK."""
    ws = wb.active
    ws.title = "Sheet1"
    ws.append(["S/N", "Easting", "Northing", "Elevation", "Distance (m)", "REMARK"])
    for sn, east, north, elev, dist, remark in [
            (0, 100, 200, 10, 5, "road"),
            (1, 110, 205, 11, 15, "road"),
            (2, 120, 210, 12, 25, "track"),
            (3, 130, 215, 13, 35, "track"),
            (4, 140, 220, 14, 45, "stream")]:
        ws.append([sn, east, north, elev, dist, remark])


def main():
    FIXTURES.mkdir(parents=True, exist_ok=True)
    write("header_variant.xlsx", header_variant)
    write("float_sn.xlsx", float_sn)
    write("full_row_merged.xlsx", full_row_merged)
    write("prose_initials.xlsx", prose_initials)
    write("missing_spacing.xlsx", missing_spacing)
    write("typed_avg_mismatch.xlsx", typed_avg_mismatch)
    write("no_header.xlsx", no_header)
    write("sp_pairable.xlsx", sp_pairable)
    write("gps_complete.xlsx", gps_complete)
    write("gps_duplicate_sn.xlsx", gps_duplicate_sn)
    write("sp_duplicate_sn.xlsx", sp_duplicate_sn)
    write("gps_coincident.xlsx", gps_coincident)
    write("gps_missing_station.xlsx", gps_missing_station)
    write("gps_range_mismatch.xlsx", gps_range_mismatch)
    write("gps_text_coords.xlsx", gps_text_coords)
    write("gps_distance_col.xlsx", gps_distance_col)


if __name__ == "__main__":
    main()
