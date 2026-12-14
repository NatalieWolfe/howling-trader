load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")

exports_files(
    ["defs.bzl"],
    visibility = ["//visibility:public"],
)

cc_library(
    name = "code_generator",
    srcs = ["code_generator.cc"],
    hdrs = ["code_generator.h"],
    deps = [
        ":schema_builder",
        "//strings:json",
        "@jsoncpp",
        "@protobuf",
        "@protobuf//src/google/protobuf/compiler:code_generator",
    ],
)

cc_test(
    name = "code_generator_test",
    size = "small",
    srcs = ["code_generator_test.cc"],
    deps = [
        ":code_generator",
        "@abseil-cpp//absl/strings",
        "@googletest//:gtest_main",
        "@protobuf",
        "@protobuf//src/google/protobuf/compiler:code_generator",
        "@protobuf//src/google/protobuf/compiler:importer",
    ],
)

cc_binary(
    name = "protoc_gen_jsonrpc",
    srcs = ["protoc_gen_jsonrpc.cc"],
    deps = [
        ":code_generator",
        "@protobuf//src/google/protobuf/compiler:plugin",
    ],
)

cc_library(
    name = "schema_builder",
    srcs = ["schema_builder.cc"],
    hdrs = ["schema_builder.h"],
    deps = [
        "//strings:trim",
        "@jsoncpp",
        "@protobuf",
    ],
)

cc_test(
    name = "schema_builder_test",
    size = "small",
    srcs = ["schema_builder_test.cc"],
    deps = [
        ":schema_builder",
        "@abseil-cpp//absl/strings",
        "@googletest//:gtest_main",
        "@jsoncpp",
        "@protobuf",
        "@protobuf//:duration_cc_proto",
        "@protobuf//:timestamp_cc_proto",
        "@protobuf//src/google/protobuf/compiler:importer",
    ],
)
