#include "migrations.hpp"

#include "db.hpp"

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>

namespace geo_invert {
namespace {

// Arbitrary fixed key so every runner serialises on the same advisory lock.
constexpr long long kMigrationLockKey = 745390182;

std::string read_file(const std::filesystem::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("cannot read migration file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << stream.rdbuf();
    return buffer.str();
}

}  // namespace

std::vector<std::string> run_migrations(const std::string& database_url,
                                        const std::filesystem::path& migrations_dir)
{
    if (!std::filesystem::exists(migrations_dir)) {
        throw std::runtime_error("migrations directory not found: " +
                                 migrations_dir.string());
    }

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(migrations_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".sql") {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());  // numbered files apply in order

    Database db(database_url);
    // Baseline: infra/init.sql already created users/projects/surveys/
    // readings/jobs when the container was initialised. schema_migrations is
    // ours; IF NOT EXISTS keeps concurrent first starts safe.
    db.exec("CREATE TABLE IF NOT EXISTS schema_migrations ("
            "filename TEXT PRIMARY KEY, "
            "applied_at TIMESTAMPTZ NOT NULL DEFAULT NOW())");

    // Serialise concurrent runners (decision 13). Session-level lock: released
    // explicitly below and when the connection closes.
    db.exec("SELECT pg_advisory_lock(" + std::to_string(kMigrationLockKey) + ")");

    std::vector<std::string> applied_now;
    try {
        std::set<std::string> applied;
        {
            pqxx::result rows = db.exec("SELECT filename FROM schema_migrations");
            for (const auto& row : rows) {
                applied.insert(row[0].as<std::string>());
            }
        }

        for (const auto& file : files) {
            const std::string filename = file.filename().string();
            if (applied.count(filename) > 0) {
                continue;
            }
            const std::string sql = read_file(file);
            pqxx::work work(db.raw());
            work.exec(sql);
            pqxx::params marker;
            marker.append(filename);
            work.exec("INSERT INTO schema_migrations (filename) VALUES ($1)",
                      marker);
            work.commit();
            applied_now.push_back(filename);
        }

        db.exec("SELECT pg_advisory_unlock(" + std::to_string(kMigrationLockKey) +
                ")");
    } catch (...) {
        // The lock dies with the connection, but unlock explicitly on the
        // clean path is not enough when we throw: release before propagating.
        try {
            db.exec("SELECT pg_advisory_unlock(" + std::to_string(kMigrationLockKey) +
                    ")");
        } catch (const std::exception&) {
            // connection is already broken; the lock dies with the session
        }
        throw;
    }

    return applied_now;
}

}  // namespace geo_invert
