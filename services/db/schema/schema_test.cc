#include "services/db/schema/schema.h"

#include <regex>
#include <string>
#include <string_view>
#include <unordered_set>

#include <iostream>

#include "absl/strings/str_join.h"
#include "sqlite3.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling::db_internal {
namespace {

using ::testing::StartsWith;

TEST(GetSchemaVersion, MatchesFullSchemaInsert) {
  sqlite3* db;
  ASSERT_EQ(sqlite3_open(":memory:", &db), SQLITE_OK);

  for (std::string_view command : get_full_schema()) {
    char* error_message = nullptr;
    int res = sqlite3_exec(
        db, std::string{command}.c_str(), nullptr, nullptr, &error_message);
    if (res != SQLITE_OK) {
      std::string error = error_message;
      sqlite3_free(error_message);
      sqlite3_close(db);
      FAIL() << "Failed to execute schema command: " << command << " (" << error
             << ")";
    }
  }

  sqlite3_stmt* stmt;
  ASSERT_EQ(
      sqlite3_prepare_v2(
          db, "SELECT v FROM howling_version", -1, &stmt, nullptr),
      SQLITE_OK);
  ASSERT_EQ(sqlite3_step(stmt), SQLITE_ROW);
  int db_version = sqlite3_column_int(stmt, 0);
  sqlite3_finalize(stmt);
  sqlite3_close(db);

  EXPECT_EQ(get_schema_version(), db_version);
}

TEST(GetFullSchema, StartsWithCreateVersionTable) {
  EXPECT_THAT(
      *get_full_schema().begin(), StartsWith("CREATE TABLE howling_version "));
}

TEST(GetFullSchema, InsertsVersion) {
  std::string insert_line;
  for (std::string_view command : get_full_schema()) {
    if (command.contains("INSERT INTO howling_version ")) {
      EXPECT_TRUE(insert_line.empty()) << "Multiple version insertions found!";
      insert_line = std::string{command};
    }
  }
  EXPECT_FALSE(insert_line.empty()) << "No version insertion found!";
}

TEST(GetFullSchema, CreatesAllExpectedTables) {
  const std::unordered_set<std::string> expected_tables{
      "howling_version",
      "auth_tokens",
      "candles",
      "market",
      "trades",
      "enum_symbols",
      "enum_actions",
      "market_hours"};
  std::unordered_set<std::string> missing_tables = expected_tables;
  std::regex table_regex{R"re(CREATE TABLE (\w+))re"};
  for (std::string_view command : get_full_schema()) {
    std::cmatch match;
    if (std::regex_search(command.begin(), command.end(), match, table_regex)) {
      std::string table_name = match.str(1);
      EXPECT_TRUE(expected_tables.contains(table_name))
          << "Unexpected table definition for " << table_name;
      EXPECT_TRUE(missing_tables.contains(table_name))
          << "Duplicate creation for table " << table_name;
      missing_tables.erase(table_name);
    }
  }
  EXPECT_TRUE(missing_tables.empty()) << "Missing definitions for table(s): "
                                      << absl::StrJoin(missing_tables, ", ");
}

TEST(GetSchemaUpdate, ReturnsUpdatesForVersion1) {
  bool found_auth_tokens = false;
  for (std::string_view command : get_schema_update(1)) {
    if (command.contains("CREATE TABLE auth_tokens")) {
      found_auth_tokens = true;
    }
  }
  EXPECT_TRUE(found_auth_tokens);
}

TEST(GetSchemaUpdate, ReturnsUpdatesForVersion5) {
  bool found_market_hours = false;
  bool found_version_bump = false;
  for (std::string_view command : get_schema_update(5)) {
    if (command.contains("CREATE TABLE market_hours")) {
      found_market_hours = true;
    }
    if (command.contains("UPDATE howling_version SET v = 6")) {
      found_version_bump = true;
    }
  }
  EXPECT_TRUE(found_market_hours);
  EXPECT_TRUE(found_version_bump);
}

TEST(GetSchemaUpdate, MigratesFromVersion1ToLatestInSqlite) {
  sqlite3* db;
  ASSERT_EQ(sqlite3_open(":memory:", &db), SQLITE_OK);

  const char* v1_sql = R"sql(
    CREATE TABLE howling_version (
      v                 INT NOT NULL,
      updater_id        BIGINT NULL,
      update_started_at TIMESTAMP NULL,
      updated_at        TIMESTAMP NOT NULL
    );
    CREATE TABLE trades (
      symbol      INT NOT NULL,
      executed_at TIMESTAMP NOT NULL,
      action      INT NOT NULL,
      price       DOUBLE PRECISION NOT NULL,
      quantity    BIGINT NOT NULL,
      confidence  DOUBLE PRECISION NOT NULL,
      dry_run     BOOLEAN NOT NULL
    );
    INSERT INTO howling_version (v, updater_id, update_started_at, updated_at)
    VALUES (1, NULL, NULL, CURRENT_TIMESTAMP);
  )sql";
  char* error_message = nullptr;
  ASSERT_EQ(
      sqlite3_exec(db, v1_sql, nullptr, nullptr, &error_message), SQLITE_OK)
      << (error_message ? error_message : "");

  for (std::string_view command : get_schema_update(1)) {
    int res = sqlite3_exec(
        db, std::string{command}.c_str(), nullptr, nullptr, &error_message);
    if (res != SQLITE_OK) {
      std::string error = error_message ? error_message : "";
      sqlite3_free(error_message);
      sqlite3_close(db);
      FAIL() << "Failed to execute migration command: " << command << " ("
             << error << ")";
    }
  }

  sqlite3_stmt* stmt;
  ASSERT_EQ(
      sqlite3_prepare_v2(
          db, "SELECT v FROM howling_version", -1, &stmt, nullptr),
      SQLITE_OK);
  ASSERT_EQ(sqlite3_step(stmt), SQLITE_ROW);
  EXPECT_EQ(sqlite3_column_int(stmt, 0), get_schema_version());
  sqlite3_finalize(stmt);

  ASSERT_EQ(
      sqlite3_prepare_v2(
          db,
          "SELECT name FROM sqlite_schema WHERE type = 'table' AND name = "
          "'market_hours'",
          -1,
          &stmt,
          nullptr),
      SQLITE_OK);
  EXPECT_EQ(sqlite3_step(stmt), SQLITE_ROW);
  sqlite3_finalize(stmt);
  sqlite3_close(db);
}

} // namespace
} // namespace howling::db_internal
