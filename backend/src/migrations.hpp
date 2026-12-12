// Migration runner (Brief 1 of docs/stage2-upload-auth.md).
//
// Applies the numbered .sql files in backend/migrations/ in filename order at
// startup, tracks them in schema_migrations, and holds a Postgres advisory
// lock for the duration so two concurrent runners serialise. The schema
// created by infra/init.sql is the baseline: migration files must be
// idempotent (IF NOT EXISTS everywhere) because the baseline tables already
// exist. infra/init.sql itself is never edited or re-applied here.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace geo_invert {

/// Applies all not-yet-applied .sql files from `migrations_dir` against the
/// given database. Returns the file names applied by THIS call, in order.
/// Throws std::runtime_error when the directory is missing, a file fails, or
/// the database is unreachable.
std::vector<std::string> run_migrations(const std::string& database_url,
                                        const std::filesystem::path& migrations_dir);

}  // namespace geo_invert
