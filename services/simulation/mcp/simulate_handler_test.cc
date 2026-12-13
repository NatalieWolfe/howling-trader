#include "services/simulation/mcp/simulate_handler.h"

#include <chrono>
#include <stdexcept>

#include "services/mcp/tool_handler.h"
#include "services/simulation/mcp/mock_simulation_service_stub.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "json/value.h"

namespace howling::simulation_mcp {
namespace {

using ::testing::StrictMock;

class SimulateHandlerTest : public ::testing::Test {
protected:
  StrictMock<mock_simulation_service_stub> _stub;
};

TEST_F(SimulateHandlerTest, RejectsNegativeRpcTimeout) {
  EXPECT_THROW(
      (void)simulate_handler(
          _stub,
          simulate_handler_options{
              .rpc_timeout = std::chrono::milliseconds{-1}}),
      std::invalid_argument);
}

TEST_F(SimulateHandlerTest, ExposesMetadataAndAnnotations) {
  simulate_handler handler(_stub);

  EXPECT_EQ(handler.name(), "simulate");
  EXPECT_FALSE(handler.description().empty());

  const mcp::tool_annotations annotations = handler.annotations();
  EXPECT_EQ(annotations.read_only_hint, true);
  EXPECT_EQ(annotations.destructive_hint, false);
  EXPECT_EQ(annotations.idempotent_hint, true);
  EXPECT_EQ(annotations.open_world_hint, false);
}

TEST_F(SimulateHandlerTest, UnimplementedMethodsThrowLogicError) {
  simulate_handler handler(_stub);

  EXPECT_THROW((void)handler.input_schema(), std::logic_error);
  EXPECT_THROW(
      (void)handler.call(Json::Value(Json::objectValue)), std::logic_error);
}

} // namespace
} // namespace howling::simulation_mcp
