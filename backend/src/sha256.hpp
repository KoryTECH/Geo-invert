// Minimal SHA-256 (FIPS 180-4) used for provenance hashing of source workbooks.
// Deliberately dependency-free so the parser does not need OpenSSL.
#pragma once

#include <cstdint>
#include <string>

namespace geo_invert {

/// Returns the SHA-256 digest of `data` as 64 lowercase hex characters.
std::string sha256_hex(const std::string& data);

}  // namespace geo_invert
