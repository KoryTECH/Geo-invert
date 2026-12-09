// sp_parse: command-line front end for the SP workbook parser.
//
//   sp_parse <sp.xlsx> [gps.xlsx] [options]
//
// Options:
//   -o, --output <path>        write JSON to <path> (default: stdout)
//   --nominal-spacing-m <x>    nominal station spacing in meters
//                              (QC reference only; never stored as distance)
//   --polarity-convention <t>  text for data.polarity_convention (required for
//                              schema-valid output; never invented by the parser)
//   -h, --help
//
// Warnings go to stderr; the JSON document goes to stdout or the output file.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "sp_parser.hpp"

namespace {

void print_usage(std::ostream& out)
{
    out << "usage: sp_parse <sp.xlsx> [gps.xlsx] [options]\n"
           "\n"
           "options:\n"
           "  -o, --output <path>        write JSON to <path> (default: stdout)\n"
           "  --nominal-spacing-m <x>    nominal station spacing (QC reference only)\n"
           "  --polarity-convention <t>  text for data.polarity_convention\n"
           "  -h, --help                 show this help\n";
}

}  // namespace

int main(int argc, char** argv)
{
    std::vector<std::string> args(argv, argv + argc);
    std::optional<std::filesystem::path> sp_path;
    std::optional<std::filesystem::path> gps_path;
    std::optional<std::filesystem::path> output_path;
    geo_invert::SpParseOptions options;

    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(std::cout);
            return 0;
        }
        if (arg == "-o" || arg == "--output") {
            if (i + 1 >= args.size()) {
                std::cerr << "error: " << arg << " requires a path\n";
                return 2;
            }
            output_path = args[++i];
        } else if (arg == "--nominal-spacing-m") {
            if (i + 1 >= args.size()) {
                std::cerr << "error: " << arg << " requires a number\n";
                return 2;
            }
            try {
                options.nominal_spacing_m = std::stod(args[++i]);
            } catch (const std::exception&) {
                std::cerr << "error: " << arg << " got a non-numeric value\n";
                return 2;
            }
        } else if (arg == "--polarity-convention") {
            if (i + 1 >= args.size()) {
                std::cerr << "error: " << arg << " requires text\n";
                return 2;
            }
            options.polarity_convention = args[++i];
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "error: unknown option " << arg << "\n";
            print_usage(std::cerr);
            return 2;
        } else if (!sp_path) {
            sp_path = arg;
        } else if (!gps_path) {
            gps_path = arg;
        } else {
            std::cerr << "error: unexpected extra argument " << arg << "\n";
            return 2;
        }
    }

    if (!sp_path) {
        print_usage(std::cerr);
        return 2;
    }

    try {
        const geo_invert::SpParseResult result =
            geo_invert::parse_sp_workbook(*sp_path, gps_path, options);
        for (const std::string& warning : result.warnings) {
            std::cerr << "warning: " << warning << "\n";
        }
        const std::string text = result.document.dump(2) + "\n";
        if (output_path) {
            std::ofstream out(*output_path, std::ios::binary);
            if (!out) {
                std::cerr << "error: cannot write " << output_path->string() << "\n";
                return 1;
            }
            out << text;
        } else {
            std::cout << text;
        }
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }
    return 0;
}
