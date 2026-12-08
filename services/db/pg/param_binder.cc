#include "services/db/pg/param_binder.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "services/db/pg/types.h"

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
  // Appending to std::deque does not invalidate pointers or references to
  // existing elements, so previously stored buffer.data() pointers remain valid
  // (https://cppreference.com/cpp/container/deque).
  std::string& buffer = _buffers.emplace_back(std::move(encoded));
  _param_types.push_back(oid);
  _param_values.push_back(buffer.data());
  _param_lengths.push_back(static_cast<int>(buffer.size()));
  _param_formats.push_back(BINARY_FORMAT);
}

void param_binder::_bind_null(unsigned int oid) {
  _param_types.push_back(oid);
  _param_values.push_back(nullptr);
  _param_lengths.push_back(0);
  _param_formats.push_back(BINARY_FORMAT);
}

void param_binder::bind(int32_t value) {
  _store(type_id_for<int32_t>(), encode_int32(value));
}

void param_binder::bind(int64_t value) {
  _store(type_id_for<int64_t>(), encode_int64(value));
}

void param_binder::bind(double value) {
  _store(type_id_for<double>(), encode_double(value));
}

void param_binder::bind(bool value) {
  _store(type_id_for<bool>(), encode_bool(value));
}

void param_binder::bind(const char* value) {
  if (value == nullptr) {
    throw std::invalid_argument("Cannot bind null C-string pointer.");
  }
  bind(std::string_view{value});
}

void param_binder::bind(std::string_view value) {
  _store(type_id_for<std::string_view>(), std::string{value});
}

void param_binder::bind(const bytes& value) {
  _store(type_id_for<bytes>(), value.value);
}

void param_binder::bind(std::chrono::system_clock::time_point value) {
  _store(
      type_id_for<std::chrono::system_clock::time_point>(),
      encode_timestamp(value));
}

void param_binder::bind(std::nullptr_t) {
  _bind_null(/*oid=*/0);
}

void param_binder::bind(std::nullopt_t) {
  bind(nullptr);
}

} // namespace howling::pg
