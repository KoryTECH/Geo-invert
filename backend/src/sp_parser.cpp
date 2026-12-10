#include "sp_parser.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#include <xlnt/xlnt.hpp>

#include "sha256.hpp"

namespace geo_invert {
namespace {

// ---------------------------------------------------------------------------
// small string helpers
// ---------------------------------------------------------------------------

std::string to_lower(const std::string& in)
{
    std::string out = in;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return out;
}

std::string trim(const std::string& in)
{
    const auto begin = in.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        return "";
    }
    const auto end = in.find_last_not_of(" \t\r\n");
    return in.substr(begin, end - begin + 1);
}

/// Header normalisation: lowercase, drop parenthesised units ("(mV)", "(V1)"),
/// drop everything that is not alphanumeric or '/'. Collapses newlines, dots
/// and spaces: "Station\nNo." -> "stationno", "Avg. reading (mV)" -> "avgreading".
std::string normalize_header(const std::string& raw)
{
    std::string lowered = to_lower(raw);
    lowered = std::regex_replace(lowered, std::regex("\\([^)]*\\)"), " ");
    std::string out;
    for (const char c : lowered) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (std::isalnum(uc) || c == '/') {
            out += c;
        }
    }
    return out;
}

// Column roles and the normalised synonyms they are recognised by.
const std::vector<std::pair<std::string, std::vector<std::string>>>& synonym_table()
{
    static const std::vector<std::pair<std::string, std::vector<std::string>>> table = {
        {"sn", {"s/n", "sn", "stationno", "stationnumber", "stnno", "serialno"}},
        {"first", {"firstreading", "1streading", "1st", "first"}},
        {"second", {"secondreading", "2ndreading", "2nd", "second"}},
        {"reading", {"sp", "selfpotential", "spv1", "reading"}},
        {"average", {"average", "avg", "avgreading", "averagereading"}},
        {"distance", {"distance"}},
        {"easting", {"easting", "eastings"}},
        {"northing", {"northing", "northings"}},
        {"elevation", {"elevation"}},
        {"remark", {"remark"}},
    };
    return table;
}

/// Exact match first, then prefix match with synonyms of >= 4 characters
/// ("northing" matches "northingutm"). Short tokens ("1st", "2nd", "sp",
/// "s/n") are exact-only to avoid false positives.
std::optional<std::string> match_role(const std::string& normalized)
{
    if (normalized.empty()) {
        return std::nullopt;
    }
    for (const auto& [role, synonyms] : synonym_table()) {
        for (const auto& synonym : synonyms) {
            if (normalized == synonym) {
                return role;
            }
        }
    }
    std::size_t best_length = 0;
    std::optional<std::string> best_role;
    for (const auto& [role, synonyms] : synonym_table()) {
        for (const auto& synonym : synonyms) {
            if (synonym.size() >= 4 && normalized.rfind(synonym, 0) == 0 &&
                synonym.size() > best_length) {
                best_length = synonym.size();
                best_role = role;
            }
        }
    }
    return best_role;
}

std::string format_number(const double value)
{
    std::ostringstream stream;
    stream << std::setprecision(12) << value;
    return stream.str();
}

/// Compact id-list rendering for messages: 0, 1, 5-7, 9.
std::string format_ids(const std::vector<long long>& ids)
{
    if (ids.empty()) {
        return "(none)";
    }
    std::ostringstream stream;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i > 0) {
            stream << ", ";
        }
        const long long id = ids[i];
        std::size_t run_end = i;
        while (run_end + 1 < ids.size() && ids[run_end + 1] == ids[run_end] + 1) {
            ++run_end;
        }
        if (run_end > i + 1) {
            stream << id << "-" << ids[run_end];
            i = run_end;
        } else if (run_end == i + 1) {
            stream << id << ", " << ids[run_end];
            ++i;
        } else {
            stream << id;
        }
    }
    return stream.str();
}

std::string utc_now_rfc3339()
{
    const std::time_t now = std::chrono::system_clock::to_time_t(
        std::chrono::system_clock::now());
    std::tm utc{};
    gmtime_r(&now, &utc);
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc);
    return buffer;
}

