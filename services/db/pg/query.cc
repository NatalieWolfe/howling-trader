#include "services/db/pg/query.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "libpq/libpq-fe.h"
#include "services/db/pg/connection.h"
#include "services/db/pg/param_binder.h"
#include "services/db/pg/types.h"

namespace howling::pg {
namespace {

constexpr std::string_view PREPARED_PREFIX = "prepared_";

std::string_view read_column_bytes(PGresult* res, int row, int col) {
  check_not_null(res, row, col);
  const char* data = PQgetvalue(res, row, col);
  const int length = PQgetlength(res, row, col);
  if (data == nullptr) {
    throw std::runtime_error(
        std::format(
            "Postgres column {} at row {} returned a null data pointer.",
            col,
            row));
  }
  if (length < 0) {
    throw std::runtime_error(
        std::format(
            "Postgres column {} at row {} returned negative length {}.",
            col,
            row,
            length));
  }
  return std::string_view{data, static_cast<std::size_t>(length)};
}

} // namespace

query::query(_prepared_tag_t, PGconn* conn, std::string name)
    : _conn{conn}, _is_prepared{true}, _name_or_sql{std::move(name)} {}

query::query(PGconn& conn, std::string_view query_str)
    : _conn{&conn}, _is_prepared{false}, _name_or_sql{query_str} {}

query::query(PGconn& conn, std::string_view query_str, param_binder params)
    : _conn{&conn}, _is_prepared{false}, _name_or_sql{query_str},
      _params{std::move(params)} {}

query::~query() {
  _clear_result();
}

void query::_clear_result() {
  if (_res != nullptr) {
    PQclear(_res);
    _res = nullptr;
  }
  _current_row = -1;
  _total_rows = 0;
}

void query::execute() {
  _clear_result();
  if (_is_prepared) {
    _res = PQexecPrepared(
        _conn,
        _name_or_sql.c_str(),
        _params.count(),
        _params.values(),
        _params.lengths(),
        _params.formats(),
        BINARY_FORMAT);
  } else {
    _res = PQexecParams(
        _conn,
        _name_or_sql.c_str(),
        _params.count(),
        _params.types(),
        _params.values(),
        _params.lengths(),
        _params.formats(),
        BINARY_FORMAT);
  }

  int code = PQresultStatus(_res);
  if (code != PGRES_COMMAND_OK && code != PGRES_TUPLES_OK) {
    PGresult* failed = _res;
    _res = nullptr;
    check_command_result(failed, *_conn);
  }
  _current_row = -1;
  _total_rows = PQntuples(_res);
}

bool query::step() {
  if (_res == nullptr) execute();
  return ++_current_row < _total_rows;
}

std::string query::_to_prepared_name(std::string_view query_str) {
  return std::string{PREPARED_PREFIX} +
      std::to_string(std::hash<std::string_view>{}(query_str));
}

void query::_read_column(int row, int col, std::string_view& out) {
  out = decode_string_view(
      read_column_bytes(_res, row, col), PQftype(_res, col), col);
}

void query::_read_column(int row, int col, std::string& out) {
  std::string_view out_view;
  _read_column(row, col, out_view);
  out = std::string{out_view};
}

void query::_read_column(int row, int col, int32_t& out) {
  out =
      decode_int32(read_column_bytes(_res, row, col), PQftype(_res, col), col);
}

void query::_read_column(int row, int col, int64_t& out) {
  out =
      decode_int64(read_column_bytes(_res, row, col), PQftype(_res, col), col);
}

void query::_read_column(int row, int col, double& out) {
  out =
      decode_double(read_column_bytes(_res, row, col), PQftype(_res, col), col);
}

void query::_read_column(int row, int col, bool& out) {
  out = decode_bool(read_column_bytes(_res, row, col), PQftype(_res, col), col);
}

void query::_read_column(
    int row, int col, std::chrono::system_clock::time_point& out) {
  out = decode_timestamp(
      read_column_bytes(_res, row, col), PQftype(_res, col), col);
}

} // namespace howling::pg
