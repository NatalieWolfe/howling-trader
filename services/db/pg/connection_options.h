#pragma once

#include <cstdint>
#include <string>

namespace howling {

/**
 * @brief TLS verification mode for PostgreSQL connections (`sslmode`).
 */
enum class postgres_ssl_mode {
  DISABLE,
  ALLOW,
  PREFER,
  REQUIRE,
  VERIFY_CA,
  VERIFY_FULL,
};

/**
 * @brief Connection parameters for a PostgreSQL server.
 */
struct postgres_options {
  std::string host;
  std::uint16_t port = 5432;
  std::string user;
  std::string password;
  std::string dbname;
  postgres_ssl_mode sslmode = postgres_ssl_mode::PREFER;
};

} // namespace howling
