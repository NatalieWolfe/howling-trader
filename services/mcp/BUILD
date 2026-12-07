load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "resource_handler",
    hdrs = ["resource_handler.h"],
)

cc_library(
    name = "tool_handler",
    srcs = ["tool_handler.cc"],
    hdrs = ["tool_handler.h"],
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