std::string read_file(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("cannot open file for hashing: " + path.string());
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

// ---------------------------------------------------------------------------
// cell access
// ---------------------------------------------------------------------------

struct CellValue {
    bool present = false;   // cell exists and holds a value
    bool is_number = false;
    double number = 0.0;
    std::string text;
};

CellValue read_cell(xlnt::worksheet& sheet, std::uint32_t column, std::uint32_t row)
{
    CellValue value;
    const xlnt::cell_reference reference(
        static_cast<xlnt::column_t>(column), static_cast<xlnt::row_t>(row));
    if (!sheet.has_cell(reference)) {
        return value;
    }
    xlnt::cell cell = sheet.cell(reference);
    switch (cell.data_type()) {
        case xlnt::cell_type::number:
            value.present = true;
            value.is_number = true;
            value.number = cell.value<double>();
            break;
        case xlnt::cell_type::inline_string:
        case xlnt::cell_type::shared_string:
        case xlnt::cell_type::formula_string:
            value.present = true;
            value.text = cell.value<std::string>();
            break;
        default:
            break;  // empty / boolean / date / error: treated as absent
    }
    return value;
}

/// Tolerant numeric conversion for cells stored as text. Accepts plain
/// numbers, and (with `transformed` = true) text with leading zeros and/or a
/// trailing 'm' unit: '0692733' -> 692733, '42m' -> 42, '48' -> 48.
bool parse_loose_number(const std::string& raw, double& out, bool& transformed)
{
    static const std::regex plain(R"(^[-+]?[0-9]+(\.[0-9]+)?([eE][+-]?[0-9]+)?$)");
    std::string candidate = trim(raw);
    transformed = false;
    if (candidate.empty()) {
        return false;
    }
    // Spurious leading zeros ('0692733', '0000100') take the transform path so
    // the conversion is reported; '0.5' and '0' are canonical.
    std::string digits = candidate;
    if (!digits.empty() && (digits[0] == '-' || digits[0] == '+')) {
        digits.erase(0, 1);
    }
    const bool spurious_leading_zero =
        digits.size() > 1 && digits[0] == '0' &&
        std::isdigit(static_cast<unsigned char>(digits[1]));
    if (std::regex_match(candidate, plain) && !spurious_leading_zero) {
        out = std::stod(candidate);
        return true;
    }
    std::string work = candidate;
    // strip a trailing 'm'/'M' unit (only when attached to a digit)
    if (work.size() >= 2 && (work.back() == 'm' || work.back() == 'M') &&
        std::isdigit(static_cast<unsigned char>(work[work.size() - 2]))) {
        work.pop_back();
        transformed = true;
    }
    // strip leading zeros (never for "0.x" forms)
    const std::size_t digits_begin = (work[0] == '-' || work[0] == '+') ? 1 : 0;
    std::size_t first_significant = digits_begin;
    while (first_significant + 1 < work.size() &&
           work[first_significant] == '0' &&
           std::isdigit(static_cast<unsigned char>(work[first_significant + 1])) &&
           work[first_significant + 1] != '.') {
        ++first_significant;
        transformed = true;
    }
    if (first_significant > digits_begin) {
        work.erase(digits_begin, first_significant - digits_begin);
    }
    if (std::regex_match(work, plain)) {
        out = std::stod(work);
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// sheet + header discovery
// ---------------------------------------------------------------------------

constexpr std::uint32_t kMaxScanRows = 200;      // header search window
constexpr std::uint32_t kMaxScanColumns = 256;   // guards full-row merges (A:XFD)

struct SheetMapping {
    std::string sheet_title;
    std::uint32_t header_row = 0;
    std::map<std::string, std::uint32_t> role_column;  // role -> 1-based column
    std::map<std::string, std::string> role_raw_header;
    std::vector<std::pair<std::string, std::string>> unmapped;  // (raw, norm)
};

/// Finds, for each sheet, the first row that contains a recognised S/N header
/// and maps the columns of that row. The sheet with the most recognised roles
/// wins; sheet *names* are never consulted.
SheetMapping find_header(xlnt::workbook& workbook, const std::string& file_label,
                         std::vector<std::string>& warnings)
{
    std::optional<SheetMapping> best;
    std::size_t best_roles = 0;

    for (const auto& title : workbook.sheet_titles()) {
        xlnt::worksheet sheet = workbook.sheet_by_title(title);
        const std::uint32_t max_row =
            std::min<std::uint32_t>(sheet.highest_row(), kMaxScanRows);
        const std::uint32_t max_col =
            std::min<std::uint32_t>(sheet.highest_column().index, kMaxScanColumns);

        for (std::uint32_t row = 1; row <= max_row; ++row) {
            std::map<std::string, std::uint32_t> role_column;
            std::map<std::string, std::string> role_raw;
            std::vector<std::pair<std::string, std::string>> unmapped;
            bool has_sn = false;

            for (std::uint32_t column = 1; column <= max_col; ++column) {
                const CellValue value = read_cell(sheet, column, row);
                if (!value.present || value.is_number || trim(value.text).empty()) {
                    continue;
                }
                const std::string normalized = normalize_header(value.text);
                const std::optional<std::string> role = match_role(normalized);
                if (!role) {
                    unmapped.emplace_back(trim(value.text), normalized);
                    continue;
                }
                if (role_column.count(*role) > 0) {
                    continue;  // first occurrence of a role wins
                }
                role_column[*role] = column;
                role_raw[*role] = trim(value.text);
                if (*role == "sn") {
                    has_sn = true;
                }
            }
            if (!has_sn) {
                continue;
            }
            if (role_column.size() > best_roles) {
                best_roles = role_column.size();
                best = SheetMapping{title, row, role_column, role_raw, unmapped};
            }
            break;  // only the first S/N row per sheet is a candidate
        }
    }

    if (!best) {
        std::ostringstream tried;
        for (const auto& synonym :
             synonym_table().front().second) {  // the "sn" synonym list
            tried << "'" << synonym << "' ";
        }
        throw std::runtime_error(
            "no header row found in " + file_label +
            ": no column recognised as S/N (looked for: " + tried.str() + ")");
    }
    best->unmapped.erase(
        std::remove_if(best->unmapped.begin(), best->unmapped.end(),
                       [](const auto& entry) { return entry.second.empty(); }),
        best->unmapped.end());
    return *best;
}

// ---------------------------------------------------------------------------
// initial readings (prose + label/value pairs above the header row)
// ---------------------------------------------------------------------------

struct InitialReadings {
    std::vector<std::string> verbatim;
    std::vector<double> values;
    bool found = false;
};

InitialReadings extract_initial_readings(xlnt::worksheet& sheet,
                                         std::uint32_t header_row,
                                         std::vector<std::string>& warnings)
{
    static const std::regex mentions_reading(
        R"(initial\s+reading|reading\s*[0-9]*\s*=)", std::regex::icase);
    static const std::regex after_equals(R"(=\s*([-+]?[0-9]+(?:\.[0-9]+)?))");
    static const std::regex any_number(R"([-+]?[0-9]+(?:\.[0-9]+)?)");

    InitialReadings result;
    const std::uint32_t max_col =
        std::min<std::uint32_t>(sheet.highest_column().index, kMaxScanColumns);

    for (std::uint32_t row = 1; row < header_row; ++row) {
        for (std::uint32_t column = 1; column <= max_col; ++column) {
            const CellValue value = read_cell(sheet, column, row);
            if (!value.present || value.is_number) {
                continue;
            }
            const std::string text = trim(value.text);
            if (text.empty() || !std::regex_search(text, mentions_reading)) {
                continue;
            }
            // bare section labels ("Initial Readings") are not readings
            static const std::regex section_label(
                R"(^\s*initial\s+readings?\s*[:.]?\s*$)", std::regex::icase);
            if (std::regex_match(text, section_label)) {
                continue;
            }
            result.found = true;
            const bool is_average = to_lower(text).find("average") != std::string::npos;

            std::optional<double> parsed;
            std::smatch match;
            if (std::regex_search(text, match, after_equals)) {
                parsed = std::stod(match[1]);
            } else {
                // label without an inline number: look right for the value cell
                for (std::uint32_t probe = column + 1;
                     probe <= std::min<std::uint32_t>(column + 3, max_col); ++probe) {
                    const CellValue neighbour = read_cell(sheet, probe, row);
                    if (neighbour.present && neighbour.is_number) {
                        parsed = neighbour.number;
                        break;
                    }
                }
            }

            if (parsed && !is_average) {
                result.values.push_back(*parsed);
            } else if (!parsed) {
                warnings.push_back("initial reading text could not be parsed: '" +
                                   text + "'");
            }
            result.verbatim.push_back(text);
        }
    }
    return result;
}

// ---------------------------------------------------------------------------
// trailing note rows (below the last data row, text-only)
// ---------------------------------------------------------------------------

std::optional<std::string> extract_trailing_notes(xlnt::worksheet& sheet,
                                                  std::uint32_t last_used_row)
{
    const std::uint32_t max_row = std::min<std::uint32_t>(
        sheet.highest_row(), last_used_row + 100);
    const std::uint32_t max_col =
        std::min<std::uint32_t>(sheet.highest_column().index, kMaxScanColumns);
    std::vector<std::string> lines;
    for (std::uint32_t row = last_used_row + 1; row <= max_row; ++row) {
        std::vector<std::string> texts;
        bool non_text_value = false;
        for (std::uint32_t column = 1; column <= max_col; ++column) {
            const CellValue value = read_cell(sheet, column, row);
            if (!value.present) {
                continue;
            }
            if (value.is_number) {
                non_text_value = true;  // looks like data, not a note
                break;
            }
            if (!trim(value.text).empty()) {
                texts.push_back(trim(value.text));
            }
        }
        if (non_text_value || texts.empty()) {
            continue;
        }
        for (const auto& text : texts) {
            if (to_lower(text) == "notes") {
                continue;  // bare label row
            }
            lines.push_back(text);
        }
    }
    if (lines.empty()) {
        return std::nullopt;
    }
    std::ostringstream joined;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i > 0) {
            joined << "\n";
        }
        joined << lines[i];
    }
    return joined.str();
}

// ---------------------------------------------------------------------------
// workbook-level extraction shared by the SP and GPS pass
// ---------------------------------------------------------------------------

struct TableRow {
    long long id = 0;
    std::uint32_t row = 0;  // 1-based sheet row this record was read from
    std::map<std::string, CellValue> by_role;  // role -> raw cell value
};

/// "4 and 6" / "4, 6 and 9" — for duplicate-S/N warnings.
std::string format_row_list(const std::vector<std::uint32_t>& rows)
{
    std::ostringstream stream;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (i > 0) {
            stream << (i + 1 == rows.size() ? " and " : ", ");
        }
        stream << rows[i];
    }
    return stream.str();
}

