cmake_minimum_required(VERSION 3.20)
project(geo-invert-backend)

set(CMAKE_CXX_STANDARD 20)



find_package(Crow CONFIG REQUIRED)
find_package(httplib CONFIG REQUIRED)
find_package(Xlnt CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(libpqxx CONFIG REQUIRED)

add_executable(backend src/main.cpp src/inversion_client.cpp)
target_link_libraries(backend PRIVATE Crow::Crow httplib::httplib xlnt::xlnt)

# ---------------------------------------------------------------------------
# SP workbook parser (xlsx -> v0.2 JSON). Used by tools/ and tests/; the
# backend server links it once upload routes land.
# ---------------------------------------------------------------------------
add_library(sp_parser STATIC src/sp_parser.cpp src/sha256.cpp)
target_compile_features(sp_parser PUBLIC cxx_std_20)
target_include_directories(sp_parser PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(sp_parser PUBLIC xlnt::xlnt nlohmann_json::nlohmann_json)

# CLI: sp_parse <sp.xlsx> [gps.xlsx] [options]  -> v0.2 JSON on stdout/file
add_executable(sp_parse tools/sp_parse.cpp)
target_link_libraries(sp_parse PRIVATE sp_parser)

# ---------------------------------------------------------------------------
# Database access layer (Brief 1 of docs/stage2-upload-auth.md).
# ---------------------------------------------------------------------------
add_library(geo_db STATIC src/db.cpp src/migrations.cpp)
target_compile_features(geo_db PUBLIC cxx_std_20)
target_include_directories(geo_db PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(geo_db PUBLIC libpqxx::pqxx)

target_link_libraries(backend PRIVATE geo_db)
target_compile_definitions(backend PRIVATE
    MIGRATIONS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/migrations")

# ---------------------------------------------------------------------------
# Tests (CTest). Fixtures are synthetic; see tests/tools/make_fixtures.py.
# ---------------------------------------------------------------------------
enable_testing()

add_executable(sp_parser_tests tests/sp_parser_tests.cpp)
target_compile_features(sp_parser_tests PRIVATE cxx_std_20)
target_compile_definitions(sp_parser_tests PRIVATE
    SP_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures")
target_link_libraries(sp_parser_tests PRIVATE sp_parser)

foreach(case IN ITEMS
        header_variant
        float_sn
        full_row_merged
        prose_initials
        missing_spacing
        nominal_spacing_qc_only
        typed_avg_mismatch
        no_header
        gps_complete
        gps_missing_station
        gps_range_mismatch
        gps_text_coords
        gps_distance_col
        gps_duplicate_sn
        sp_duplicate_sn
        zero_nominal_spacing
        gps_qc_zero_reference
        sha256_vectors)
    add_test(NAME sp_parser_${case} COMMAND sp_parser_tests ${case})
endforeach()

add_test(NAME sp_cli_smoke
    COMMAND sp_parse
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/header_variant.xlsx
        -o ${CMAKE_CURRENT_BINARY_DIR}/cli_smoke.json)
add_test(NAME sp_cli_gps
    COMMAND sp_parse
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/sp_pairable.xlsx
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/fixtures/gps_complete.xlsx
        --polarity-convention "test convention"
        -o ${CMAKE_CURRENT_BINARY_DIR}/cli_gps.json)

# Database tests (Brief 1): SKIP (exit 0) when PostgreSQL is unreachable.
add_executable(db_tests tests/db_tests.cpp)
target_compile_features(db_tests PRIVATE cxx_std_20)
target_compile_definitions(db_tests PRIVATE
    MIGRATIONS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/migrations")
target_link_libraries(db_tests PRIVATE geo_db)
foreach(case IN ITEMS migrate_fresh_and_idempotent advisory_lock_serialises)
    add_test(NAME db_${case} COMMAND db_tests ${case})
endforeach()
