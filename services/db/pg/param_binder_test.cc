#include "services/db/pg/param_binder.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "services/db/pg/types.h"
#include "gtest/gtest.h"

namespace howling::pg {
namespace {

using ::std::chrono::microseconds;
using ::std::chrono::system_clock;

template <typename T>
concept is_bindable_param =
    requires(param_binder& binder, T value) { binder.bind(value); };

TEST(ParamBinderTest, BindsBinaryParamsAndNullOptionals) {
  param_binder binder;
  binder.reserve(5);
  binder.bind(static_cast<int32_t>(42));
  binder.bind(std::optional<int64_t>{std::nullopt});
  binder.bind(std::optional<double>{3.5});
  binder.bind(std::string_view{"AAPL"});
  binder.bind(true);

  ASSERT_EQ(binder.count(), 5);
  EXPECT_EQ(binder.types()[0], INT4_OID);
  EXPECT_EQ(binder.lengths()[0], 4);
  EXPECT_EQ(binder.formats()[0], BINARY_FORMAT);
  EXPECT_EQ(
      decode_int32(binder.values()[0], binder.lengths()[0], INT4_OID), 42);

  EXPECT_EQ(binder.types()[1], INT8_OID);
  EXPECT_EQ(binder.values()[1], nullptr);
  EXPECT_EQ(binder.lengths()[1], 0);
  EXPECT_EQ(binder.formats()[1], BINARY_FORMAT);

  EXPECT_EQ(binder.types()[2], FLOAT8_OID);
  EXPECT_EQ(binder.lengths()[2], 8);
  EXPECT_DOUBLE_EQ(
      decode_double(binder.values()[2], binder.lengths()[2], FLOAT8_OID), 3.5);

  EXPECT_EQ(binder.types()[3], TEXT_OID);
  EXPECT_EQ(binder.lengths()[3], 4);
  EXPECT_EQ(
      decode_string_view(binder.values()[3], binder.lengths()[3], TEXT_OID),
      "AAPL");

  EXPECT_EQ(binder.types()[4], BOOL_OID);
  EXPECT_EQ(binder.lengths()[4], 1);
  EXPECT_TRUE(decode_bool(binder.values()[4], binder.lengths()[4], BOOL_OID));

  binder.clear();
  EXPECT_EQ(binder.count(), 0);
  EXPECT_EQ(binder.types(), nullptr);
  EXPECT_EQ(binder.values(), nullptr);
  EXPECT_EQ(binder.lengths(), nullptr);
  EXPECT_EQ(binder.formats(), nullptr);
}

TEST(ParamBinderTest, BindsStringBytesTimestampAndCStringAsText) {
  static_assert(!is_bindable_param<int*>);
  static_assert(!is_bindable_param<const void*>);
  static_assert(is_bindable_param<const char*>);
  static_assert(is_bindable_param<bool>);

  param_binder binder;
  std::string owned_text = "MSFT";
  bytes raw_payload{std::string{"\x01\x00\x02", 3}};
  system_clock::time_point timestamp{PG_EPOCH + microseconds{987654321LL}};

  binder.bind(owned_text);
  binder.bind(raw_payload);
  binder.bind(timestamp);
  // Regression test: string literals must bind as TEXT, not decay to bool.
  binder.bind("NVDA");
  binder.bind(static_cast<int64_t>(-9999999999LL));

  ASSERT_EQ(binder.count(), 5);

  EXPECT_EQ(binder.types()[0], TEXT_OID);
  EXPECT_EQ(binder.lengths()[0], 4);
  EXPECT_EQ(
      decode_string_view(binder.values()[0], binder.lengths()[0], TEXT_OID),
      "MSFT");

  EXPECT_EQ(binder.types()[1], BYTEA_OID);
  EXPECT_EQ(binder.lengths()[1], 3);
  EXPECT_EQ(
      decode_string_view(binder.values()[1], binder.lengths()[1], BYTEA_OID),
      std::string_view("\x01\x00\x02", 3));

  EXPECT_EQ(binder.types()[2], TIMESTAMP_OID);
  EXPECT_EQ(binder.lengths()[2], 8);
  EXPECT_EQ(
      decode_timestamp(binder.values()[2], binder.lengths()[2], TIMESTAMP_OID),
      timestamp);

  EXPECT_EQ(binder.types()[3], TEXT_OID);
  EXPECT_EQ(binder.lengths()[3], 4);
  EXPECT_EQ(
      decode_string_view(binder.values()[3], binder.lengths()[3], TEXT_OID),
      "NVDA");

  EXPECT_EQ(binder.types()[4], INT8_OID);
  EXPECT_EQ(binder.lengths()[4], 8);
  EXPECT_EQ(
      decode_int64(binder.values()[4], binder.lengths()[4], INT8_OID),
      -9999999999LL);

  const char* null_string = nullptr;
  EXPECT_THROW(binder.bind(null_string), std::invalid_argument);
}

TEST(ParamBinderTest, PreservesBoundBuffersAcrossMove) {
  param_binder source;
  std::string long_text(128, 'x');
  source.bind(static_cast<int32_t>(7));
  source.bind(std::string_view{"short"});
  source.bind(long_text);
  source.bind(std::optional<std::string>{std::nullopt});

  param_binder moved_constructed{std::move(source)};
  ASSERT_EQ(moved_constructed.count(), 4);
  EXPECT_EQ(
      decode_int32(
          moved_constructed.values()[0],
          moved_constructed.lengths()[0],
          INT4_OID),
      7);
  EXPECT_EQ(
      decode_string_view(
          moved_constructed.values()[1],
          moved_constructed.lengths()[1],
          TEXT_OID),
      "short");
  EXPECT_EQ(
      decode_string_view(
          moved_constructed.values()[2],
          moved_constructed.lengths()[2],
          TEXT_OID),
      long_text);
  EXPECT_EQ(moved_constructed.values()[3], nullptr);

  param_binder move_assigned;
  move_assigned = std::move(moved_constructed);
  ASSERT_EQ(move_assigned.count(), 4);
  EXPECT_EQ(
      decode_int32(
          move_assigned.values()[0], move_assigned.lengths()[0], INT4_OID),
      7);
  EXPECT_EQ(
      decode_string_view(
          move_assigned.values()[1], move_assigned.lengths()[1], TEXT_OID),
      "short");
  EXPECT_EQ(
      decode_string_view(
          move_assigned.values()[2], move_assigned.lengths()[2], TEXT_OID),
      long_text);
  EXPECT_EQ(move_assigned.values()[3], nullptr);
}

} // namespace
} // namespace howling::pg
