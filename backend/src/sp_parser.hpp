// SP workbook parser: xlsx -> Geo-Invert v0.2 JSON (docs/schemas/survey.schema.json).
//
// Spec rules implemented here (docs/data-format.md v0.2):
//   - readings stored as recorded, signs never normalised;
//   - derived.average_mv always recomputed, never copied from the sheet
//     (warning when the sheet's typed/cached average differs by > 0.01 mV);
//   - initial readings stored verbatim + parsed, never applied to stations;
//   - GPS optional per station, joined by exact S/N only, with join
//     provenance (join_key, matched_station_ids, unmatched_source_ids,
//     confirmed). Differing S/N ranges are never joined silently:
//     confirmed=false. Offsets are never guessed.
//   - crs is always null; nominal spacing is never assumed.
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace geo_invert {

struct SpParseOptions {
    /// Nominal station spacing in meters. QC reference ONLY (GPS spacing
    /// check). It is never written into station distance_m.
    std::optional<double> nominal_spacing_m;
    /// Text for data.polarity_convention. When absent the field is omitted
    /// (with a warning) and the output will not schema-validate until it is
    /// provided; the parser never invents one.
    std::optional<std::string> polarity_convention;
};

struct SpParseResult {
    /// v0.2 document (nlohmann::ordered_json, keys in schema order).
    nlohmann::ordered_json document;
    /// Human-readable warnings (also printed by the CLI on stderr).
    std::vector<std::string> warnings;
};

/// Parse an SP workbook (and optionally a GPS workbook joined by exact S/N).
/// Throws std::runtime_error with a clear, actionable message on structural
/// problems (missing S/N header, unreadable file, empty GPS sheet, ...).
SpParseResult parse_sp_workbook(
    const std::filesystem::path& sp_path,
    const std::optional<std::filesystem::path>& gps_path = std::nullopt,
    const SpParseOptions& options = {});

}  // namespace geo_invert
