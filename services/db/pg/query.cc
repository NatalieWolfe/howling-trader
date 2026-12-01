#include "services/db/pg/query.h"

#include <functional>

namespace howling::pg {
namespace {

constexpr std::string_view PREPARED_PREFIX = "prepared_";

} // namespace

query::query(prepared_tag_t, PGconn* conn, std::string name)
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
  check_not_null(_res, row, col);
  out = decode_string_view(
      PQgetvalue(_res, row, col),
      PQgetlength(_res, row, col),
      PQftype(_res, col),
      col);
}

void query::_read_column(int row, int col, std::string& out) {
  std::string_view out_view;
  _read_column(row, col, out_view);
  out = std::string{out_view};
}

void query::_read_column(int row, int col, int32_t& out) {
  check_not_null(_res, row, col);
  out = decode_int32(
      PQgetvalue(_res, row, col),
      PQgetlength(_res, row, col),
      PQftype(_res, col),
      col);
}

void query::_read_column(int row, int col, int64_t& out) {
  check_not_null(_res, row, col);
  out = decode_int64(
      PQgetvalue(_res, row, col),
      PQgetlength(_res, row, col),
      PQftype(_res, col),
      col);
}

void query::_read_column(int row, int col, double& out) {
  check_not_null(_res, row, col);
  out = decode_double(
      PQgetvalue(_res, row, col),
      PQgetlength(_res, row, col),
      PQftype(_res, col),
      col);
}

void query::_read_column(int row, int col, bool& out) {
  check_not_null(_res, row, col);
  out = decode_bool(
      PQgetvalue(_res, row, col),
      PQgetlength(_res, row, col),
      PQftype(_res, col),
      col);
}

void query::_read_column(
    int row, int col, std::chrono::system_clock::time_point& out) {
  check_not_null(_res, row, col);
  out = decode_timestamp(
      PQgetvalue(_res, row, col),
      PQgetlength(_res, row, col),
      PQftype(_res, col),
      col);
}

} // namespace howling::pg
