#include "db.hpp"

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace geo_invert {
namespace {

/// Masks the password component of a connection URL so errors can be logged
/// without leaking credentials (vault/08 rule 8).
std::string mask_url(const std::string& url){
    const auto scheme_end = url.find("://");
    if (scheme_end == std::string::npos) {
        return url;
    }
    const auto credentials_end = url.find('@', scheme_end + 3);
    if (credentials_end == std::string::npos) {
        return url;
    }
    const auto credentials = url.substr(scheme_end + 3, credentials_end - scheme_end - 3);
    const auto colon = credentials.find(':');
    if (colon == std::string::npos) {
        return url;
    }
    return url.substr(0, scheme_end + 3) + credentials.substr(0, colon) +
           ":***" + url.substr(credentials_end);
}

}  // namespace

bool Database::configured()
{
    const char* url = std::getenv("DATABASE_URL");
    return url != nullptr && *url != '\0';
}

std::string Database::connection_url_from_env()
{
    const char* url = std::getenv("DATABASE_URL");
    if (url == nullptr || *url == '\0') {
        throw std::runtime_error(
            "DATABASE_URL is not set; database features are unavailable "
            "(see .env.example at the repo root)");
    }
    return url;
}

Database::Database(const std::string& url)
{
    const std::string effective = url.empty() ? connection_url_from_env() : url;
    try {
        conn_ = std::make_unique<pqxx::connection>(effective);
    } catch (const std::exception& error) {
        throw std::runtime_error("could not connect to PostgreSQL (" +
                                 mask_url(effective) + "): " + error.what());
    }
}

pqxx::result Database::exec(const std::string& sql)
{
    pqxx::work work(*conn_);
    pqxx::result result = work.exec(sql);
    work.commit();
    return result;
}

pqxx::result Database::exec_no_tx(const std::string& sql)
{
    pqxx::nontransaction work(*conn_);
    return work.exec(sql);
}

pqxx::result Database::exec_params(
    const std::string& sql, const std::vector<std::optional<std::string>>& params)
{
    pqxx::work work(*conn_);
    pqxx::params p;
    for (const auto& value : params) {
        if (value) {
            p.append(*value);
        } else {
            p.append(std::nullopt);
        }
    }
    pqxx::result result = work.exec(sql, p);
    work.commit();
    return result;
}

pqxx::connection& Database::raw()
{
    return *conn_;
}

}  // namespace geo_invert
