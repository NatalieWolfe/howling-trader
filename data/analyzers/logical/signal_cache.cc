#include "data/analyzers/logical/signal_cache.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "data/analyzer.h"
#include "data/stock.pb.h"

namespace howling::logical {

thread_local signal_cache::scoped_frame* signal_cache::_active_frame = nullptr;

signal_cache::scoped_frame::scoped_frame(stock::Symbol symbol)
    : _symbol(symbol), _parent(_active_frame) {
  _active_frame = this;
}

signal_cache::scoped_frame::~scoped_frame() {
  _active_frame = _parent;
}

void signal_cache::scoped_frame::insert(std::string name, decision value) {
  _values.insert_or_assign(std::move(name), value);
}

std::optional<decision>
signal_cache::lookup(stock::Symbol symbol, std::string_view name) {
  for (const scoped_frame* frame = _active_frame; frame != nullptr;
       frame = frame->_parent) {
    if (frame->_symbol != symbol) continue;
    auto itr = frame->_values.find(name);
    if (itr != frame->_values.end()) return itr->second;
  }
  return std::nullopt;
}

} // namespace howling::logical
