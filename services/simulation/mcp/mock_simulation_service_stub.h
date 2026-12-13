#pragma once

#include "grpcpp/client_context.h"
#include "grpcpp/completion_queue.h"
#include "grpcpp/support/async_unary_call.h"
#include "grpcpp/support/status.h"
#include "services/proto/simulation_service.grpc.pb.h"
#include "services/proto/simulation_service.pb.h"
#include "gmock/gmock.h"

namespace howling::simulation_mcp {

/**
 * @brief GMock implementation of `howling::SimulationService::StubInterface`.
 */
class mock_simulation_service_stub : public SimulationService::StubInterface {
public:
  MOCK_METHOD(
      grpc::Status,
      Simulate,
      (grpc::ClientContext * context,
       const SimulateRequest& request,
       SimulateResponse* response),
      (override));

private:
  grpc::ClientAsyncResponseReaderInterface<SimulateResponse>* AsyncSimulateRaw(
      grpc::ClientContext* context,
      const SimulateRequest& request,
      grpc::CompletionQueue* cq) override {
    return nullptr;
  }

  grpc::ClientAsyncResponseReaderInterface<SimulateResponse>*
  PrepareAsyncSimulateRaw(
      grpc::ClientContext* context,
      const SimulateRequest& request,
      grpc::CompletionQueue* cq) override {
    return nullptr;
  }
};

} // namespace howling::simulation_mcp
