// CTest binary for the database layer (Brief 1). Cases skip with a clear
// message when PostgreSQL is unreachable; they never fail because of a
// missing database. Tests run against a throwaway database that is dropped
// afterwards — the compose `geocalc` database is only used to create it.
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "db.hpp"
#include "migrations.hpp"

namespace {

std::filesystem::path migrations_dir()
{
    static const std::filesystem::path dir = MIGRATIONS_DIR;
    return dir;
}

std::string read_file(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("cannot read file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

/// The throwaway database used by every case.
constexpr const char* kTestDbName = "geo_invert_brief1_test";

std::string test_db_url(const std::string& base_url)
{
    // Replace the path component (the database name) of the base URL.
    const auto scheme_end = base_url.find("://");
    const auto slash = base_url.find('/', scheme_end + 3);
    if (slash == std::string::npos) {
        return base_url + "/" + kTestDbName;
    }
    return base_url.substr(0, slash + 1) + kTestDbName;
}

/// The baseline schema (infra/init.sql) that the compose container applies at
/// init; 0002_upload_auth.sql assumes it exists.
std::filesystem::path init_sql_path()
{
    return migrations_dir().parent_path().parent_path() / "infra" / "init.sql";
}

#define EXPECT(condition, message)                                       \
    do {                                                                 \
        if (!(condition)) {                                              \
            throw std::runtime_error(std::string("expect failed: ") +    \
                                     (message));                         \
        }                                                                \
    } while (false)

/// Creates a fresh test database; returns its URL. Connects to the base
/// database only for the CREATE/DROP statements.
std::string recreate_test_db(const std::string& base_url)
{
    geo_invert::Database admin(base_url);
    admin.exec_no_tx(std::string("DROP DATABASE IF EXISTS ") + kTestDbName);
    admin.exec_no_tx(std::string("CREATE DATABASE ") + kTestDbName);
    // Apply the baseline exactly like the compose container does at init.
    const std::string url = test_db_url(base_url);
    geo_invert::Database baseline(url);
    baseline.exec_no_tx(read_file(init_sql_path()));
    return url;
}

void drop_test_db(const std::string& base_url)
{
    try {
        geo_invert::Database admin(base_url);
        admin.exec_no_tx(std::string("DROP DATABASE IF EXISTS ") + kTestDbName);
    } catch (const std::exception& error) {
        std::cout << "  (cleanup warning: " << error.what() << ")\n";
    }
}

void case_migrate_fresh_and_idempotent(const std::string& base_url)
{
    const std::string url = recreate_test_db(base_url);

    // First run applies the migration and creates the amended schema.
    const auto applied_first = geo_invert::run_migrations(url, migrations_dir());
    EXPECT(std::find(applied_first.begin(), applied_first.end(),
                     "0002_upload_auth.sql") != applied_first.end(),
           "0002_upload_auth.sql applied on a fresh database");

    geo_invert::Database db(url);
    const auto table_exists = [&](const char* table) {
        const auto rows = db.exec_params(
            "SELECT 1 FROM information_schema.tables WHERE table_name = $1",
            {std::optional<std::string>(table)});
        return rows.size() == 1;
    };
    for (const char* table :
         {"sessions", "parsed_documents", "join_confirmations", "plot_specs"}) {
        EXPECT(table_exists(table), std::string("table created: ") + table);
    }

    // Amended columns exist (design §2.1 + amendments).
    const auto column_exists = [&](const char* table, const char* column) {
        const auto rows = db.exec_params(
            "SELECT 1 FROM information_schema.columns WHERE table_name = $1 "
            "AND column_name = $2",
            {std::optional<std::string>(table),
             std::optional<std::string>(column)});
        return rows.size() == 1;
    };
    for (const auto& [table, column] :
         {std::pair{"surveys", "polarity_convention"},
          {"surveys", "nominal_spacing_m"},
          {"readings", "sha256"},
          {"parsed_documents", "parent_id"},
          {"parsed_documents", "revision_reason"},
          {"join_confirmations", "resulting_document_id"}}) {
        EXPECT(column_exists(table, column),
               std::string("column exists: ") + table + "." + column);
    }

    // Second run applies nothing.
    const auto applied_second = geo_invert::run_migrations(url, migrations_dir());
    EXPECT(applied_second.empty(), "second run applies nothing");
    const auto migration_rows =
        db.exec("SELECT COUNT(*) FROM schema_migrations WHERE filename = "
                "'0002_upload_auth.sql'");
    EXPECT(migration_rows[0][0].as<long long>() == 1,
           "0002 recorded exactly once in schema_migrations");

    // Insert + read of a survey row through the parameterised helper.
    const auto inserted = db.exec_params(
        "INSERT INTO surveys (name, method, status, polarity_convention) "
        "VALUES ($1, $2, $3, $4) RETURNING id, name, method",
        {std::optional<std::string>("Brief 1 test survey"),
         std::optional<std::string>("sp"),
         std::optional<std::string>("parsed"),
         std::optional<std::string>("AS RECORDED - test")});
    EXPECT(inserted.size() == 1, "survey row inserted");
    const std::string survey_id = inserted[0]["id"].as<std::string>();
    const auto read_back = db.exec_params(
        "SELECT name, method, status, polarity_convention, "
        "nominal_spacing_m FROM surveys WHERE id = $1",
        {std::optional<std::string>(survey_id)});
    EXPECT(read_back.size() == 1, "survey row read back");
    EXPECT(read_back[0]["name"].as<std::string>() == "Brief 1 test survey",
           "name round-trips");
    EXPECT(read_back[0]["status"].as<std::string>() == "parsed",
           "status round-trips");
    EXPECT(read_back[0]["polarity_convention"].as<std::string>() ==
               "AS RECORDED - test",
           "polarity_convention round-trips");
    EXPECT(read_back[0]["nominal_spacing_m"].is_null(),
           "nominal_spacing_m is NULL when not provided");
}

void case_advisory_lock_serialises(const std::string& base_url)
{
    const std::string url = recreate_test_db(base_url);

    // Simulate another runner holding the migration lock.
    geo_invert::Database holder(url);
    holder.exec("SELECT pg_advisory_lock(745390182)");

    bool finished = false;
    std::vector<std::string> applied;
    std::string worker_error;
    std::thread worker([&] {
        try {
            applied = geo_invert::run_migrations(url, migrations_dir());
            finished = true;
        } catch (const std::exception& error) {
            worker_error = error.what();
            finished = true;  // an error is also "finished" — and a failure
        }
    });

    // While the lock is held, the runner must still be waiting.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!finished && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    EXPECT(!finished, "runner waits for the advisory lock while it is held");

    // Releasing the lock lets the runner proceed and apply exactly once.
    holder.exec("SELECT pg_advisory_unlock(745390182)");
    worker.join();
    EXPECT(worker_error.empty(), "runner completed after the lock was released");
    EXPECT(finished && applied.size() == 1, "migration applied after unlock");

    geo_invert::Database db(url);
    const auto rows = db.exec(
        "SELECT COUNT(*) FROM schema_migrations WHERE filename = "
        "'0002_upload_auth.sql'");
    EXPECT(rows[0][0].as<long long>() == 1,
           "concurrent runners cannot double-apply under the lock");
}

struct TestCase {
    const char* name;
    void (*run)(const std::string& base_url);
};

const TestCase kCases[] = {
    {"migrate_fresh_and_idempotent", case_migrate_fresh_and_idempotent},
    {"advisory_lock_serialises", case_advisory_lock_serialises},
};

}  // namespace

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::cerr << "usage: db_tests <case|all>\n";
        return 2;
    }

    // Skip with a clear message when no database is configured/reachable.
    if (!geo_invert::Database::configured()) {
        std::cout << "SKIP: DATABASE_URL is not set (see .env.example); "
                     "database tests skipped\n";
        return 0;
    }
    std::string base_url;
    try {
        base_url = geo_invert::Database::connection_url_from_env();
        geo_invert::Database probe(base_url);
    } catch (const std::exception& error) {
        std::cout << "SKIP: PostgreSQL not reachable (" << error.what()
                  << "); database tests skipped\n";
        return 0;
    }

    const std::string requested = argv[1];
    int failures = 0;
    for (const auto& test : kCases) {
        if (requested != "all" && requested != test.name) {
            continue;
        }
        try {
            test.run(base_url);
            drop_test_db(base_url);  // best effort between cases
            std::cout << "PASS " << test.name << "\n";
        } catch (const std::exception& error) {
            ++failures;
            drop_test_db(base_url);
            std::cout << "FAIL " << test.name << ": " << error.what() << "\n";
        }
    }
    if (failures > 0) {
        std::cout << failures << " database test case(s) failed\n";
    }
    return failures == 0 ? 0 : 1;
}
