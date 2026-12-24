#include "data/analyzers/logical/logical_utils.h"

#include <limits>
#include <optional>
#include <stdexcept>

#include "data/analyzer.h"
#include "gtest/gtest.h"

namespace howling::logical {
namespace {

TEST(LogicalUtilsTest, ValidatesActions) {
  EXPECT_TRUE(is_valid_action(action::NO_ACTION));
  EXPECT_TRUE(is_valid_action(action::HOLD));
  EXPECT_TRUE(is_valid_action(action::BUY));
  EXPECT_TRUE(is_valid_action(action::SELL));
  EXPECT_FALSE(is_valid_action(static_cast<action>(99)));

  EXPECT_NO_THROW(validate_action(action::NO_ACTION, "Test"));
  EXPECT_NO_THROW(validate_action(action::HOLD, "Test"));
  EXPECT_NO_THROW(validate_action(action::BUY, "Test"));
  EXPECT_NO_THROW(validate_action(action::SELL, "Test"));
  EXPECT_THROW(
      validate_action(static_cast<action>(-1), "Test"), std::invalid_argument);
}

TEST(LogicalUtilsTest, IndexesActiveActionsConsistently) {
  EXPECT_EQ(active_action_index(action::NO_ACTION), std::nullopt);
  EXPECT_EQ(active_action_index(static_cast<action>(42)), std::nullopt);

  const std::optional<std::size_t> hold_index =
      active_action_index(action::HOLD);
  const std::optional<std::size_t> buy_index = active_action_index(action::BUY);
  const std::optional<std::size_t> sell_index =
      active_action_index(action::SELL);
  ASSERT_TRUE(hold_index.has_value());
  ASSERT_TRUE(buy_index.has_value());
  ASSERT_TRUE(sell_index.has_value());
  EXPECT_EQ(ACTIVE_ACTIONS[*hold_index], action::HOLD);
  EXPECT_EQ(ACTIVE_ACTIONS[*buy_index], action::BUY);
  EXPECT_EQ(ACTIVE_ACTIONS[*sell_index], action::SELL);
}

TEST(LogicalUtilsTest, ValidatesAndClampsConfidence) {
  EXPECT_TRUE(is_valid_confidence(0.0));
  EXPECT_TRUE(is_valid_confidence(0.5));
  EXPECT_TRUE(is_valid_confidence(1.0));
  EXPECT_FALSE(is_valid_confidence(-0.01));
  EXPECT_FALSE(is_valid_confidence(1.01));
  EXPECT_FALSE(is_valid_confidence(std::numeric_limits<double>::quiet_NaN()));
  EXPECT_FALSE(is_valid_confidence(std::numeric_limits<double>::infinity()));
  EXPECT_FALSE(is_valid_confidence(-std::numeric_limits<double>::infinity()));

  EXPECT_NO_THROW(validate_confidence(0.0, "threshold"));
  EXPECT_NO_THROW(validate_confidence(1.0, "threshold"));
  EXPECT_THROW(validate_confidence(-0.1, "threshold"), std::invalid_argument);
  EXPECT_THROW(validate_confidence(1.1, "threshold"), std::invalid_argument);
  EXPECT_THROW(
      validate_confidence(
          std::numeric_limits<double>::quiet_NaN(), "threshold"),
      std::invalid_argument);
  EXPECT_THROW(
      validate_confidence(std::numeric_limits<double>::infinity(), "threshold"),
      std::invalid_argument);

  EXPECT_DOUBLE_EQ(clamp_confidence(0.75), 0.75);
  EXPECT_DOUBLE_EQ(clamp_confidence(-0.5), 0.0);
  EXPECT_DOUBLE_EQ(clamp_confidence(1.5), 1.0);
  EXPECT_DOUBLE_EQ(
      clamp_confidence(std::numeric_limits<double>::quiet_NaN()), 0.0);
  EXPECT_DOUBLE_EQ(
      clamp_confidence(std::numeric_limits<double>::infinity()), 0.0);
  EXPECT_DOUBLE_EQ(
      clamp_confidence(-std::numeric_limits<double>::infinity()), 0.0);
}

} // namespace
} // namespace howling::logical
