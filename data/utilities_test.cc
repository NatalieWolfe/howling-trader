#include "data/utilities.h"

#include <algorithm>
#include <string>
#include <vector>

#include "data/stock.pb.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

TEST(UtilitiesTest, MstfIsRemovedAndMsftIsValid) {
  stock::Symbol sym = stock::SYMBOL_UNSPECIFIED;
  EXPECT_FALSE(stock::Symbol_Parse("MSTF", &sym));

  std::string err;
  EXPECT_FALSE(stock::AbslParseFlag("MSTF", &sym, &err));
  EXPECT_FALSE(err.empty());

  EXPECT_TRUE(stock::Symbol_Parse("MSFT", &sym));
  EXPECT_EQ(sym, stock::MSFT);

  err.clear();
  EXPECT_TRUE(stock::AbslParseFlag("MSFT", &sym, &err)) << err;
  EXPECT_EQ(sym, stock::MSFT);

  std::vector<stock::Symbol> listed_symbols;
  for (stock::Symbol listed : list_stock_symbols()) {
    listed_symbols.push_back(listed);
    EXPECT_NE(stock::Symbol_Name(listed), "MSTF");
    EXPECT_NE(static_cast<int>(listed), 17);
  }
  EXPECT_NE(
      std::find(listed_symbols.begin(), listed_symbols.end(), stock::MSFT),
      listed_symbols.end());
  EXPECT_NE(
      std::find(listed_symbols.begin(), listed_symbols.end(), stock::NVDA),
      listed_symbols.end());
  EXPECT_NE(
      std::find(listed_symbols.begin(), listed_symbols.end(), stock::ANT),
      listed_symbols.end());
  EXPECT_EQ(
      std::find(
          listed_symbols.begin(),
          listed_symbols.end(),
          stock::SYMBOL_UNSPECIFIED),
      listed_symbols.end());

  std::vector<stock::Symbol> parsed_list;
  err.clear();
  EXPECT_TRUE(stock::AbslParseFlag("AAPL,MSFT,NVDA", &parsed_list, &err))
      << err;
  EXPECT_EQ(
      parsed_list,
      (std::vector<stock::Symbol>{stock::AAPL, stock::MSFT, stock::NVDA}));

  std::vector<stock::Symbol> invalid_list;
  err.clear();
  EXPECT_FALSE(stock::AbslParseFlag("AAPL,MSTF,NVDA", &invalid_list, &err));
}

} // namespace
} // namespace howling
