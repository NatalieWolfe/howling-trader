load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "dispatcher",
    srcs = ["dispatcher.cc"],
    hdrs = ["dispatcher.h"],
    visibility = [
        "//services/reader_mcp:__subpackages__",
        "//services/simulation:__subpackages__",
    ],
    deps = [
        ":resource_handler",
        ":tool_handler",
        ":validation",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "dispatcher_test",
    size = "small",
    srcs = ["dispatcher_test.cc"],
    deps = [
        ":dispatcher",
        ":mock_resource_handler",
        ":mock_tool_handler",
        ":tool_handler",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "http_server",
    srcs = ["http_server.cc"],
    hdrs = ["http_server.h"],
    visibility = [
        "//services/reader_mcp:__subpackages__",
        "//services/simulation:__subpackages__",
    ],
    deps = [
        ":dispatcher",
        "//strings:format",
        "//strings:json",
        "//strings:trim",
        "@abseil-cpp//absl/log",
        "@boost.asio",
        "@boost.beast",
        "@boost.url",
        "@jsoncpp",
    ],
)

cc_test(
    name = "http_server_test",
    size = "small",
    srcs = ["http_server_test.cc"],
    deps = [
        ":dispatcher",
        ":http_server",
        ":resource_handler",
        ":tool_handler",
        "//strings:json",
        "@boost.asio",
        "@boost.beast",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "mock_resource_handler",
    testonly = True,
    hdrs = ["mock_resource_handler.h"],
    deps = [
        ":resource_handler",
        "@googletest//:gtest",
    ],
)

cc_library(
    name = "mock_tool_handler",
    testonly = True,
    hdrs = ["mock_tool_handler.h"],
    deps = [
        ":tool_handler",
        "@googletest//:gtest",
        "@jsoncpp",
    ],
)

cc_library(
    name = "resource_handler",
    hdrs = ["resource_handler.h"],
    visibility = ["//services/reader_mcp:__subpackages__"],
)

cc_library(
    name = "tool_handler",
    srcs = ["tool_handler.cc"],
    hdrs = ["tool_handler.h"],
    visibility = [
        "//services/reader_mcp:__subpackages__",
        "//services/simulation:__subpackages__",
    ],
    deps = ["@jsoncpp"],
)

cc_test(
    name = "tool_handler_test",
    size = "small",
    srcs = ["tool_handler_test.cc"],
    deps = [
        ":tool_handler",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "validation",
    srcs = ["validation.cc"],
    hdrs = ["validation.h"],
    deps = ["@jsoncpp"],
)

cc_test(
    name = "validation_test",
    size = "small",
    srcs = ["validation_test.cc"],
    deps = [
        ":validation",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)
