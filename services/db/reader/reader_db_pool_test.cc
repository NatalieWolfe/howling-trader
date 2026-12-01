#include "services/db/reader/reader_db.h"

#include <memory>
#include <stdexcept>

#include "services/db/reader/mock_reader_db.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

using ::testing::Return;

TEST(ReaderDbPoolTest, AcquiresResetsAndReusesHealthyConnections) {
  int created_count = 0;
  int reset_count = 0;
  reader_db_pool pool(
      [&]() -> std::unique_ptr<reader_db> {
        ++created_count;
        auto mock = std::make_unique<mock_reader_db>();
        ON_CALL(*mock, is_healthy()).WillByDefault(Return(true));
        ON_CALL(*mock, reset()).WillByDefault([&]() { ++reset_count; });
        return mock;
      },
      reader_db_pool::options{.min_size = 0, .max_size = 2});

  {
    reader_db_pool::scoped_resource conn = pool.acquire();
    ASSERT_TRUE(static_cast<bool>(conn));
    EXPECT_TRUE(conn->is_healthy());
  }
  EXPECT_EQ(created_count, 1);
  EXPECT_EQ(reset_count, 1);

  {
    reader_db_pool::scoped_resource conn = pool.acquire();
    ASSERT_TRUE(static_cast<bool>(conn));
  }
  EXPECT_EQ(created_count, 1);
  EXPECT_EQ(reset_count, 2);
}

TEST(ReaderDbPoolTest, DiscardsUnhealthyConnectionsOnRelease) {
  int created_count = 0;
  bool first_healthy = true;
  reader_db_pool pool(
      [&]() -> std::unique_ptr<reader_db> {
        int instance_id = ++created_count;
        auto mock = std::make_unique<mock_reader_db>();
        ON_CALL(*mock, is_healthy()).WillByDefault([&, instance_id]() {
          return instance_id == 1 ? first_healthy : true;
        });
        return mock;
      },
      reader_db_pool::options{.min_size = 0, .max_size = 1});

  {
    reader_db_pool::scoped_resource conn = pool.acquire();
    ASSERT_TRUE(static_cast<bool>(conn));
    // Simulate connection breaking before return to pool.
    first_healthy = false;
  }
  EXPECT_EQ(created_count, 1);
  EXPECT_EQ(pool.pool().available(), 0u);
  EXPECT_EQ(pool.pool().size(), 0u);

  {
    reader_db_pool::scoped_resource conn = pool.acquire();
    ASSERT_TRUE(static_cast<bool>(conn));
    EXPECT_TRUE(conn->is_healthy());
  }
  EXPECT_EQ(created_count, 2);
  EXPECT_EQ(pool.pool().available(), 1u);
}

TEST(ReaderDbPoolTest, DiscardsConnectionsWhoseResetThrows) {
  int created_count = 0;
  reader_db_pool pool(
      [&]() -> std::unique_ptr<reader_db> {
        int instance_id = ++created_count;
        auto mock = std::make_unique<mock_reader_db>();
        ON_CALL(*mock, is_healthy()).WillByDefault(Return(true));
        ON_CALL(*mock, reset()).WillByDefault([instance_id]() {
          if (instance_id == 1) {
            throw std::runtime_error("ROLLBACK failed on poisoned connection.");
          }
        });
        return mock;
      },
      reader_db_pool::options{.min_size = 0, .max_size = 1});

  {
    reader_db_pool::scoped_resource conn = pool.acquire();
    ASSERT_TRUE(static_cast<bool>(conn));
  }
  EXPECT_EQ(created_count, 1);
  EXPECT_EQ(pool.pool().available(), 0u);
  EXPECT_EQ(pool.pool().size(), 0u);

  {
    reader_db_pool::scoped_resource conn = pool.acquire();
    ASSERT_TRUE(static_cast<bool>(conn));
  }
  EXPECT_EQ(created_count, 2);
  EXPECT_EQ(pool.pool().available(), 1u);
}

} // namespace
} // namespace howling
