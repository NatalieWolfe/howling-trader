load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "mock_simulation_service_stub",
    testonly = True,
    hdrs = ["mock_simulation_service_stub.h"],
    deps = [
        "//services/proto:simulation_service_cc_grpc",
        "//services/proto:simulation_service_cc_proto",
        "@googletest//:gtest",
        "@grpc//:grpc++",
    ],
)

cc_library(
    name = "service",
    srcs = ["service.cc"],
    hdrs = ["service.h"],
    visibility = ["//services/simulation:__subpackages__"],
    deps = [
        ":simulate_handler",
        "//services/mcp:dispatcher",
        "//services/proto:simulation_service_cc_grpc",
    ],
)

cc_test(
    name = "service_test",
    size = "small",
    srcs = ["service_test.cc"],
    deps = [
        ":mock_simulation_service_stub",
        ":service",
        "//data:analyzer_cc_proto",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services/mcp:dispatcher",
        "//services/proto:simulation_service_cc_proto",
        "//strings:json",
        "@googletest//:gtest_main",
        "@grpc//:grpc++",
        "@jsoncpp",
        "@protobuf//:timestamp_cc_proto",
    ],
)

cc_library(
    name = "simulate_handler",
    srcs = ["simulate_handler.cc"],
    hdrs = ["simulate_handler.h"],
    deps = [
        "//services/mcp:tool_handler",
        "//services/proto:simulation_service_cc_grpc",
        "//services/proto:simulation_service_cc_jsonrpc",
        "//services/proto:simulation_service_cc_jsonrpc_schema",
        "//services/proto:simulation_service_cc_proto",
        "@abseil-cpp//absl/status",
        "@grpc//:grpc++",
        "@jsoncpp",
    ],
)

cc_test(
    name = "simulate_handler_test",
    size = "small",
    srcs = ["simulate_handler_test.cc"],
    deps = [
        ":mock_simulation_service_stub",
        ":simulate_handler",
        "//data:analyzer_cc_proto",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services/mcp:tool_handler",
        "//services/proto:simulation_service_cc_proto",
        "//strings:json",
        "@googletest//:gtest_main",
        "@grpc//:grpc++",
        "@jsoncpp",
        "@protobuf",
        "@protobuf//:timestamp_cc_proto",
    ],
)
