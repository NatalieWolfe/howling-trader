#include "services/db/pg/connection.h"

#include "services/db/pg/connection_options.h"
#include "gtest/gtest.h"

namespace howling::pg {
namespace {

TEST(PgConnectionTest, BuildsConninfoString) {
  postgres_options options{
      .host = "db.internal",
      .port = 5432,
      .user = "reader",
      .password = "secret",
      .dbname = "howling",
      .sslmode = postgres_ssl_mode::REQUIRE};
  EXPECT_EQ(
      connection_internal::build_conninfo(options),
      "host='db.internal' port='5432' dbname='howling' user='reader' "
      "password='secret' sslmode='require'");
}

TEST(PgConnectionTest, EscapesSpecialCharactersInConninfo) {
  postgres_options options{
      .host = "db host.local",
      .port = 6432,
      .user = "user'name",
      .password = R"(p@ss'w\ord with spaces)",
      .dbname = R"(howl\ing'db)",
      .sslmode = postgres_ssl_mode::VERIFY_FULL};
  EXPECT_EQ(
      connection_internal::build_conninfo(options),
      R"(host='db host.local' port='6432' dbname='howl\\ing\'db' )"
      R"(user='user\'name' password='p@ss\'w\\ord with spaces' )"
      R"(sslmode='verify-full')");
}

} // namespace
} // namespace howling::pg
