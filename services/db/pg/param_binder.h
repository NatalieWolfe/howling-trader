#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "libpq/libpq-fe.h"
#include "services/db/pg/types.h"

namespace howling::pg {

/**
 * @brief Accumulates binary-format parameters for PQexecPrepared and
 * PQexecParams.
 */
class param_binder {
public:
  param_binder() = default;
  param_binder(const param_binder&) = delete;
  param_binder& operator=(const param_binder&) = delete;
  param_binder(param_binder&&) noexcept = default;
  param_binder& operator=(param_binder&&) noexcept = default;

  /**
   * @brief Clears all bound parameters and internal value buffers.
   */
  void clear();

  /**
   * @brief Pre-allocates metadata storage for the expected parameter count.
   */
  void reserve(size_t count);

  /**
   * @brief Binds a 32-bit signed integer parameter (INT4).
   */
  void bind(int32_t value);

  /**
   * @brief Binds a 64-bit signed integer parameter (INT8).
   */
  void bind(int64_t value);

  /**
   * @brief Binds a double-precision floating-point parameter (FLOAT8).
   */
  void bind(double value);

  /**
   * @brief Binds a boolean parameter (BOOL).
   */
  void bind(bool value);

  /**
   * @brief Binds a null-terminated C-string parameter as TEXT.
   *
   * @throws std::invalid_argument if value is nullptr.
   */
  void bind(const char* value);

  /**
   * @brief Disallows binding arbitrary pointer types as booleans.
   */
  void bind(const void*) = delete;

  /**
   * @brief Binds a string view parameter as TEXT.
   */
  void bind(std::string_view value);

  /**
   * @brief Binds a std::string parameter as TEXT.
   */
  void bind(const std::string& value);

  /**
   * @brief Binds a raw byte sequence parameter as BYTEA.
   */
  void bind(const bytes& value);

  /**
   * @brief Binds a UTC time_point parameter as TIMESTAMP.
   */
  void bind(std::chrono::system_clock::time_point value);

  /**
   * @brief Binds an optional parameter, emitting SQL NULL when disengaged.
   */
  template <typename T>
  void bind(const std::optional<T>& value) {
    if (value) {
      bind(*value);
    } else {
      _param_types.push_back(pg_type_id_for<T>());
      _param_values.push_back(nullptr);
      _param_lengths.push_back(0);
      _param_formats.push_back(BINARY_FORMAT);
    }
  }

  /**
   * @brief Returns the number of currently bound parameters.
   */
  [[nodiscard]] int count() const noexcept {
    return static_cast<int>(_param_values.size());
  }

  /**
   * @brief Returns the array of PostgreSQL type OIDs, or nullptr when empty.
   */
  [[nodiscard]] const Oid* types() const noexcept {
    return _param_types.empty() ? nullptr : _param_types.data();
  }

  /**
   * @brief Returns the array of binary value pointers, or nullptr when empty.
   */
  [[nodiscard]] const char* const* values() const noexcept {
    return _param_values.empty() ? nullptr : _param_values.data();
  }

  /**
   * @brief Returns the array of binary byte lengths, or nullptr when empty.
   */
  [[nodiscard]] const int* lengths() const noexcept {
    return _param_lengths.empty() ? nullptr : _param_lengths.data();
  }

  /**
   * @brief Returns the array of parameter format codes, or nullptr when empty.
   */
  [[nodiscard]] const int* formats() const noexcept {
    return _param_formats.empty() ? nullptr : _param_formats.data();
  }

private:
  void _store(unsigned int oid, std::string encoded);

  std::deque<std::string> _buffers;
  std::vector<Oid> _param_types;
  std::vector<const char*> _param_values;
  std::vector<int> _param_lengths;
  std::vector<int> _param_formats;
};

} // namespace howling::pg
