#include "trading/executor.h"

#include <limits>
#include <optional>

#include "data/market.pb.h"
#include "data/stock.pb.h"
#include "trading/metrics.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

Market make_market(
    stock::Symbol symbol,
    double bid,
    int64_t bid_lots,
    double ask,
    int64_t ask_lots,
    double last = 0.0,
    int64_t last_lots = 0) {
  Market market;
  market.set_symbol(symbol);
  market.set_bid(bid);
  market.set_bid_lots(bid_lots);
  market.set_ask(ask);
  market.set_ask_lots(ask_lots);
  market.set_last(last);
  market.set_last_lots(last_lots);
  return market;
}

TEST(ExecutorTest, UpdateMarketPreservesCachedPricesOnPartialDeltaFrames) {
  trading_state state{.initial_funds = 20'000.0, .available_funds = 20'000.0};
  executor exec{state, executor::disable_real_money};
  metrics m{.name = "Test", .initial_funds = 20'000.0};

  // Feed full initial quote.
  exec.update_market(make_market(stock::MSFT, 450.0, 2, 451.0, 3, 450.5, 10));

  // Feed lot-only partial deltas (missing prices default to 0).
  exec.update_market(make_market(stock::MSFT, 0.0, 5, 0.0, 0));
  exec.update_market(make_market(stock::MSFT, 0.0, 0, 0.0, 7));
  exec.update_market(make_market(stock::MSFT, 0.0, 0, 0.0, 0, 0.0, 20));

  std::optional<trading_state::position> first_buy = exec.buy(stock::MSFT, m);
  ASSERT_TRUE(first_buy.has_value());
  EXPECT_DOUBLE_EQ(first_buy->price, 451.0);

  std::optional<trading_state::position> first_sell = exec.sell(stock::MSFT, m);
  ASSERT_TRUE(first_sell.has_value());
  EXPECT_DOUBLE_EQ(first_sell->price, 450.0);

  // Feed price-only partial deltas with zero lot counts.
  exec.update_market(make_market(stock::MSFT, 452.0, 0, 0.0, 0));
  exec.update_market(make_market(stock::MSFT, 0.0, 0, 453.0, 0));

  std::optional<trading_state::position> second_buy = exec.buy(stock::MSFT, m);
  ASSERT_TRUE(second_buy.has_value());
  EXPECT_DOUBLE_EQ(second_buy->price, 453.0);

  std::optional<trading_state::position> second_sell =
      exec.sell(stock::MSFT, m);
  ASSERT_TRUE(second_sell.has_value());
  EXPECT_DOUBLE_EQ(second_sell->price, 452.0);
}

TEST(ExecutorTest, BuyRejectsNonPositiveAndNonFiniteAskPrice) {
  trading_state state{.initial_funds = 20'000.0, .available_funds = 20'000.0};
  executor exec{state, executor::disable_real_money};
  metrics m{.name = "Test", .initial_funds = 20'000.0};

  // Market has only bid price (ask = 0.0).
  exec.update_market(make_market(stock::MSFT, 100.0, 5, 0.0, 0));
  EXPECT_FALSE(exec.buy(stock::MSFT, m).has_value());
  EXPECT_DOUBLE_EQ(state.available_funds, 20'000.0);
  EXPECT_TRUE(state.positions.empty());

  // Negative, NaN, and +inf ask prices must not allow a buy.
  exec.update_market(make_market(stock::MSFT, 100.0, 5, -5.0, 2));
  EXPECT_FALSE(exec.buy(stock::MSFT, m).has_value());
  EXPECT_DOUBLE_EQ(state.available_funds, 20'000.0);
  EXPECT_TRUE(state.positions.empty());

  exec.update_market(make_market(
      stock::MSFT, 100.0, 5, std::numeric_limits<double>::quiet_NaN(), 2));
  EXPECT_FALSE(exec.buy(stock::MSFT, m).has_value());
  EXPECT_DOUBLE_EQ(state.available_funds, 20'000.0);
  EXPECT_TRUE(state.positions.empty());

  exec.update_market(make_market(
      stock::MSFT, 100.0, 5, std::numeric_limits<double>::infinity(), 2));
  EXPECT_FALSE(exec.buy(stock::MSFT, m).has_value());
  EXPECT_DOUBLE_EQ(state.available_funds, 20'000.0);
  EXPECT_TRUE(state.positions.empty());

  // Non-positive or non-finite ask updates must not clobber a valid ask.
  exec.update_market(make_market(stock::NVDA, 99.0, 5, 100.0, 5));
  exec.update_market(make_market(stock::NVDA, 99.0, 5, -5.0, 5));
  exec.update_market(make_market(
      stock::NVDA, 99.0, 5, std::numeric_limits<double>::quiet_NaN(), 5));
  exec.update_market(make_market(
      stock::NVDA, 99.0, 5, std::numeric_limits<double>::infinity(), 5));

  std::optional<trading_state::position> nvda_buy = exec.buy(stock::NVDA, m);
  ASSERT_TRUE(nvda_buy.has_value());
  EXPECT_DOUBLE_EQ(nvda_buy->price, 100.0);
}

TEST(
    ExecutorTest,
    SellRejectsNonPositiveAndNonFiniteBidPriceWithoutRecordingSale) {
  trading_state state{.initial_funds = 20'000.0, .available_funds = 17'750.0};
  state.positions[stock::MSFT].push_back(
      {.symbol = stock::MSFT, .price = 450.0, .quantity = 5});
  executor exec{state, executor::disable_real_money};
  metrics m{.name = "Test", .initial_funds = 20'000.0};

  // Market has only ask price (bid = 0.0).
  exec.update_market(make_market(stock::MSFT, 0.0, 0, 451.0, 3));
  EXPECT_FALSE(exec.sell(stock::MSFT, m).has_value());
  EXPECT_EQ(m.sales, 0);
  EXPECT_EQ(m.profitable_sales, 0);
  EXPECT_DOUBLE_EQ(state.available_funds, 17'750.0);
  ASSERT_EQ(state.positions[stock::MSFT].size(), 1u);
  EXPECT_EQ(state.positions[stock::MSFT][0].quantity, 5);

  // Negative, NaN, and +inf bid prices must not record a sale.
  exec.update_market(make_market(stock::MSFT, -5.0, 2, 451.0, 3));
  EXPECT_FALSE(exec.sell(stock::MSFT, m).has_value());
  EXPECT_EQ(m.sales, 0);
  EXPECT_EQ(m.profitable_sales, 0);
  EXPECT_DOUBLE_EQ(state.available_funds, 17'750.0);
  ASSERT_EQ(state.positions[stock::MSFT].size(), 1u);

  exec.update_market(make_market(
      stock::MSFT, std::numeric_limits<double>::quiet_NaN(), 2, 451.0, 3));
  EXPECT_FALSE(exec.sell(stock::MSFT, m).has_value());
  EXPECT_EQ(m.sales, 0);
  EXPECT_EQ(m.profitable_sales, 0);
  EXPECT_DOUBLE_EQ(state.available_funds, 17'750.0);
  ASSERT_EQ(state.positions[stock::MSFT].size(), 1u);

  exec.update_market(make_market(
      stock::MSFT, std::numeric_limits<double>::infinity(), 2, 451.0, 3));
  EXPECT_FALSE(exec.sell(stock::MSFT, m).has_value());
  EXPECT_EQ(m.sales, 0);
  EXPECT_EQ(m.profitable_sales, 0);
  EXPECT_DOUBLE_EQ(state.available_funds, 17'750.0);
  ASSERT_EQ(state.positions[stock::MSFT].size(), 1u);
}

} // namespace
} // namespace howling
