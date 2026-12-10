// CTest binary for the SP workbook parser. One case per fixture scenario;
// `sp_parser_tests <case>` runs a single case, `sp_parser_tests all` runs all.
#include <cmath>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "sha256.hpp"
#include "sp_parser.hpp"

namespace {

std::filesystem::path fixture(const std::string& name)
{
    static const std::filesystem::path dir = SP_FIXTURE_DIR;
    return dir / name;
}

bool warnings_contain(const std::vector<std::string>& warnings,
                      const std::string& needle)
{
    for (const auto& warning : warnings) {
        if (warning.find(needle) != std::string::npos) {
            return true;
        }
    }
    return false;
}

#define EXPECT(condition, message)                                  \
    do {                                                            \
        if (!(condition)) {                                         \
            throw std::runtime_error(std::string("expect failed: ") + \
                                     (message));                    \
        }                                                          \
    } while (false)

std::size_t station_count(const nlohmann::ordered_json& doc)
{
    return doc["data"]["stations"].size();
}

const nlohmann::ordered_json& station(const nlohmann::ordered_json& doc, long long id)
{
    for (const auto& entry : doc["data"]["stations"]) {
        if (entry["id"].get<long long>() == id) {
            return entry;
        }
    }
    throw std::runtime_error("no station with id " + std::to_string(id));
}

// --- cases -----------------------------------------------------------------

void case_header_variant()
{
    const auto result = geo_invert::parse_sp_workbook(fixture("header_variant.xlsx"));
    const auto& doc = result.document;
    EXPECT(doc["format_version"] == "0.2.1", "format_version");
    EXPECT(doc["method"] == "sp", "method");
    EXPECT(station_count(doc) == 3, "station count");
    EXPECT(station(doc, 5)["readings"][0]["raw_mv"] == -210.0, "first reading value");
    EXPECT(station(doc, 6)["derived"]["average_mv"] == -221.0, "recomputed average");
    EXPECT(warnings_contain(result.warnings, "assuming mV"),
           "missing-unit warning for 'Average'");
    // The spreadsheet averages are correct -> no mismatch warning.
    EXPECT(!warnings_contain(result.warnings, "spreadsheet average"),
           "no average-mismatch warning expected");
}

void case_float_sn()
{
    const auto result = geo_invert::parse_sp_workbook(fixture("float_sn.xlsx"));
    const auto& doc = result.document;
    EXPECT(station_count(doc) == 3, "station count");
    EXPECT(doc["data"]["stations"][0]["id"] == 0, "float S/N coerced to int 0");
    EXPECT(doc["data"]["stations"][2]["id"] == 2, "float S/N coerced to int 2");
    // positive sign preserved (never normalised)
    EXPECT(station(doc, 0)["readings"][0]["raw_mv"] == 10.0, "positive raw value");
    EXPECT(station(doc, 1)["derived"]["average_mv"] == 20.2, "recomputed average");
}

void case_full_row_merged()
{
    const auto result = geo_invert::parse_sp_workbook(fixture("full_row_merged.xlsx"));
    EXPECT(station_count(result.document) == 3, "stations parsed despite A:XFD merge");
    EXPECT(station(result.document, 2)["derived"]["average_mv"] == -7.3, "average");
    EXPECT(result.document["data"]["stations"][0]["id"] == 0, "first id");
}

void case_prose_initials()
{
    const auto result = geo_invert::parse_sp_workbook(fixture("prose_initials.xlsx"));
    const auto& initial = result.document["data"]["initial_readings"];
    EXPECT(initial["values"].size() == 2, "two parsed initial values");
    EXPECT(initial["values"][0] == -215.4, "initial value 1");
    EXPECT(initial["values"][1] == -218.4, "initial value 2 (from 'Mv' typo text)");
    const std::string label = initial["label"].get<std::string>();
    EXPECT(label.find("Reading 2 = -218.4 Mv") != std::string::npos,
           "verbatim text (with typo) kept in the label");
    EXPECT(label.find("Average Initial Reading = -216.9 mV") != std::string::npos,
           "average initial reading kept as verbatim text only");
    // initial readings are never applied to station values
    EXPECT(station(result.document, 0)["readings"][0]["raw_mv"] == -10.0,
           "station values untouched by initial readings");
}

void case_missing_spacing()
{
    const auto result = geo_invert::parse_sp_workbook(fixture("missing_spacing.xlsx"));
    for (const auto& entry : result.document["data"]["stations"]) {
        EXPECT(!entry.contains("distance_m"), "no distance_m without a distance column");
    }
    EXPECT(warnings_contain(result.warnings, "distance"),
           "warning about missing distance");
    EXPECT(!warnings_contain(result.warnings, "assuming 10 m"),
           "parser never assumes a spacing");
}

void case_nominal_spacing_qc_only()
{
    geo_invert::SpParseOptions options;
    options.nominal_spacing_m = 10.0;
    const auto result = geo_invert::parse_sp_workbook(fixture("missing_spacing.xlsx"),
                                                      std::nullopt, options);
    // nominal spacing is a QC reference only; it must never become distance_m
    for (const auto& entry : result.document["data"]["stations"]) {
        EXPECT(!entry.contains("distance_m"),
               "nominal spacing must not be stored as distance_m");
    }
}

void case_typed_avg_mismatch()
{
    const auto result =
        geo_invert::parse_sp_workbook(fixture("typed_avg_mismatch.xlsx"));
    EXPECT(station(result.document, 0)["derived"]["average_mv"] == 5.0,
           "recomputed average wins over the typed 100.0");
    EXPECT(station(result.document, 1)["derived"]["average_mv"] == 15.0,
           "correct typed average is irrelevant, still recomputed");
    EXPECT(warnings_contain(result.warnings, "station 0: spreadsheet average"),
           "mismatch warning names the station");
}

void case_no_header()
{
    bool threw = false;
    try {
        (void)geo_invert::parse_sp_workbook(fixture("no_header.xlsx"));
    } catch (const std::exception& error) {
        threw = true;
        const std::string message = error.what();
        EXPECT(message.find("S/N") != std::string::npos,
               "error names the missing header");
    }
    EXPECT(threw, "a workbook without S/N header must fail with a clear error");
}

void case_gps_complete()
{
    const auto result = geo_invert::parse_sp_workbook(
        fixture("sp_pairable.xlsx"), fixture("gps_complete.xlsx"));
    const auto& joined = result.document["provenance"]["joined_sources"][0];
    EXPECT(joined["confirmed"] == true, "complete join is confirmed");
    EXPECT(joined["join_key"] == "station_id", "join_key recorded");
    EXPECT(joined["matched_station_ids"].size() == 5, "5 matched ids");
    EXPECT(joined["unmatched_source_ids"].empty(), "no unmatched source ids");
    EXPECT(joined["unmatched_station_ids"].empty(),
           "no unmatched station ids on a complete join");
    for (long long id = 0; id <= 4; ++id) {
        EXPECT(station(result.document, id).contains("gps"), "gps present");
    }
    EXPECT(station(result.document, 0)["gps"]["easting"] == 100.0, "easting value");
    EXPECT(warnings_contain(result.warnings, "unmapped column") == false,
           "no unmapped-column warning for a clean GPS file");
}

void case_gps_missing_station()
{
    const auto result = geo_invert::parse_sp_workbook(
        fixture("sp_pairable.xlsx"), fixture("gps_missing_station.xlsx"));
    const auto& joined = result.document["provenance"]["joined_sources"][0];
    EXPECT(joined["confirmed"] == false, "incomplete join is not confirmed");
    EXPECT(joined["matched_station_ids"].size() == 4, "4 matched");
    EXPECT(joined["unmatched_source_ids"] == nlohmann::ordered_json({9}),
           "extra GPS id 9 reported");
    EXPECT(joined["unmatched_station_ids"] == nlohmann::ordered_json({2}),
           "station 2 left without GPS reported");
    EXPECT(!station(result.document, 2).contains("gps"), "station 2 has no gps");
    EXPECT(station(result.document, 0).contains("gps"), "station 0 joined");
    EXPECT(warnings_contain(result.warnings, "GPS join not confirmed"),
           "join-not-confirmed warning");
    EXPECT(warnings_contain(result.warnings, "SP ids without GPS: 2"),
           "reason names the SP id left without GPS");
    EXPECT(warnings_contain(result.warnings, "GPS ids without an SP station: 9"),
           "reason names the GPS id without a station");
}

void case_gps_range_mismatch()
{
    const auto result = geo_invert::parse_sp_workbook(
        fixture("sp_pairable.xlsx"), fixture("gps_range_mismatch.xlsx"));
    const auto& joined = result.document["provenance"]["joined_sources"][0];
    EXPECT(joined["confirmed"] == false, "range mismatch -> not confirmed");
    EXPECT(joined["matched_station_ids"].size() == 4, "4 matched");
    EXPECT(joined["unmatched_source_ids"].empty(),
           "every GPS id matched; the unmatched side is the SP station");
    EXPECT(joined["unmatched_station_ids"] == nlohmann::ordered_json({4}),
           "SP station 4 left without GPS reported");
    EXPECT(warnings_contain(result.warnings, "SP ids without GPS: 4"),
           "reason names the range-mismatch side");
    EXPECT(!station(result.document, 4).contains("gps"), "station 4 has no gps");
}

void case_gps_text_coords()
{
    const auto result = geo_invert::parse_sp_workbook(
        fixture("sp_pairable.xlsx"), fixture("gps_text_coords.xlsx"));
    EXPECT(station(result.document, 0)["gps"]["easting"] == 692100.0,
           "leading-zero text converted");
    EXPECT(station(result.document, 0)["gps"]["northing"] == 729200.0,
           "northing text converted");
    EXPECT(station(result.document, 0)["gps"]["elevation"] == 42.0,
           "elevation with 'm' suffix converted");
    EXPECT(station(result.document, 1)["gps"]["elevation"] == 48.0,
           "plain numeric text converted");
    EXPECT(warnings_contain(result.warnings, "text-encoded numeric value(s) converted"),
           "text-conversion warning emitted");
}

void case_gps_distance_col()
{
    const auto result = geo_invert::parse_sp_workbook(
        fixture("sp_pairable.xlsx"), fixture("gps_distance_col.xlsx"));
    // SP distance wins; the GPS Distance column is QC-only
    EXPECT(station(result.document, 2)["distance_m"] == 20.0, "SP distance kept");
    EXPECT(warnings_contain(result.warnings,
                            "GPS distance disagrees with SP distance for station 0"),
           "distance-disagreement warning");
    EXPECT(warnings_contain(result.warnings, "unmapped column: REMARK"),
           "REMARK reported as unmapped");
}

void case_sha256_vectors()
{
    EXPECT(geo_invert::sha256_hex("abc") ==
               "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
           "sha256('abc') FIPS vector");
    EXPECT(geo_invert::sha256_hex("") ==
               "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
           "sha256('') FIPS vector");
}

void case_gps_duplicate_sn()
{
    const auto result = geo_invert::parse_sp_workbook(
        fixture("sp_pairable.xlsx"), fixture("gps_duplicate_sn.xlsx"));
    const auto& joined = result.document["provenance"]["joined_sources"][0];
    EXPECT(warnings_contain(result.warnings,
                            "S/N 2 appears on rows 4 and 6; keeping the first "
                            "occurrence (row 4)"),
           "duplicate-GPS warning names the id and both rows");
    EXPECT(warnings_contain(result.warnings,
                            "duplicate S/N in the GPS sheet: 2 (rows 4 and 6)"),
           "unconfirmed-join reason names the GPS duplicate");
    EXPECT(joined["confirmed"] == false, "duplicate S/N forces confirmed=false");
    EXPECT(joined["matched_station_ids"].size() == 5, "5 matched ids");
    // the FIRST occurrence is kept (row 4), not the later one (row 6, 999/999)
    EXPECT(station(result.document, 2)["gps"]["easting"] == 120.0,
           "first occurrence kept");
    EXPECT(station(result.document, 2)["gps"]["northing"] == 210.0,
           "first occurrence kept (northing)");
}

void case_sp_duplicate_sn()
{
    const auto result = geo_invert::parse_sp_workbook(
        fixture("sp_duplicate_sn.xlsx"), fixture("gps_complete.xlsx"));
    const auto& joined = result.document["provenance"]["joined_sources"][0];
    EXPECT(warnings_contain(result.warnings,
                            "S/N 1 appears on rows 3 and 4; keeping the first "
                            "occurrence (row 3)"),
           "duplicate-SP warning names the id and both rows");
    EXPECT(warnings_contain(result.warnings,
                            "duplicate S/N in the SP sheet: 1 (rows 3 and 4)"),
           "unconfirmed-join reason names the SP duplicate");
    EXPECT(warnings_contain(result.warnings, "GPS ids without an SP station: 3, 4"),
           "reason also names the GPS ids without a station");
    EXPECT(joined["confirmed"] == false, "duplicate S/N forces confirmed=false");
    EXPECT(station_count(result.document) == 3, "3 stations (duplicate dropped)");
    EXPECT(station(result.document, 1)["readings"][0]["raw_mv"] == -2.0,
           "first occurrence kept");
}

void case_zero_nominal_spacing()
{
    bool threw = false;
    try {
        geo_invert::SpParseOptions options;
        options.nominal_spacing_m = 0.0;
        (void)geo_invert::parse_sp_workbook(fixture("missing_spacing.xlsx"),
                                            std::nullopt, options);
    } catch (const std::exception& error) {
        threw = true;
        EXPECT(std::string(error.what()).find(
                   "nominal_spacing_m must be a positive number") !=
                   std::string::npos,
               "error is clear about nominal_spacing_m");
    }
    EXPECT(threw, "nominal_spacing_m = 0 must be rejected");

    threw = false;
    try {
        geo_invert::SpParseOptions options;
        options.nominal_spacing_m = -5.0;
        (void)geo_invert::parse_sp_workbook(fixture("missing_spacing.xlsx"),
                                            std::nullopt, options);
    } catch (const std::exception& error) {
        threw = true;
        EXPECT(std::string(error.what()).find("got -5") != std::string::npos,
               "error reports the rejected value");
    }
    EXPECT(threw, "negative nominal_spacing_m must be rejected");
}

void case_gps_qc_zero_reference()
{
    const auto result = geo_invert::parse_sp_workbook(
        fixture("sp_pairable.xlsx"), fixture("gps_coincident.xlsx"));
    EXPECT(warnings_contain(result.warnings,
                            "GPS QC skipped: reference spacing (median) is 0"),
           "zero median step skips the QC check with one warning");
    EXPECT(!warnings_contain(result.warnings, "deviates"),
           "no division-by-zero and no deviation warnings");
    // coincident coordinates do not change the join itself
    const auto& joined = result.document["provenance"]["joined_sources"][0];
    EXPECT(joined["confirmed"] == true, "join still confirmed (ranges match)");
}

struct TestCase {
    const char* name;
    void (*run)();
};

const TestCase kCases[] = {
    {"header_variant", case_header_variant},
    {"float_sn", case_float_sn},
    {"full_row_merged", case_full_row_merged},
    {"prose_initials", case_prose_initials},
    {"missing_spacing", case_missing_spacing},
    {"nominal_spacing_qc_only", case_nominal_spacing_qc_only},
    {"typed_avg_mismatch", case_typed_avg_mismatch},
    {"no_header", case_no_header},
    {"gps_complete", case_gps_complete},
    {"gps_missing_station", case_gps_missing_station},
    {"gps_range_mismatch", case_gps_range_mismatch},
    {"gps_text_coords", case_gps_text_coords},
    {"gps_distance_col", case_gps_distance_col},
    {"gps_duplicate_sn", case_gps_duplicate_sn},
    {"sp_duplicate_sn", case_sp_duplicate_sn},
    {"zero_nominal_spacing", case_zero_nominal_spacing},
    {"gps_qc_zero_reference", case_gps_qc_zero_reference},
    {"sha256_vectors", case_sha256_vectors},
};

}  // namespace

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::cerr << "usage: sp_parser_tests <case|all>\n";
        return 2;
    }
    const std::string requested = argv[1];
    int failures = 0;
    for (const auto& test : kCases) {
        if (requested != "all" && requested != test.name) {
            continue;
        }
        try {
            test.run();
            std::cout << "PASS " << test.name << "\n";
        } catch (const std::exception& error) {
            ++failures;
            std::cout << "FAIL " << test.name << ": " << error.what() << "\n";
        }
    }
    return failures == 0 ? 0 : 1;
}
