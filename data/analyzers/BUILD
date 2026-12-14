load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//visibility:public"])

cc_library(
    name = "atr",
    srcs = ["atr.cc"],
    hdrs = ["atr.h"],
    deps = [
        "//containers:circular_buffer",
        "//containers:vector",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_utils",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//data:wilder_rma",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "atr_test",
    srcs = ["atr_test.cc"],
    deps = [
        ":atr",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "bollinger",
    srcs = ["bollinger.cc"],
    hdrs = ["bollinger.h"],
    deps = [
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_utils",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "bollinger_test",
    size = "small",
    srcs = ["bollinger_test.cc"],
    deps = [
        ":bollinger",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "cmf",
    srcs = ["cmf.cc"],
    hdrs = ["cmf.h"],
    deps = [
        "//containers:vector",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_utils",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "cmf_test",
    srcs = ["cmf_test.cc"],
    deps = [
        ":cmf",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "ema_ribbon",
    srcs = ["ema_ribbon.cc"],
    hdrs = ["ema_ribbon.h"],
    deps = [
        "//containers:vector",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_utils",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "ema_ribbon_test",
    srcs = ["ema_ribbon_test.cc"],
    deps = [
        ":ema_ribbon",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "gap_momentum",
    srcs = ["gap_momentum.cc"],
    hdrs = ["gap_momentum.h"],
    deps = [
        "//containers:circular_buffer",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_utils",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//time:conversion",
        "//time:market_time",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "gap_momentum_test",
    srcs = ["gap_momentum_test.cc"],
    deps = [
        ":gap_momentum",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//time:conversion",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "howling",
    srcs = ["howling.cc"],
    hdrs = ["howling.h"],
    deps = [
        ":bollinger",
        ":macd",
        ":market_hours",
        ":profit",
        "//containers:circular_buffer",
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "howling_test",
    size = "small",
    srcs = ["howling_test.cc"],
    deps = [
        ":bollinger",
        ":howling",
        ":macd",
        "//data:aggregate",
        "//data:analyzer",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "market_hours",
    srcs = ["market_hours.cc"],
    hdrs = ["market_hours.h"],
    deps = [
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@abseil-cpp//absl/flags:flag",
    ],
)

cc_test(
    name = "market_hours_test",
    size = "small",
    srcs = ["market_hours_test.cc"],
    deps = [
        ":market_hours",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:reflection",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "macd",
    srcs = ["macd.cc"],
    hdrs = ["macd.h"],
    deps = [
        "//containers:vector",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_utils",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@abseil-cpp//absl/flags:flag",
    ],
)

cc_test(
    name = "macd_test",
    size = "small",
    srcs = ["macd_test.cc"],
    deps = [
        ":macd",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:reflection",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "noop",
    hdrs = ["noop.h"],
    deps = [
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_library(
    name = "pivot_points",
    srcs = ["pivot_points.cc"],
    hdrs = ["pivot_points.h"],
    deps = [
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_utils",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "pivot_points_test",
    srcs = ["pivot_points_test.cc"],
    deps = [
        ":pivot_points",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//time:conversion",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "profit",
    srcs = ["profit.cc"],
    hdrs = ["profit.h"],
    deps = [
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:pricing",
        "//trading:trading_state",
        "@abseil-cpp//absl/flags:flag",
    ],
)

cc_test(
    name = "profit_test",
    size = "small",
    srcs = ["profit_test.cc"],
    deps = [
        ":profit",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:reflection",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "rsi",
    srcs = ["rsi.cc"],
    hdrs = ["rsi.h"],
    deps = [
        "//containers:vector",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_utils",
        "//data:stock_cc_proto",
        "//data:wilder_rma",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "rsi_test",
    srcs = ["rsi_test.cc"],
    deps = [
        ":rsi",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "vwap",
    srcs = ["vwap.cc"],
    hdrs = ["vwap.h"],
    deps = [
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_utils",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//time:conversion",
        "//time:market_time",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "vwap_test",
    srcs = ["vwap_test.cc"],
    deps = [
        ":vwap",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//time:conversion",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "zig_zag",
    srcs = ["zig_zag.cc"],
    hdrs = ["zig_zag.h"],
    deps = [
        "//containers:vector",
        "//data:analyzer",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)
