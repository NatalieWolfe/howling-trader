#include "services/db/pg/param_binder.h"

#include <stdexcept>
#include <utility>

namespace howling::pg {

void param_binder::clear() {
  _buffers.clear();
  _param_types.clear();
  _param_values.clear();
  _param_lengths.clear();
  _param_formats.clear();
}

void param_binder::reserve(size_t count) {
  _param_types.reserve(count);
  _param_values.reserve(count);
  _param_lengths.reserve(count);
  _param_formats.reserve(count);
}

void param_binder::_store(unsigned int oid, std::string encoded) {
  std::string& buffer = _buffers.emplace_back(std::move(encoded));
  _param_types.push_back(oid);
  _param_values.push_back(buffer.data());
  _param_lengths.push_back(static_cast<int>(buffer.size()));
  _param_formats.push_back(BINARY_FORMAT);
}

void param_binder::bind(int32_t value) {
  _store(INT4_OID, encode_int32(value));
}

void param_binder::bind(int64_t value) {
  _store(INT8_OID, encode_int64(value));
}

void param_binder::bind(double value) {
  _store(FLOAT8_OID, encode_double(value));
}

void param_binder::bind(bool value) {
  _store(BOOL_OID, encode_bool(value));
}

void param_binder::bind(const char* value) {
  if (value == nullptr) {
    throw std::invalid_argument("Cannot bind null C-string pointer.");
  }
  bind(std::string_view{value});
}

void param_binder::bind(std::string_view value) {
  _store(TEXT_OID, std::string{value});
}

void param_binder::bind(const std::string& value) {
  _store(TEXT_OID, value);
}

void param_binder::bind(const bytes& value) {
  _store(BYTEA_OID, value.value);
}

void param_binder::bind(std::chrono::system_clock::time_point value) {
  _store(TIMESTAMP_OID, encode_timestamp(value));
}

} // namespace howling::pg
