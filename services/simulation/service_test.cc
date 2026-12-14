#include "services/simulation/service.h"

#include <limits>
#include <memory>

#include "data/analyzer.pb.h"
#include "data/stock.pb.h"
#include "grpcpp/server_context.h"
#include "grpcpp/support/status.h"
#include "services/database.h"
#include "services/mock_database.h"
#include "services/proto/simulation_service.pb.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace howling {
namespace {

using ::testing::StrictMock;

SimulateRequest make_valid_request() {
  SimulateRequest req;
  req.set_symbol(stock::NVDA);
  req.mutable_analyzer()->mutable_howling();
  req.mutable_start_at()->set_seconds(1'700'000'000);
  req.mutable_end_at()->set_seconds(1'700'003'600);
  req.set_initial_balance(10'000.0);
  return req;
}

class SimulationServiceTest : public ::testing::Test {
protected:
  database_pool _db_pool{[]() -> std::unique_ptr<database> {
    return std::make_unique<StrictMock<mock_database>>();
  }};
  simulation_service _service{_db_pool};
};

TEST_F(SimulationServiceTest, RejectsZigZagAnalyzer) {
  SimulateRequest req = make_valid_request();
  req.mutable_analyzer()->mutable_zig_zag()->set_threshold(0.05);

  grpc::ServerContext context;
  SimulateResponse response;
  const grpc::Status status = _service.Simulate(&context, &req, &response);

  EXPECT_EQ(status.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
}

TEST_F(SimulationServiceTest, RejectsNonFiniteInitialBalance) {
  for (const double bad_balance : {
           std::numeric_limits<double>::quiet_NaN(),
           std::numeric_limits<double>::infinity(),
           -std::numeric_limits<double>::infinity(),
       }) {
    SimulateRequest req = make_valid_request();
    req.set_initial_balance(bad_balance);

    grpc::ServerContext context;
    SimulateResponse response;
    const grpc::Status status = _service.Simulate(&context, &req, &response);

    EXPECT_EQ(status.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
  }
}

} // namespace
} // namespace howling
