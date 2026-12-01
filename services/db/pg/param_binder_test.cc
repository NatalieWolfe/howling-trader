#include "services/db/pg/param_binder.h"

#include <chrono>
#include <cstddef>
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

std::string_view bound_view(const param_binder& binder, int index) {
  return std::string_view{
      binder.values()[index],
      static_cast<std::size_t>(binder.lengths()[index])};
}

TEST(ParamBinderTest, BindsBinaryParamsAndNullOptionals) {
  param_binder binder;
  binder.reserve(7);
  binder.bind(static_cast<int32_t>(42));
  binder.bind(std::optional<int64_t>{std::nullopt});
  binder.bind(std::optional<double>{3.5});
  binder.bind(std::string_view{"AAPL"});
  binder.bind(true);
  binder.bind(nullptr);
  binder.bind(std::nullopt);

  ASSERT_EQ(binder.count(), 7);
  EXPECT_EQ(binder.types()[0], type_id_for<int32_t>());
  EXPECT_EQ(binder.lengths()[0], 4);
  EXPECT_EQ(binder.formats()[0], BINARY_FORMAT);
  EXPECT_EQ(decode_int32(bound_view(binder, 0), binder.types()[0]), 42);

  EXPECT_EQ(binder.types()[1], type_id_for<int64_t>());
  EXPECT_EQ(binder.values()[1], nullptr);
  EXPECT_EQ(binder.lengths()[1], 0);
  EXPECT_EQ(binder.formats()[1], BINARY_FORMAT);

  EXPECT_EQ(binder.types()[2], type_id_for<double>());
  EXPECT_EQ(binder.lengths()[2], 8);
  EXPECT_DOUBLE_EQ(
      decode_double(bound_view(binder, 2), binder.types()[2]), 3.5);

  EXPECT_EQ(binder.types()[3], type_id_for<std::string_view>());
  EXPECT_EQ(binder.lengths()[3], 4);
  EXPECT_EQ(
      decode_string_view(bound_view(binder, 3), binder.types()[3]), "AAPL");

  EXPECT_EQ(binder.types()[4], type_id_for<bool>());
  EXPECT_EQ(binder.lengths()[4], 1);
  EXPECT_TRUE(decode_bool(bound_view(binder, 4), binder.types()[4]));

  EXPECT_EQ(binder.types()[5], 0U);
  EXPECT_EQ(binder.values()[5], nullptr);
  EXPECT_EQ(binder.lengths()[5], 0);
  EXPECT_EQ(binder.formats()[5], BINARY_FORMAT);

  EXPECT_EQ(binder.types()[6], 0U);
  EXPECT_EQ(binder.values()[6], nullptr);
  EXPECT_EQ(binder.lengths()[6], 0);
  EXPECT_EQ(binder.formats()[6], BINARY_FORMAT);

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
  static_assert(is_bindable_param<std::nullptr_t>);
  static_assert(is_bindable_param<std::nullopt_t>);

  param_binder binder;
  std::string owned_text = "MSFT";
  bytes raw_payload{std::string{"\x01\x00\x02", 3}};
  system_clock::time_point timestamp{EPOCH + microseconds{987654321LL}};

  binder.bind(owned_text);
  binder.bind(raw_payload);
  binder.bind(timestamp);
  // Regression test: string literals must bind as TEXT, not decay to bool.
  binder.bind("NVDA");
  binder.bind(static_cast<int64_t>(-9999999999LL));

  ASSERT_EQ(binder.count(), 5);

  EXPECT_EQ(binder.types()[0], type_id_for<std::string_view>());
  EXPECT_EQ(binder.lengths()[0], 4);
  EXPECT_EQ(
      decode_string_view(bound_view(binder, 0), binder.types()[0]), "MSFT");

  EXPECT_EQ(binder.types()[1], type_id_for<bytes>());
  EXPECT_EQ(binder.lengths()[1], 3);
  EXPECT_EQ(
      decode_string_view(bound_view(binder, 1), binder.types()[1]),
      std::string_view("\x01\x00\x02", 3));

  EXPECT_EQ(binder.types()[2], type_id_for<system_clock::time_point>());
  EXPECT_EQ(binder.lengths()[2], 8);
  EXPECT_EQ(
      decode_timestamp(bound_view(binder, 2), binder.types()[2]), timestamp);

  EXPECT_EQ(binder.types()[3], type_id_for<std::string_view>());
  EXPECT_EQ(binder.lengths()[3], 4);
  EXPECT_EQ(
      decode_string_view(bound_view(binder, 3), binder.types()[3]), "NVDA");

  EXPECT_EQ(binder.types()[4], type_id_for<int64_t>());
  EXPECT_EQ(binder.lengths()[4], 8);
  EXPECT_EQ(
      decode_int64(bound_view(binder, 4), binder.types()[4]), -9999999999LL);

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
          bound_view(moved_constructed, 0), moved_constructed.types()[0]),
      7);
  EXPECT_EQ(
      decode_string_view(
          bound_view(moved_constructed, 1), moved_constructed.types()[1]),
      "short");
  EXPECT_EQ(
      decode_string_view(
          bound_view(moved_constructed, 2), moved_constructed.types()[2]),
      long_text);
  EXPECT_EQ(moved_constructed.values()[3], nullptr);

  param_binder move_assigned;
  move_assigned = std::move(moved_constructed);
  ASSERT_EQ(move_assigned.count(), 4);
  EXPECT_EQ(
      decode_int32(bound_view(move_assigned, 0), move_assigned.types()[0]), 7);
  EXPECT_EQ(
      decode_string_view(
          bound_view(move_assigned, 1), move_assigned.types()[1]),
      "short");
  EXPECT_EQ(
      decode_string_view(
          bound_view(move_assigned, 2), move_assigned.types()[2]),
      long_text);
  EXPECT_EQ(move_assigned.values()[3], nullptr);
}

} // namespace
} // namespace howling::pg
