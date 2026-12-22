#pragma once

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "data/analyzer.h"
#include "data/stock.pb.h"

namespace howling::logical {

/**
 * @brief Thread-local per-tick cache for scoped analyzer signal decisions.
 *
 * Thread-compatible per thread via thread-local stack frames.
 */
class signal_cache {
public:
  /**
   * @brief RAII stack frame binding cached signal decisions for a symbol.
   */
  class scoped_frame {
  public:
    /**
     * @brief Pushes a new frame for @p symbol onto the thread-local stack.
     *
     * @param symbol Stock symbol associated with cached signals.
     */
    explicit scoped_frame(stock::Symbol symbol);

    scoped_frame(const scoped_frame&) = delete;
    scoped_frame& operator=(const scoped_frame&) = delete;
    scoped_frame(scoped_frame&&) = delete;
    scoped_frame& operator=(scoped_frame&&) = delete;

    /**
     * @brief Restores the previous active frame on scope exit.
     */
    ~scoped_frame();

    /**
     * @brief Stores @p value under @p name in this frame.
     *
     * @param name  Signal identifier within the current scope.
     * @param value Evaluated analyzer decision to cache.
     */
    void insert(std::string name, decision value);

  private:
    friend class signal_cache;

    // Transparent hasher enabling heterogeneous std::string_view lookups in
    // std::unordered_map without allocating a temporary std::string per tick
    // (std::hash<std::string> is not transparent).
    struct _string_hash {
      using is_transparent = void;

      std::size_t operator()(std::string_view value) const noexcept {
        return std::hash<std::string_view>{}(value);
      }
    };

    stock::Symbol _symbol;
    scoped_frame* _parent;
    std::unordered_map<std::string, decision, _string_hash, std::equal_to<>>
        _values;
  };

  /**
   * @brief Looks up @p name for @p symbol from innermost to outermost frame.
   *
   * @param symbol Stock symbol whose scope frames are searched.
   * @param name   Signal name to resolve.
   *
   * @return The innermost cached decision if found, or std::nullopt.
   */
  [[nodiscard]] static std::optional<decision>
  lookup(stock::Symbol symbol, std::string_view name);

private:
  static thread_local scoped_frame* _active_frame;
};

} // namespace howling::logical
