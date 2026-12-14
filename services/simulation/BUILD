load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")
load("//infrastructure:containers.bzl", "package_binary")

cc_binary(
    name = "server",
    srcs = ["server.cc"],
    deps = [
        ":simulation_server",
        "//environment:init",
        "//services:database",
        "//services:security",
        "//services/db:environment",
        "//services/db:register",
        "//services/registry",
        "//services/security:register",
        "//signaling:cancellation",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
    ],
)

package_binary(
    name = "server_image",
    binary = ":server",
    image_name = "howling-simulation-service",
    visibility = ["//infrastructure:visibility"],
)

cc_library(
    name = "service",
    srcs = ["service.cc"],
    hdrs = ["service.h"],
    deps = [
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_validator",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:market_cc_proto",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services:database",
        "//services/proto:simulation_service_cc_grpc",
        "//services/proto:simulation_service_cc_proto",
        "//time:conversion",
        "//trading:executor",
        "//trading:metrics",
        "//trading:trading_state",
        "@grpc//:grpc++",
    ],
)

cc_test(
    name = "service_test",
    size = "small",
    srcs = ["service_test.cc"],
    deps = [
        ":service",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:market_cc_proto",
        "//data:stock_cc_proto",
        "//services:database",
        "//services:mock_database",
        "//services/proto:simulation_service_cc_proto",
        "@googletest//:gtest_main",
        "@grpc//:grpc++",
    ],
)

cc_library(
    name = "simulation_server",
    srcs = ["simulation_server.cc"],
    hdrs = ["simulation_server.h"],
    deps = [
        ":service",
        "//services:database",
        "//services:grpc_shutdown",
        "//services:security",
        "//services/mcp:http_server",
        "//services/proto:simulation_service_cc_grpc",
        "//services/security:certificate_bundle",
        "//services/simulation/mcp:service",
        "//signaling:cancellation",
        "@abseil-cpp//absl/log",
        "@boost.asio",
        "@grpc//:grpc++",
    ],
)

cc_test(
    name = "simulation_server_test",
    size = "small",
    srcs = ["simulation_server_test.cc"],
    deps = [
        ":simulation_server",
        "//data:candle_cc_proto",
        "//data:market_cc_proto",
        "//data:stock_cc_proto",
        "//net:test_tls_cert",
        "//services:database",
        "//services:mock_database",
        "//services:mock_security",
        "//services/security:certificate_bundle",
        "//signaling:cancellation",
        "//signaling:signal_handler",
        "//strings:json",
        "//time:conversion",
        "@boost.asio",
        "@boost.beast",
        "@googletest//:gtest_main",
        "@jsoncpp",
        "@protobuf//:timestamp_cc_proto",
    ],
)
