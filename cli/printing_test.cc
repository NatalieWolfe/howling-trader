#include "cli/printing.h"

#include <string>

#include "trading/metrics.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

TEST(PrintingTest, PrintMetricsFormatsProfitFromAvailableFundsAndAssetsValue) {
  const metrics gain{
      .name = "Summary",
      .initial_funds = 20'000.0,
      .available_funds = 15'250.50,
      .assets_value = 6'000.0,
      .sales = 5,
      .profitable_sales = 3,
  };
  const std::string gain_output = print_metrics(gain);
  EXPECT_EQ(
      gain_output,
      "Summary\n  #Sales: 5\n  +Sales: 3\n  $Δ:     \033[32m1250.50\033[0m");

  const metrics loss{
      .name = "Summary",
      .initial_funds = 20'000.0,
      .available_funds = 14'500.0,
      .assets_value = 5'000.0,
      .sales = 2,
      .profitable_sales = 0,
  };
  const std::string loss_output = print_metrics(loss);
  EXPECT_EQ(
      loss_output,
      "Summary\n  #Sales: 2\n  +Sales: 0\n  $Δ:     \033[31m-500.00\033[0m");

  const metrics flat{
      .name = "Summary",
      .initial_funds = 20'000.0,
      .available_funds = 12'000.0,
      .assets_value = 8'000.0,
      .sales = 1,
      .profitable_sales = 0,
  };
  const std::string flat_output = print_metrics(flat);
  EXPECT_EQ(
      flat_output,
      "Summary\n  #Sales: 1\n  +Sales: 0\n  $Δ:     \033[90m0.00\033[0m");
}

} // namespace
} // namespace howling
