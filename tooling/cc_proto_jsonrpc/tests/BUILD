load("@protobuf//bazel:cc_proto_library.bzl", "cc_proto_library")
load("@protobuf//bazel:proto_library.bzl", "proto_library")
load("@rules_cc//cc:defs.bzl", "cc_test")
load("//tooling/cc_proto_jsonrpc:defs.bzl", "cc_proto_jsonrpc")

proto_library(
    name = "common_proto",
    srcs = ["common.proto"],
)

cc_proto_library(
    name = "common_cc_proto",
    deps = [":common_proto"],
)

cc_proto_jsonrpc(
    name = "common_cc_jsonrpc",
    testonly = True,
    srcs = [":common_proto"],
    deps = [":common_cc_proto"],
)

proto_library(
    name = "service_proto",
    srcs = ["service.proto"],
    deps = [
        ":common_proto",
        "@protobuf//:timestamp_proto",
    ],
)

cc_proto_library(
    name = "service_cc_proto",
    deps = [":service_proto"],
)

cc_proto_jsonrpc(
    name = "service_cc_jsonrpc",
    testonly = True,
    srcs = [":service_proto"],
    deps = [":service_cc_proto"],
)

cc_test(
    name = "cc_proto_jsonrpc_test",
    size = "small",
    srcs = ["cc_proto_jsonrpc_test.cc"],
    deps = [
        ":common_cc_jsonrpc",
        ":common_cc_jsonrpc_schema",
        ":common_cc_proto",
        ":service_cc_jsonrpc",
        ":service_cc_jsonrpc_schema",
        ":service_cc_proto",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
        "@protobuf//:timestamp_cc_proto",
    ],
)
