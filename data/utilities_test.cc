#include "data/utilities.h"

#include <string>
#include <vector>

#include "absl/flags/marshalling.h"
#include "data/stock.pb.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling::stock {
namespace {

using ::testing::ElementsAre;
using ::testing::HasSubstr;
using ::testing::IsEmpty;
using ::testing::Not;

// Returns every non-unspecified trading symbol in descriptor order.
std::vector<Symbol> expected_all_symbols() {
  std::vector<Symbol> expected;
  expected.append_range(list_stock_symbols());
  return expected;
}

TEST(StockFlagTest, ParsesAllUpperCase) {
  std::vector<Symbol> symbols = {AAPL};
  std::string error;

  EXPECT_TRUE(AbslParseFlag("ALL", &symbols, &error)) << error;
  EXPECT_TRUE(error.empty());
  EXPECT_FALSE(symbols.empty());
  EXPECT_EQ(symbols, expected_all_symbols());
}

TEST(StockFlagTest, ParsesLowercaseAndWhitespaceAllViaAbslParseFlag) {
  std::vector<Symbol> symbols = {NVDA};
  std::string error;

  EXPECT_TRUE(absl::ParseFlag(" all ", &symbols, &error)) << error;
  EXPECT_TRUE(error.empty());
  EXPECT_EQ(symbols, expected_all_symbols());

  symbols = {AAPL};
  EXPECT_TRUE(absl::ParseFlag(" ALL ", &symbols, &error)) << error;
  EXPECT_TRUE(error.empty());
  EXPECT_EQ(symbols, expected_all_symbols());
}

TEST(StockFlagTest, RejectsAllWithTrailingOrLeadingComma) {
  {
    std::vector<Symbol> symbols = {AAPL};
    std::string error;
    EXPECT_FALSE(AbslParseFlag("ALL,", &symbols, &error));
    EXPECT_THAT(error, HasSubstr("ALL"));
    EXPECT_THAT(symbols, ElementsAre(AAPL));
  }
  {
    std::vector<Symbol> symbols = {AAPL};
    std::string error;
    EXPECT_FALSE(AbslParseFlag(",ALL", &symbols, &error));
    EXPECT_THAT(error, HasSubstr("ALL"));
    EXPECT_THAT(symbols, ElementsAre(AAPL));
  }
}

TEST(StockFlagTest, RejectsAllCombinedWithOtherSymbols) {
  {
    std::vector<Symbol> symbols = {AAPL};
    std::string error;
    EXPECT_FALSE(AbslParseFlag("NVDA,ALL", &symbols, &error));
    EXPECT_THAT(error, HasSubstr("ALL"));
    EXPECT_THAT(symbols, ElementsAre(AAPL));
  }
  {
    std::vector<Symbol> symbols = {AAPL};
    std::string error;
    EXPECT_FALSE(AbslParseFlag("ALL,NVDA", &symbols, &error));
    EXPECT_THAT(error, HasSubstr("ALL"));
    EXPECT_THAT(symbols, ElementsAre(AAPL));
  }
  {
    std::vector<Symbol> symbols = {AAPL};
    std::string error;
    EXPECT_FALSE(AbslParseFlag("NVDA, all ", &symbols, &error));
    EXPECT_THAT(error, HasSubstr("ALL"));
    EXPECT_THAT(symbols, ElementsAre(AAPL));
  }
  {
    std::vector<Symbol> symbols = {AAPL};
    std::string error;
    EXPECT_FALSE(AbslParseFlag("ALL,ALL", &symbols, &error));
    EXPECT_THAT(error, HasSubstr("ALL"));
    EXPECT_THAT(symbols, ElementsAre(AAPL));
  }
}

TEST(StockFlagTest, ParsesCommaSeparatedSymbolsWithWhitespace) {
  std::vector<Symbol> symbols = {MSFT};
  std::string error;

  EXPECT_TRUE(AbslParseFlag(" nvda , AAPL , mu ", &symbols, &error)) << error;
  EXPECT_THAT(symbols, ElementsAre(NVDA, AAPL, MU));
}

TEST(StockFlagTest, ParsesEmptyAndWhitespaceAsEmptyList) {
  std::vector<Symbol> symbols = {NVDA};
  std::string error;

  EXPECT_TRUE(AbslParseFlag("   ", &symbols, &error)) << error;
  EXPECT_THAT(symbols, IsEmpty());
}

TEST(StockFlagTest, RejectsUnknownSymbolWithoutCorruptingOutput) {
  std::vector<Symbol> symbols = {AAPL};
  std::string error;

  EXPECT_FALSE(AbslParseFlag("NVDA,UNKNOWN_TICKER", &symbols, &error));
  EXPECT_THAT(error, Not(IsEmpty()));
  EXPECT_THAT(symbols, ElementsAre(AAPL));
}

} // namespace
} // namespace howling::stock
