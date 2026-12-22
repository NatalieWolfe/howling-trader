#include "services/simulation/service.h"

#include <chrono>
#include <generator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <variant>

#include "data/analyzer.pb.h"
#include "data/candle.pb.h"
#include "data/market.pb.h"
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

using ::testing::_;
using ::testing::HasSubstr;
using ::testing::NiceMock;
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

TEST_F(SimulationServiceTest, RejectsInvalidAnalyzerOptions) {
  {
    SimulateRequest req = make_valid_request();
    req.clear_analyzer();

    grpc::ServerContext context;
    SimulateResponse response;
    const grpc::Status status = _service.Simulate(&context, &req, &response);
    EXPECT_EQ(status.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
  }

  {
    SimulateRequest req = make_valid_request();
    req.mutable_analyzer()->mutable_atr()->set_candle_period(Analyzer::ONE);
    req.mutable_analyzer()->mutable_atr()->set_high_volatility_ratio(
        std::numeric_limits<double>::quiet_NaN());

    grpc::ServerContext context;
    SimulateResponse response;
    const grpc::Status status = _service.Simulate(&context, &req, &response);
    EXPECT_EQ(status.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
  }

  {
    SimulateRequest req = make_valid_request();
    req.mutable_analyzer()->mutable_market_hours()->set_open_hour(16.0f);
    req.mutable_analyzer()->mutable_market_hours()->set_close_hour(14.0f);

    grpc::ServerContext context;
    SimulateResponse response;
    const grpc::Status status = _service.Simulate(&context, &req, &response);
    EXPECT_EQ(status.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
  }

  {
    SimulateRequest req = make_valid_request();
    req.mutable_analyzer()->mutable_rsi()->set_candle_period(Analyzer::FIVE);
    req.mutable_analyzer()->mutable_rsi()->set_oversold_threshold(80.0);

    grpc::ServerContext context;
    SimulateResponse response;
    const grpc::Status status = _service.Simulate(&context, &req, &response);
    EXPECT_EQ(status.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
  }
}

TEST_F(SimulationServiceTest, MapsInvalidArgumentExceptionInSimulate) {
  database_pool throwing_pool{[]() -> std::unique_ptr<database> {
    auto db = std::make_unique<NiceMock<mock_database>>();
    EXPECT_CALL(*db, replay(_, _, _))
        .WillOnce(
            [](stock::Symbol,
               std::chrono::system_clock::time_point,
               std::chrono::system_clock::time_point)
                -> std::generator<std::variant<Candle, Market>> {
              throw std::invalid_argument("invalid simulation window");
            });
    return db;
  }};
  simulation_service service{throwing_pool};

  SimulateRequest req = make_valid_request();
  grpc::ServerContext context;
  SimulateResponse response;
  const grpc::Status status = service.Simulate(&context, &req, &response);

  EXPECT_EQ(status.error_code(), grpc::StatusCode::INVALID_ARGUMENT);
  EXPECT_THAT(status.error_message(), HasSubstr("invalid simulation window"));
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
