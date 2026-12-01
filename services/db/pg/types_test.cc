#include "services/db/pg/types.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling::pg {
namespace {

using ::std::chrono::microseconds;
using ::std::chrono::system_clock;
using ::testing::HasSubstr;
using ::testing::ThrowsMessage;

constexpr unsigned int BOOL_OID = 16;
constexpr unsigned int BYTEA_OID = 17;
constexpr unsigned int NAME_OID = 19;
constexpr unsigned int INT8_OID = 20;
constexpr unsigned int INT4_OID = 23;
constexpr unsigned int TEXT_OID = 25;
constexpr unsigned int FLOAT8_OID = 701;
constexpr unsigned int VARCHAR_OID = 1043;
constexpr unsigned int TIMESTAMP_OID = 1114;
constexpr unsigned int TIMESTAMPTZ_OID = 1184;
constexpr unsigned int NUMERIC_OID = 1700;

TEST(PgTypesTest, MapsCppTypesToExpectedOids) {
  EXPECT_EQ(type_id_for<bool>(), BOOL_OID);
  EXPECT_EQ(type_id_for<bytes>(), BYTEA_OID);
  EXPECT_EQ(type_id_for<int32_t>(), INT4_OID);
  EXPECT_EQ(type_id_for<int64_t>(), INT8_OID);
  EXPECT_EQ(type_id_for<std::string_view>(), TEXT_OID);
  EXPECT_EQ(type_id_for<std::string>(), TEXT_OID);
  EXPECT_EQ(type_id_for<double>(), FLOAT8_OID);
  EXPECT_EQ(type_id_for<system_clock::time_point>(), TIMESTAMP_OID);

  EXPECT_EQ(type_id_for<const std::optional<int64_t>&>(), INT8_OID);
  EXPECT_EQ(type_id_for<std::optional<double>>(), FLOAT8_OID);
}

TEST(PgTypesTest, RoundTripsBinaryScalars) {
  std::string encoded_int32 = encode_int32(-123456789);
  EXPECT_EQ(decode_int32(encoded_int32, INT4_OID), -123456789);

  std::string encoded_int64 = encode_int64(9876543210123LL);
  EXPECT_EQ(decode_int64(encoded_int64, INT8_OID), 9876543210123LL);

  std::string encoded_double = encode_double(123.456789);
  EXPECT_DOUBLE_EQ(decode_double(encoded_double, FLOAT8_OID), 123.456789);

  std::string encoded_true = encode_bool(true);
  std::string encoded_false = encode_bool(false);
  EXPECT_TRUE(decode_bool(encoded_true, BOOL_OID));
  EXPECT_FALSE(decode_bool(encoded_false, BOOL_OID));

  system_clock::time_point timestamp{EPOCH + microseconds{1234567890LL}};
  std::string encoded_timestamp = encode_timestamp(timestamp);
  EXPECT_EQ(decode_timestamp(encoded_timestamp, TIMESTAMP_OID), timestamp);
  EXPECT_EQ(decode_timestamp(encoded_timestamp, TIMESTAMPTZ_OID), timestamp);
}

TEST(PgTypesTest, DecodesTextAndByteaOids) {
  std::string payload = "NVDA";
  EXPECT_EQ(decode_string_view(payload, TEXT_OID), std::string_view{"NVDA"});
  EXPECT_EQ(decode_string_view(payload, VARCHAR_OID), std::string_view{"NVDA"});
  EXPECT_EQ(decode_string_view(payload, NAME_OID), std::string_view{"NVDA"});
  EXPECT_EQ(decode_string_view(payload, BYTEA_OID), std::string_view{"NVDA"});
  EXPECT_EQ(decode_string_view("", TEXT_OID), std::string_view{""});
}

TEST(PgTypesTest, RejectsNumericAndMismatchedOids) {
  std::string eight_bytes(8, '\0');
  std::string four_bytes(4, '\0');
  std::string one_byte(1, '\1');

  // NUMERIC (OID 1700) must fail loudly instead of silently corrupting double.
  EXPECT_THAT(
      [&]() { (void)decode_double(eight_bytes, NUMERIC_OID, /*col=*/3); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 3 type mismatch for double")));

  // NUMERIC (OID 1700) must fail loudly when read as int64_t (e.g. uncast SUM).
  EXPECT_THAT(
      [&]() { (void)decode_int64(eight_bytes, NUMERIC_OID, /*col=*/5); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 5 type mismatch for int64_t")));

  EXPECT_THAT(
      [&]() { (void)decode_int32(four_bytes, INT8_OID, /*col=*/1); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 1 type mismatch for int32_t")));

  EXPECT_THAT(
      [&]() { (void)decode_bool(one_byte, INT4_OID, /*col=*/2); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 2 type mismatch for bool")));

  EXPECT_THAT(
      [&]() { (void)decode_timestamp(eight_bytes, INT8_OID, /*col=*/0); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 0 type mismatch for time_point")));

  EXPECT_THAT(
      [&]() { (void)decode_string_view(eight_bytes, NUMERIC_OID, /*col=*/4); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 4 type mismatch for string_view")));
}

TEST(PgTypesTest, RejectsMismatchedBinaryLengths) {
  std::string eight_bytes(8, '\0');
  std::string four_bytes(4, '\0');
  std::string two_bytes(2, '\0');

  EXPECT_THAT(
      [&]() { (void)decode_double(four_bytes, FLOAT8_OID, /*col=*/1); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 1 length mismatch for double")));

  EXPECT_THAT(
      [&]() { (void)decode_int32(eight_bytes, INT4_OID, /*col=*/2); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 2 length mismatch for int32_t")));

  EXPECT_THAT(
      [&]() { (void)decode_int64(four_bytes, INT8_OID, /*col=*/3); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 3 length mismatch for int64_t")));

  EXPECT_THAT(
      [&]() { (void)decode_bool(two_bytes, BOOL_OID, /*col=*/0); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 0 length mismatch for bool")));

  EXPECT_THAT(
      [&]() { (void)decode_timestamp(four_bytes, TIMESTAMP_OID, /*col=*/4); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 4 length mismatch for time_point")));
}

TEST(PgTypesTest, RejectsNullDataPointers) {
  std::string_view null_view{};

  EXPECT_THAT(
      [&]() { (void)decode_int32(null_view, INT4_OID, /*col=*/0); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 0 has null data pointer for int32_t")));

  EXPECT_THAT(
      [&]() { (void)decode_int64(null_view, INT8_OID, /*col=*/1); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 1 has null data pointer for int64_t")));

  EXPECT_THAT(
      [&]() { (void)decode_double(null_view, FLOAT8_OID, /*col=*/2); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 2 has null data pointer for double")));

  EXPECT_THAT(
      [&]() { (void)decode_bool(null_view, BOOL_OID, /*col=*/3); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 3 has null data pointer for bool")));

  EXPECT_THAT(
      [&]() { (void)decode_timestamp(null_view, TIMESTAMP_OID, /*col=*/4); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 4 has null data pointer for time_point")));

  EXPECT_THAT(
      [&]() { (void)decode_string_view(null_view, TEXT_OID, /*col=*/5); },
      ThrowsMessage<std::runtime_error>(
          HasSubstr("column 5 has null data pointer for string_view")));
}

} // namespace
} // namespace howling::pg