std::vector<TableRow> extract_rows(xlnt::worksheet& sheet, const SheetMapping& mapping,
                                   const std::set<std::string>& wanted_roles,
                                   const std::string& file_label,
                                   std::uint32_t& last_used_row,
                                   std::vector<std::string>& warnings,
                                   std::map<long long, std::vector<std::uint32_t>>*
                                       duplicate_rows = nullptr)
{
    std::vector<TableRow> rows;
    std::map<long long, std::vector<std::uint32_t>> sn_rows;
    const std::uint32_t max_row =
        std::min<std::uint32_t>(sheet.highest_row(), mapping.header_row + 100000);
    std::map<std::string, std::pair<std::size_t, std::string>> conversions;  // col raw -> (count, example)

    for (std::uint32_t row = mapping.header_row + 1; row <= max_row; ++row) {
        TableRow table_row;
        bool any_value = false;
        for (const auto& [role, column] : mapping.role_column) {
            if (wanted_roles.count(role) == 0) {
                continue;
            }
            CellValue value = read_cell(sheet, column, row);
            if (!value.present) {
                continue;
            }
            any_value = true;
            if (!value.is_number) {
                double converted = 0.0;
                bool transformed = false;
                if (parse_loose_number(value.text, converted, transformed)) {
                    value.is_number = true;
                    value.number = converted;
                    if (transformed) {
                        auto& record =
                            conversions[mapping.role_raw_header.at(role)];
                        ++record.first;
                        record.second = value.text;
                    }
                }
                // non-numeric text that cannot be converted is reported below
            }
            table_row.by_role[role] = value;
        }

        const CellValue sn = table_row.by_role.count("sn") > 0
                                 ? table_row.by_role["sn"]
                                 : CellValue{};
        if (!sn.present) {
            if (any_value) {
                warnings.push_back("row " + std::to_string(row) +
                                   " in " + file_label +
                                   " has values but no S/N; row skipped");
            }
            continue;  // empty trailing row: silently ignored
        }

        double sn_value = 0.0;
        bool sn_ok = false;
        if (sn.is_number) {
            sn_value = sn.number;
            sn_ok = true;
        } else {
            bool transformed = false;
            sn_ok = parse_loose_number(sn.text, sn_value, transformed);
            if (sn_ok && transformed) {
                warnings.push_back("S/N stored as text in row " +
                                   std::to_string(row) + " ('" + sn.text +
                                   "'); converted");
            }
        }
        if (!sn_ok) {
            // A text-only row (e.g. a trailing note) is left for the note
            // scanner; a row with real values but a bad S/N is reported.
            bool any_numeric = false;
            for (const auto& [role, cell_value] : table_row.by_role) {
                if (role != "sn" && cell_value.present && cell_value.is_number) {
                    any_numeric = true;
                    break;
                }
            }
            if (any_numeric) {
                warnings.push_back("row " + std::to_string(row) + " in " +
                                   file_label + ": S/N '" + sn.text +
                                   "' is not numeric; row skipped");
                last_used_row = row;
            }
            continue;
        }
        if (std::fabs(sn_value - std::llround(sn_value)) > 1e-9) {
            warnings.push_back("row " + std::to_string(row) + ": S/N " +
                               format_number(sn_value) +
                               " is not an integer; rounding");
        }
        table_row.id = std::llround(sn_value);
        table_row.row = row;
        sn_rows[table_row.id].push_back(row);
        rows.push_back(std::move(table_row));
        last_used_row = row;
    }

    // Duplicate S/N: report once per id (with every row it appears on); the
    // caller keeps the first occurrence and must not confirm such a join.
    for (const auto& [id, sheet_rows] : sn_rows) {
        if (sheet_rows.size() > 1) {
            warnings.push_back(file_label + ": S/N " + std::to_string(id) +
                               " appears on rows " + format_row_list(sheet_rows) +
                               "; keeping the first occurrence (row " +
                               std::to_string(sheet_rows.front()) + ")");
            if (duplicate_rows) {
                duplicate_rows->emplace(id, sheet_rows);
            }
        }
    }

    for (const auto& [raw_header, record] : conversions) {
        warnings.push_back("column '" + raw_header + "': " +
                           std::to_string(record.first) +
                           " text-encoded numeric value(s) converted (e.g. '" +
                           record.second + "')");
    }
    return rows;
}

