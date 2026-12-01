load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//services/reader_mcp:__subpackages__"])

cc_library(
    name = "timestamp",
    srcs = ["timestamp.cc"],
    hdrs = ["timestamp.h"],
    deps = [
        "//services/mcp:tool_handler",
        "@abseil-cpp//absl/time",
    ],
)

cc_test(
    name = "timestamp_test",
    srcs = ["timestamp_test.cc"],
    deps = [
        ":timestamp",
        "//services/mcp:tool_handler",
        "@googletest//:gtest_main",
    ],
)
