#pragma once

#include <chrono>
#include <cstddef>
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
   * @brief Clears all bound parameters and destroys stored value buffers.
   *
   * Allocated capacity in the parameter metadata vectors (such as from
   * `reserve()`) is retained so the binder can be reused without reallocating
   * metadata storage. Stored string value buffers are destroyed.
   */
  void clear();

  /**
   * @brief Pre-allocates metadata storage for the expected parameter count.
   */
  void reserve(size_t count);

  /**
   * @brief Binds the provided value to the next parameter in binary format.
   *
   * Note: `bind(const char*)` is kept alongside `bind(std::string_view)` so
   * string literals bind as TEXT rather than matching `bind(const void*)` or
   * converting to `bool` (C++ prefers standard pointer/bool conversions over
   * user-defined `std::string_view` conversions).
   *
   * @throws std::invalid_argument - When a null `const char*` pointer is
   *  passed.
   */
  void bind(int32_t value);
  void bind(int64_t value);
  void bind(double value);
  void bind(bool value);
  void bind(const char* value);
  void bind(std::string_view value);
  void bind(const bytes& value);
  void bind(std::chrono::system_clock::time_point value);

  /**
   * @brief Disallows binding arbitrary pointer types as booleans.
   */
  void bind(const void*) = delete;

  /**
   * @brief Binds an untyped SQL NULL parameter (type inferred by PostgreSQL).
   */
  void bind(std::nullptr_t);
  void bind(std::nullopt_t);

  /**
   * @brief Binds an optional parameter, emitting a typed SQL NULL when
   * disengaged.
   */
  template <typename T>
  void bind(const std::optional<T>& value) {
    if (value) {
      bind(*value);
    } else {
      _bind_null(type_id_for<T>());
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
  void _bind_null(unsigned int oid);

  std::deque<std::string> _buffers;
  std::vector<Oid> _param_types;
  std::vector<const char*> _param_values;
  std::vector<int> _param_lengths;
  std::vector<int> _param_formats;
};

} // namespace howling::pg