std::optional<double> numeric_of(const TableRow& row, const std::string& role)
{
    const auto it = row.by_role.find(role);
    if (it == row.by_role.end() || !it->second.present || !it->second.is_number) {
        return std::nullopt;
    }
    return it->second.number;
}

double median_of(std::vector<double> values)
{
    std::sort(values.begin(), values.end());
    const std::size_t n = values.size();
    if (n % 2 == 1) {
        return values[n / 2];
    }
    return (values[n / 2 - 1] + values[n / 2]) / 2.0;
}

}  // namespace

// ---------------------------------------------------------------------------
// public entry point
// ---------------------------------------------------------------------------

SpParseResult parse_sp_workbook(const std::filesystem::path& sp_path,
                                const std::optional<std::filesystem::path>& gps_path,
                                const SpParseOptions& options)
{
    SpParseResult result;
    std::vector<std::string>& warnings = result.warnings;

    if (sp_path.filename().string().rfind("~$", 0) == 0) {
        throw std::runtime_error(
            "refusing to parse an Excel lock file: " + sp_path.string());
    }
    if (!std::filesystem::exists(sp_path)) {
        throw std::runtime_error("SP workbook not found: " + sp_path.string());
    }
    if (options.nominal_spacing_m && !(options.nominal_spacing_m > 0)) {
        throw std::runtime_error(
            "nominal_spacing_m must be a positive number (got " +
            format_number(*options.nominal_spacing_m) + ")");
    }

    // ---- SP workbook -------------------------------------------------------
    xlnt::workbook sp_book;
    try {
        sp_book.load(sp_path.string());
    } catch (const std::exception& error) {
        throw std::runtime_error("could not open " + sp_path.string() +
                                 " as xlsx: " + error.what());
    }
    SheetMapping sp_mapping =
        find_header(sp_book, sp_path.filename().string(), warnings);
    xlnt::worksheet sp_sheet = sp_book.sheet_by_title(sp_mapping.sheet_title);

    for (const auto& [raw_header, normalized] : sp_mapping.unmapped) {
        warnings.push_back("unmapped column: " + raw_header + " (not stored)");
    }

    if (sp_mapping.role_column.count("average") > 0) {
        const std::string raw = to_lower(sp_mapping.role_raw_header["average"]);
        if (raw.find("mv") == std::string::npos) {
            warnings.push_back("column '" + sp_mapping.role_raw_header["average"] +
                               "' has no unit in its header; assuming mV");
        }
    }

    std::uint32_t last_used_row = sp_mapping.header_row;
    std::map<long long, std::vector<std::uint32_t>> sp_duplicate_rows;
    const std::vector<TableRow> sp_rows = extract_rows(
        sp_sheet, sp_mapping,
        {"sn", "first", "second", "reading", "average", "distance"},
        sp_path.filename().string(), last_used_row, warnings, &sp_duplicate_rows);

    // ---- stations ----------------------------------------------------------
    nlohmann::ordered_json stations = nlohmann::ordered_json::array();
    std::set<long long> seen_ids;  // duplicates already warned in extract_rows
    for (const TableRow& row : sp_rows) {
        if (seen_ids.count(row.id) > 0) {
            continue;  // keep the first occurrence
        }
        seen_ids.insert(row.id);

        nlohmann::ordered_json readings = nlohmann::ordered_json::array();
        double sum = 0.0;
        std::size_t count = 0;
        for (const std::string& role : {"first", "second", "reading"}) {
            const std::optional<double> reading = numeric_of(row, role);
            if (!reading) {
                if (row.by_role.count(role) > 0 && row.by_role.at(role).present) {
                    warnings.push_back(
                        "station " + std::to_string(row.id) + ": non-numeric value in the " +
                        role + " reading column; cell skipped");
                }
                continue;
            }
            readings.push_back(nlohmann::ordered_json{{"raw_mv", *reading}});
            sum += *reading;
            ++count;
        }
        if (count == 0) {
            warnings.push_back("row with S/N " + std::to_string(row.id) +
                               " has no readings; row dropped");
            continue;
        }
        const double average = sum / static_cast<double>(count);

        const std::optional<double> sheet_average = numeric_of(row, "average");
        if (sheet_average &&
            std::fabs(*sheet_average - average) > 0.01) {
            warnings.push_back(
                "station " + std::to_string(row.id) + ": spreadsheet average (" +
                format_number(*sheet_average) + ") differs from recomputed average (" +
                format_number(average) + ") by more than 0.01 mV");
        }

        nlohmann::ordered_json station;
        station["id"] = row.id;
        const std::optional<double> distance = numeric_of(row, "distance");
        if (distance) {
            station["distance_m"] = *distance;
        }
        station["readings"] = std::move(readings);
        station["derived"] = nlohmann::ordered_json{{"average_mv", average}};
        stations.push_back(std::move(station));
    }
    if (stations.empty()) {
        throw std::runtime_error("no stations with readings parsed from " +
                                 sp_path.string());
    }
    // The authoritative id set: only stations that actually made it into the
    // document (dropped/stray rows must not influence the GPS join).
    const std::set<long long> station_ids = [&stations]() {
        std::set<long long> ids;
        for (const auto& station : stations) {
            ids.insert(station["id"].get<long long>());
        }
        return ids;
    }();

    const std::optional<double> any_distance = [&stations]() -> std::optional<double> {
        for (const auto& station : stations) {
            if (station.contains("distance_m")) {
                return station["distance_m"].get<double>();
            }
        }
        return std::nullopt;
    }();
    if (!any_distance) {
        warnings.push_back("no distance column in " + sp_path.filename().string() +
                           " and no derived distances; stations have no distance_m "
                           "(nominal spacing is never assumed)");
    }

    // ---- GPS workbook (optional) -------------------------------------------
    nlohmann::ordered_json joined_sources = nlohmann::ordered_json::array();
    if (gps_path) {
        if (gps_path->filename().string().rfind("~$", 0) == 0) {
            throw std::runtime_error("refusing to parse an Excel lock file: " +
                                     gps_path->string());
        }
        if (!std::filesystem::exists(*gps_path)) {
            throw std::runtime_error("GPS workbook not found: " + gps_path->string());
        }
        xlnt::workbook gps_book;
        try {
            gps_book.load(gps_path->string());
        } catch (const std::exception& error) {
            throw std::runtime_error("could not open " + gps_path->string() +
                                     " as xlsx: " + error.what());
        }
        SheetMapping gps_mapping =
            find_header(gps_book, gps_path->filename().string(), warnings);
        xlnt::worksheet gps_sheet = gps_book.sheet_by_title(gps_mapping.sheet_title);

        for (const auto& [raw_header, normalized] : gps_mapping.unmapped) {
            warnings.push_back("unmapped column: " + raw_header + " (not stored)");
        }
        if (gps_mapping.role_column.count("remark") > 0) {
            warnings.push_back("unmapped column: " +
                               gps_mapping.role_raw_header["remark"] +
                               " (not stored)");
        }

        std::map<long long, std::vector<std::uint32_t>> gps_duplicate_rows;
        std::uint32_t gps_last_row = gps_mapping.header_row;
        const std::vector<TableRow> gps_rows = extract_rows(
            gps_sheet, gps_mapping, {"sn", "easting", "northing", "elevation", "distance"},
            gps_path->filename().string(), gps_last_row, warnings, &gps_duplicate_rows);
        if (gps_rows.empty()) {
            throw std::runtime_error("no GPS rows parsed from " + gps_path->string());
        }

        std::map<long long, std::array<std::optional<double>, 4>> gps_by_id;  // e, n, el, dist
        std::vector<long long> gps_ids;
        for (const TableRow& row : gps_rows) {
            const std::optional<double> easting = numeric_of(row, "easting");
            const std::optional<double> northing = numeric_of(row, "northing");
            const std::optional<double> elevation = numeric_of(row, "elevation");
            if (!easting || !northing) {
                warnings.push_back("GPS row with S/N " + std::to_string(row.id) +
                                   " has no coordinates; row skipped");
                continue;
            }
            if (gps_by_id.count(row.id) > 0) {
                continue;  // duplicate already warned; keep the FIRST row
            }
            gps_by_id[row.id] = {easting, northing, elevation,
                                 numeric_of(row, "distance")};
            gps_ids.push_back(row.id);
        }

        // exact S/N join, never offset-guessed
        std::vector<long long> matched;
        std::vector<long long> unmatched_source;
        for (const auto& [id, coords] : gps_by_id) {
            if (station_ids.count(id) > 0) {
                matched.push_back(id);
            } else {
                unmatched_source.push_back(id);
            }
        }
        // SP stations the join leaves without GPS (offsets are never guessed)
        std::vector<long long> unmatched_station;
        for (const long long id : station_ids) {
            if (gps_by_id.count(id) == 0) {
                unmatched_station.push_back(id);
            }
        }
        const bool sp_duplicates = !sp_duplicate_rows.empty();
        const bool gps_duplicates = !gps_duplicate_rows.empty();
        const bool confirmed = !matched.empty() &&
                               matched.size() == stations.size() &&
                               unmatched_source.empty() &&
                               !sp_duplicates && !gps_duplicates;
        if (!confirmed) {
            // State the actual reason(s), not a generic "ranges differ".
            std::vector<std::string> reasons;
            if (sp_duplicates) {
                for (const auto& [id, sheet_rows] : sp_duplicate_rows) {
                    reasons.push_back("duplicate S/N in the SP sheet: " +
                                      std::to_string(id) + " (rows " +
                                      format_row_list(sheet_rows) + ")");
                }
            }
            if (gps_duplicates) {
                for (const auto& [id, sheet_rows] : gps_duplicate_rows) {
                    reasons.push_back("duplicate S/N in the GPS sheet: " +
                                      std::to_string(id) + " (rows " +
                                      format_row_list(sheet_rows) + ")");
                }
            }
            if (!unmatched_station.empty()) {
                reasons.push_back("SP ids without GPS: " + format_ids(unmatched_station));
            }
            if (!unmatched_source.empty()) {
                reasons.push_back("GPS ids without an SP station: " +
                                  format_ids(unmatched_source));
            }
            if (reasons.empty()) {
                reasons.push_back("no S/N values matched between the SP and GPS sheets");
            }
            std::ostringstream detail;
            detail << "GPS join not confirmed: ";
            for (std::size_t i = 0; i < reasons.size(); ++i) {
                if (i > 0) {
                    detail << "; ";
                }
                detail << reasons[i];
            }
            detail << " (SP stations: "
                   << format_ids({station_ids.begin(), station_ids.end()})
                   << "; GPS stations: " << format_ids({gps_ids.begin(), gps_ids.end()})
                   << "; matched " << matched.size() << " of " << station_ids.size()
                   << ")";
            warnings.push_back(detail.str());
        }

        for (auto& station : stations) {
            const long long id = station["id"].get<long long>();
            const auto it = gps_by_id.find(id);
            if (it == gps_by_id.end()) {
                continue;
            }
            nlohmann::ordered_json gps;
            gps["easting"] = *it->second[0];
            gps["northing"] = *it->second[1];
            if (it->second[2]) {
                gps["elevation"] = *it->second[2];
            }
            station["gps"] = std::move(gps);

            // GPS-side distance is QC-only: the SP distance wins.
            const std::optional<double> gps_distance = it->second[3];
            if (gps_distance && station.contains("distance_m") &&
                std::fabs(*gps_distance -
                          station["distance_m"].get<double>()) > 0.01) {
                warnings.push_back(
                    "GPS distance disagrees with SP distance for station " +
                    std::to_string(id) + " (gps " + format_number(*gps_distance) +
                    " m, sp " + format_number(station["distance_m"].get<double>()) +
                    " m); SP distance kept");
            }
        }

        // QC: consecutive GPS spacing vs nominal spacing (or the median step)
        std::vector<std::pair<long long, const nlohmann::ordered_json*>> located;
        for (const auto& station : stations) {
            if (station.contains("gps")) {
                located.emplace_back(station["id"].get<long long>(), &station);
            }
        }
        std::sort(located.begin(), located.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<double> steps;
        std::vector<std::pair<long long, long long>> step_ids;
        for (std::size_t i = 1; i < located.size(); ++i) {
            const auto& previous = *located[i - 1].second;
            const auto& current = *located[i].second;
            const double dx = current["gps"]["easting"].get<double>() -
                              previous["gps"]["easting"].get<double>();
            const double dy = current["gps"]["northing"].get<double>() -
                              previous["gps"]["northing"].get<double>();
            steps.push_back(std::sqrt(dx * dx + dy * dy));
            step_ids.emplace_back(previous["id"].get<long long>(),
                                  current["id"].get<long long>());
        }
        if (!steps.empty()) {
            const double reference = options.nominal_spacing_m
                                         ? *options.nominal_spacing_m
                                         : median_of(steps);
            const std::string reference_label =
                options.nominal_spacing_m ? "nominal" : "median";
            if (reference <= 0) {
                warnings.push_back(
                    "GPS QC skipped: reference spacing (" + reference_label +
                    ") is " + format_number(reference) +
                    " m; nothing to compare the steps against");
            } else {
                for (std::size_t i = 0; i < steps.size(); ++i) {
                    const double deviation =
                        std::fabs(steps[i] - reference) / reference;
                    if (deviation > 0.5) {
                        warnings.push_back(
                            "GPS QC: step " + std::to_string(step_ids[i].first) +
                            "->" + std::to_string(step_ids[i].second) + " = " +
                            format_number(steps[i]) + " m deviates " +
                            format_number(deviation * 100.0) + "% from " +
                            reference_label + " " + format_number(reference) + " m");
                    }
                }
            }
        }

        nlohmann::ordered_json source;
        source["role"] = "gps";
        source["file"] = gps_path->filename().string();
        source["sha256"] = sha256_hex(read_file(*gps_path));
        source["join_key"] = "station_id";
        source["matched_station_ids"] = matched;
        source["unmatched_source_ids"] = unmatched_source;
        source["unmatched_station_ids"] = unmatched_station;
        source["confirmed"] = confirmed;
        joined_sources.push_back(std::move(source));
    }

    // ---- initial readings ---------------------------------------------------
    const InitialReadings initial =
        extract_initial_readings(sp_sheet, sp_mapping.header_row, warnings);

    // ---- trailing notes ------------------------------------------------------
    const std::optional<std::string> notes =
        extract_trailing_notes(sp_sheet, last_used_row);

    // ---- document ------------------------------------------------------------
    nlohmann::ordered_json document;
    document["format_version"] = "0.2.1";
    document["method"] = "sp";

    nlohmann::ordered_json survey;
    survey["title"] = sp_path.stem().string();
    survey["crs"] = nullptr;  // never guessed; the workbooks state no CRS
    survey["units"] = nlohmann::ordered_json{{"length", "m"}, {"potential", "mV"}};
    document["survey"] = std::move(survey);

    nlohmann::ordered_json provenance;
    provenance["source_file"] = sp_path.filename().string();
    provenance["parser_name"] = "sp_parse";
    provenance["parser_version"] = "0.1.0";
    provenance["source_sha256"] = sha256_hex(read_file(sp_path));
    provenance["parsed_at"] = utc_now_rfc3339();
    if (!joined_sources.empty()) {
        provenance["joined_sources"] = std::move(joined_sources);
    }
    document["provenance"] = std::move(provenance);

    nlohmann::ordered_json data;
    if (options.polarity_convention) {
        data["polarity_convention"] = *options.polarity_convention;
    } else {
        warnings.push_back(
            "polarity_convention not provided; omitting data.polarity_convention "
            "(the output will not validate against the schema until it is set)");
    }
    if (initial.found) {
        nlohmann::ordered_json initial_json;
        std::ostringstream label;
        for (std::size_t i = 0; i < initial.verbatim.size(); ++i) {
            if (i > 0) {
                label << "; ";
            }
            label << initial.verbatim[i];
        }
        initial_json["label"] = label.str();
        initial_json["values"] = initial.values;
        data["initial_readings"] = std::move(initial_json);
    }
    if (notes) {
        data["notes"] = *notes;
    }
    data["stations"] = std::move(stations);
    document["data"] = std::move(data);

    result.document = std::move(document);
    return result;
}

}  // namespace geo_invert
