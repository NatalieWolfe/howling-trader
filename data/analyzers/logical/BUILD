load("@rules_cc//cc:defs.bzl", "cc_library")

cc_library(
    name = "fake_analyzer",
    testonly = True,
    hdrs = ["fake_analyzer.h"],
    deps = [
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_library(
    name = "load_logical_analyzer",
    srcs = ["load_logical_analyzer.cc"],
    hdrs = ["load_logical_analyzer.h"],
    visibility = ["//data:__pkg__"],
    deps = [
        "//data:analyzer",
        "//data:analyzer_cc_proto",
    ],
)

cc_library(
    name = "logical_utils",
    srcs = ["logical_utils.cc"],
    hdrs = ["logical_utils.h"],
    deps = [
        "//data:analyzer",
        "//data:trade_cc_proto",
        "@protobuf",
    ],
)

cc_library(
    name = "signal_cache",
    srcs = ["signal_cache.cc"],
    hdrs = ["signal_cache.h"],
    deps = [
        "//data:analyzer",
        "//data:stock_cc_proto",
    ],
)
