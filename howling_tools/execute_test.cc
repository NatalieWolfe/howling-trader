#include "howling_tools/execute_lib.h"

#include <string>
#include <utility>

#include "cli/printing.h"
#include "data/aggregate.h"
#include "data/stock.pb.h"
#include "trading/metrics.h"
#include "trading/trading_state.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

TEST(ExecuteTest, FinalizeSummaryMetricsPopulatesFundsAndAssetsValue) {
  trading_state state{.initial_funds = 20'000.0, .available_funds = 18'500.0};
  state.positions[stock::MSFT].push_back(
      {.symbol = stock::MSFT, .price = 400.0, .quantity = 5});
  window latest_window{};
  latest_window.candle.set_close(420.0);
  state.market[stock::MSFT].one_minute.push_back(std::move(latest_window));

  metrics m{
      .name = "Summary",
      .initial_funds = state.initial_funds,
      .sales = 5,
      .profitable_sales = 3,
      .deltas = {100.0, -50.0},
  };

  finalize_summary_metrics(m, state);

  EXPECT_EQ(m.name, "Summary");
  EXPECT_DOUBLE_EQ(m.initial_funds, 20'000.0);
  EXPECT_DOUBLE_EQ(m.available_funds, 18'500.0);
  EXPECT_DOUBLE_EQ(m.assets_value, 2'100.0);
  EXPECT_EQ(m.sales, 5);
  EXPECT_EQ(m.profitable_sales, 3);
  ASSERT_EQ(m.deltas.size(), 2u);
  EXPECT_DOUBLE_EQ(m.deltas[0], 100.0);
  EXPECT_DOUBLE_EQ(m.deltas[1], -50.0);

  const std::string printed = print_metrics(m);
  EXPECT_NE(printed.find("$Δ:     \033[32m600.00\033[0m"), std::string::npos);
  EXPECT_EQ(printed.find("-20000.00"), std::string::npos);
}

} // namespace
} // namespace howling
