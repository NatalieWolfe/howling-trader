#include "services/db/pg/types.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <endian.h>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

#include "absl/strings/str_join.h"

namespace howling::pg {
namespace {

using ::std::chrono::duration_cast;
using ::std::chrono::microseconds;
using ::std::chrono::system_clock;

void check_non_null_data(
    const char* data, int col, std::string_view type_name) {
  if (data == nullptr) {
    throw std::runtime_error(
        std::format(
            "Postgres column {} has null data pointer for {}.",
            col,
            type_name));
  }
}

void check_column_oid(
    int col,
    unsigned int actual_oid,
    std::size_t actual_length,
    std::span<const unsigned int> expected_oids,
    std::string_view type_name) {
  const bool oid_matches =
      std::find(expected_oids.begin(), expected_oids.end(), actual_oid) !=
      expected_oids.end();
  if (!oid_matches) {
    throw std::runtime_error(
        std::format(
            "Postgres column {} type mismatch for {}: expected OID in [{}], "
            "got OID {} (length {}).",
            col,
            type_name,
            absl::StrJoin(expected_oids, ", "),
            actual_oid,
            actual_length));
  }
}

void check_column_length(
    int col,
    unsigned int actual_oid,
    std::size_t actual_length,
    std::size_t expected_length,
    std::string_view type_name) {
  if (actual_length != expected_length) {
    throw std::runtime_error(
        std::format(
            "Postgres column {} length mismatch for {} (OID {}): expected {} "
            "bytes, got {} bytes.",
            col,
            type_name,
            actual_oid,
            expected_length,
            actual_length));
  }
}

} // namespace

std::string encode_int32(int32_t value) {
  uint32_t net_val = htobe32(static_cast<uint32_t>(value));
  return std::string(reinterpret_cast<const char*>(&net_val), sizeof(net_val));
}

std::string encode_int64(int64_t value) {
  uint64_t net_val = htobe64(static_cast<uint64_t>(value));
  return std::string(reinterpret_cast<const char*>(&net_val), sizeof(net_val));
}

std::string encode_double(double value) {
  uint64_t net_val = htobe64(std::bit_cast<uint64_t>(value));
  return std::string(reinterpret_cast<const char*>(&net_val), sizeof(net_val));
}

std::string encode_bool(bool value) {
  char wire_val = value ? 1 : 0;
  return std::string(&wire_val, 1);
}

std::string encode_timestamp(system_clock::time_point value) {
  microseconds duration =
      duration_cast<microseconds>(value.time_since_epoch() - EPOCH);
  return encode_int64(duration.count());
}

int32_t decode_int32(std::string_view data, unsigned int oid, int col) {
  check_non_null_data(data.data(), col, "int32_t");
  constexpr std::array<unsigned int, 1> EXPECTED_OIDS{types_internal::INT4_OID};
  check_column_oid(col, oid, data.size(), EXPECTED_OIDS, "int32_t");
  check_column_length(col, oid, data.size(), sizeof(int32_t), "int32_t");
  uint32_t net_val = 0;
  std::memcpy(&net_val, data.data(), sizeof(net_val));
  return static_cast<int32_t>(be32toh(net_val));
}

int64_t decode_int64(std::string_view data, unsigned int oid, int col) {
  check_non_null_data(data.data(), col, "int64_t");
  constexpr std::array<unsigned int, 1> EXPECTED_OIDS{types_internal::INT8_OID};
  check_column_oid(col, oid, data.size(), EXPECTED_OIDS, "int64_t");
  check_column_length(col, oid, data.size(), sizeof(int64_t), "int64_t");
  uint64_t net_val = 0;
  std::memcpy(&net_val, data.data(), sizeof(net_val));
  return static_cast<int64_t>(be64toh(net_val));
}

double decode_double(std::string_view data, unsigned int oid, int col) {
  check_non_null_data(data.data(), col, "double");
  constexpr std::array<unsigned int, 1> EXPECTED_OIDS{
      types_internal::FLOAT8_OID};
  check_column_oid(col, oid, data.size(), EXPECTED_OIDS, "double");
  check_column_length(col, oid, data.size(), sizeof(double), "double");
  uint64_t net_val = 0;
  std::memcpy(&net_val, data.data(), sizeof(net_val));
  return std::bit_cast<double>(be64toh(net_val));
}

bool decode_bool(std::string_view data, unsigned int oid, int col) {
  check_non_null_data(data.data(), col, "bool");
  constexpr std::array<unsigned int, 1> EXPECTED_OIDS{types_internal::BOOL_OID};
  check_column_oid(col, oid, data.size(), EXPECTED_OIDS, "bool");
  check_column_length(col, oid, data.size(), 1, "bool");
  return data.front() != 0;
}

system_clock::time_point
decode_timestamp(std::string_view data, unsigned int oid, int col) {
  check_non_null_data(data.data(), col, "time_point");
  constexpr std::array<unsigned int, 2> EXPECTED_OIDS{
      types_internal::TIMESTAMP_OID, types_internal::TIMESTAMPTZ_OID};
  check_column_oid(col, oid, data.size(), EXPECTED_OIDS, "time_point");
  check_column_length(col, oid, data.size(), sizeof(int64_t), "time_point");
  uint64_t net_val = 0;
  std::memcpy(&net_val, data.data(), sizeof(net_val));
  int64_t wire_val = static_cast<int64_t>(be64toh(net_val));
  return system_clock::time_point{EPOCH + microseconds{wire_val}};
}

std::string_view
decode_string_view(std::string_view data, unsigned int oid, int col) {
  check_non_null_data(data.data(), col, "string_view");
  constexpr std::array<unsigned int, 6> EXPECTED_OIDS{
      types_internal::TEXT_OID,
      types_internal::VARCHAR_OID,
      types_internal::BPCHAR_OID,
      types_internal::NAME_OID,
      types_internal::BYTEA_OID,
      types_internal::UNKNOWN_OID};
  check_column_oid(col, oid, data.size(), EXPECTED_OIDS, "string_view");
  return data;
}

} // namespace howling::pg
