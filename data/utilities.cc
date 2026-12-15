#include "data/utilities.h"

#include <filesystem>
#include <generator>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/str_split.h"
#include "data/stock.pb.h"
#include "files/files.h"
#include "google/protobuf/text_format.h"
#include "strings/format.h"
#include "strings/trim.h"

namespace howling::stock {
namespace {

std::string to_upper_string(std::string_view text) {
  std::string upper;
  upper.reserve(text.size());
  for (char c : text) upper.push_back(::howling::to_upper(c));
  return upper;
}

} // namespace

bool AbslParseFlag(absl::string_view text, Symbol* symbol, std::string* error) {
  std::string stock_name = to_upper_string(text);
  if (Symbol_Parse(stock_name, symbol)) return true;
  *error = absl::StrCat("Unknown stock symbol: ", text);
  return false;
}

std::string AbslUnparseFlag(Symbol symbol) {
  return Symbol_Name(symbol);
}

bool AbslParseFlag(
    absl::string_view text, std::vector<Symbol>* symbols, std::string* error) {
  std::string_view trimmed = ::howling::trim(text);
  if (to_upper_string(trimmed) == "ALL") {
    symbols->clear();
    for (Symbol symbol : ::howling::list_stock_symbols()) {
      symbols->push_back(symbol);
    }
    return true;
  }

  std::vector<Symbol> parsed;
  for (absl::string_view raw_token :
       absl::StrSplit(trimmed, ',', absl::SkipEmpty())) {
    std::string_view token = ::howling::trim(raw_token);
    if (token.empty()) continue;
    if (to_upper_string(token) == "ALL") {
      *error = "Stock symbol 'ALL' cannot be combined with other symbols.";
      return false;
    }
    Symbol symbol;
    if (!AbslParseFlag(token, &symbol, error)) return false;
    parsed.push_back(symbol);
  }
  *symbols = std::move(parsed);
  return true;
}

std::string AbslUnparseFlag(const std::vector<Symbol>& symbols) {
  std::vector<std::string> parts;
  for (Symbol s : symbols) parts.push_back(Symbol_Name(s));
  return absl::StrJoin(parts, ",");
}

} // namespace howling::stock

namespace howling {
namespace {

namespace fs = ::std::filesystem;

using ::google::protobuf::TextFormat;

const fs::path HISTORY_DIR = "howling-trader/data/history";

} // namespace

fs::path get_history_file_path(stock::Symbol symbol, std::string_view date) {
  fs::path path = HISTORY_DIR / stock::Symbol_Name(symbol) / date;
  path += ".textproto";
  return path;
}

stock::History read_history(const fs::path& path) {
  if (!fs::exists(path)) {
    throw std::runtime_error(absl::StrCat("No data found at ", path.string()));
  }

  stock::History history;
  if (!TextFormat::ParseFromString(files::read_file(path), &history)) {
    throw std::runtime_error(
        absl::StrCat("Failed to parse contents of ", path.string()));
  }
  return history;
}

std::generator<stock::Symbol> list_stock_symbols() {
  const auto& enum_descriptor = *stock::Symbol_descriptor();
  for (int i = 0; i < enum_descriptor.value_count(); ++i) {
    auto* value_descriptor = enum_descriptor.value(i);
    if (value_descriptor && value_descriptor->number() != 0) {
      co_yield static_cast<stock::Symbol>(enum_descriptor.value(i)->number());
    }
  }
}

} // namespace howling
