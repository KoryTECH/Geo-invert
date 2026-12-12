// Database access layer (Brief 1 of docs/stage2-upload-auth.md).
//
// A thin wrapper over libpqxx: a connection built from the DATABASE_URL
// environment variable plus a helper for parameterised queries. The
// credentials/host come from infra/docker-compose.yml (service "postgres");
// see .env.example at the repo root for the documented placeholder form.
#pragma once

#include <pqxx/pqxx>

#include <optional>
#include <string>
#include <vector>

namespace geo_invert {

class Database {
public:
    /// True when DATABASE_URL is set to a non-empty value.
    static bool configured();

    /// Reads DATABASE_URL from the environment. Throws std::runtime_error
    /// when it is unset or empty (see .env.example at the repo root).
    static std::string connection_url_from_env();

    /// Connects; an empty `url` means "read DATABASE_URL". Throws
    /// std::runtime_error with a clear message (credentials masked) on
    /// failure.
    explicit Database(const std::string& url = "");

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    /// Runs a statement without parameters (DDL, SET, ...).
    pqxx::result exec(const std::string& sql);

    /// Runs a statement OUTSIDE a transaction — required for statements that
    /// PostgreSQL refuses inside one (CREATE/DROP DATABASE).
    pqxx::result exec_no_tx(const std::string& sql);

    /// Parameterised query: $1, $2, ... are filled from `params` in order;
    /// std::nullopt binds SQL NULL. The upload/auth feature only needs text
    /// parameters (numbers and UUIDs are passed as text and cast by SQL).
    pqxx::result exec_params(
        const std::string& sql,
        const std::vector<std::optional<std::string>>& params);

    /// Escape hatch for the migration runner and transactions.
    pqxx::connection& raw();

private:
    std::unique_ptr<pqxx::connection> conn_;
};

}  // namespace geo_invert
