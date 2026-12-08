#include "services/db/pg/query.h"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "libpq/libpq-fe.h"
#include "services/db/pg/connection.h"
#include "services/db/pg/param_binder.h"
#include "gtest/gtest.h"

namespace howling::pg {
namespace {

unique_conn make_disconnected_conn() {
  unique_conn conn{PQconnectdb("host='/nonexistent_pg_socket_dir'")};
  return conn;
}

TEST(PgQueryTest, IsNonCopyableAndNonMovable) {
  static_assert(!std::is_copy_constructible_v<query>);
  static_assert(!std::is_copy_assignable_v<query>);
  static_assert(!std::is_move_constructible_v<query>);
  static_assert(!std::is_move_assignable_v<query>);
}

TEST(PgQueryTest, InitializesEmptyAndThrowsOnReadBeforeExecution) {
  unique_conn conn = make_disconnected_conn();
  ASSERT_NE(conn, nullptr);

  query active_query{*conn, "SELECT $1::INT4"};
  EXPECT_EQ(active_query.row_count(), 0);

  int32_t value = 0;
  EXPECT_THROW(active_query.read_all(value), std::out_of_range);

  active_query.bind_all(static_cast<int32_t>(42));
  active_query.add_param(std::optional<std::string_view>{std::nullopt});
  EXPECT_EQ(active_query.row_count(), 0);
  EXPECT_THROW(active_query.read_all(value), std::out_of_range);
}

TEST(PgQueryTest, AcceptsPreBoundParamBinder) {
  unique_conn conn = make_disconnected_conn();
  ASSERT_NE(conn, nullptr);

  param_binder params;
  params.bind(static_cast<int32_t>(7));
  params.bind(std::string_view{"NVDA"});

  query active_query{*conn, "SELECT $1, $2", std::move(params)};
  EXPECT_EQ(active_query.row_count(), 0);

  int32_t id = 0;
  std::string name;
  EXPECT_THROW(active_query.read_all(id, name), std::out_of_range);
}

TEST(PgQueryTest, ThrowsOnDisconnectedExecutionAndPrepare) {
  unique_conn conn = make_disconnected_conn();
  ASSERT_NE(conn, nullptr);

  query one_shot{*conn, "SELECT 1"};
  EXPECT_THROW(one_shot.execute(), std::runtime_error);
  EXPECT_EQ(one_shot.row_count(), 0);

  EXPECT_THROW(
      (void)query::prepare<int32_t>(*conn, "SELECT $1::INT4"),
      std::runtime_error);

  int32_t result = 0;
  EXPECT_THROW(execute_read(*conn, "SELECT 1", result), std::runtime_error);
}

} // namespace
} // namespace howling::pg
