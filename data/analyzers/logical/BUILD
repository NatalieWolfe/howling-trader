load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "common",
    srcs = ["common.cc"],
    hdrs = ["common.h"],
    deps = [
        "//data:analyzer",
    ],
)

cc_test(
    name = "common_test",
    size = "small",
    srcs = ["common_test.cc"],
    deps = [
        ":common",
        "//data:analyzer",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "condition",
    srcs = ["condition.cc"],
    hdrs = ["condition.h"],
    deps = [
        ":common",
        ":logical_utils",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "condition_test",
    size = "small",
    srcs = ["condition_test.cc"],
    deps = [
        ":condition",
        ":fake_analyzer",
        ":load_logical_analyzer",
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "conditional",
    srcs = ["conditional.cc"],
    hdrs = ["conditional.h"],
    deps = [
        ":condition",
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "conditional_test",
    size = "small",
    srcs = ["conditional_test.cc"],
    deps = [
        ":condition",
        ":conditional",
        ":fake_analyzer",
        ":load_logical_analyzer",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_test(
    name = "composite_strategy_test",
    size = "small",
    srcs = ["composite_strategy_test.cc"],
    data = ["//data:history"],
    deps = [
        "//data:aggregate",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:candle_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//data:utilities",
        "//environment:runfiles",
        "//time:conversion",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "consensus",
    srcs = ["consensus.cc"],
    hdrs = ["consensus.h"],
    deps = [
        ":common",
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "consensus_test",
    size = "small",
    srcs = ["consensus_test.cc"],
    deps = [
        ":consensus",
        ":fake_analyzer",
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
    name = "filter",
    srcs = ["filter.cc"],
    hdrs = ["filter.h"],
    deps = [
        ":common",
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "filter_test",
    size = "small",
    srcs = ["filter_test.cc"],
    deps = [
        ":fake_analyzer",
        ":filter",
        ":load_logical_analyzer",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "gate",
    srcs = ["gate.cc"],
    hdrs = ["gate.h"],
    deps = [
        ":common",
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "gate_test",
    size = "small",
    srcs = ["gate_test.cc"],
    deps = [
        ":fake_analyzer",
        ":gate",
        ":load_logical_analyzer",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "load_logical_analyzer",
    srcs = ["load_logical_analyzer.cc"],
    hdrs = ["load_logical_analyzer.h"],
    visibility = ["//data:__pkg__"],
    deps = [
        ":condition",
        ":conditional",
        ":consensus",
        ":filter",
        ":gate",
        ":logical_utils",
        ":priority",
        ":scope",
        ":signal_reference",
        ":weighted_vote",
        ":window",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:trade_cc_proto",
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
    name = "priority",
    srcs = ["priority.cc"],
    hdrs = ["priority.h"],
    deps = [
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "priority_test",
    size = "small",
    srcs = ["priority_test.cc"],
    deps = [
        ":fake_analyzer",
        ":priority",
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
    name = "scope",
    srcs = ["scope.cc"],
    hdrs = ["scope.h"],
    deps = [
        ":signal_cache",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "scope_test",
    size = "small",
    srcs = ["scope_test.cc"],
    deps = [
        ":fake_analyzer",
        ":load_logical_analyzer",
        ":scope",
        ":signal_cache",
        ":signal_reference",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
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

cc_library(
    name = "signal_reference",
    srcs = ["signal_reference.cc"],
    hdrs = ["signal_reference.h"],
    deps = [
        ":signal_cache",
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "signal_reference_test",
    size = "small",
    srcs = ["signal_reference_test.cc"],
    deps = [
        ":fake_analyzer",
        ":load_logical_analyzer",
        ":signal_cache",
        ":signal_reference",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)

cc_library(
    name = "weighted_vote",
    srcs = ["weighted_vote.cc"],
    hdrs = ["weighted_vote.h"],
    deps = [
        ":common",
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "weighted_vote_test",
    size = "small",
    srcs = ["weighted_vote_test.cc"],
    deps = [
        ":fake_analyzer",
        ":load_logical_analyzer",
        ":weighted_vote",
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
    name = "window",
    srcs = ["window.cc"],
    hdrs = ["window.h"],
    deps = [
        ":common",
        "//containers:circular_buffer",
        "//data:analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
    ],
)

cc_test(
    name = "window_test",
    size = "small",
    srcs = ["window_test.cc"],
    deps = [
        ":fake_analyzer",
        ":load_logical_analyzer",
        ":window",
        "//data:analyzer",
        "//data:analyzer_cc_proto",
        "//data:load_analyzer",
        "//data:stock_cc_proto",
        "//trading:trading_state",
        "@googletest//:gtest_main",
    ],
)
