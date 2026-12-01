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

cc_library(
    name = "validation",
    srcs = ["validation.cc"],
    hdrs = ["validation.h"],
    deps = [
        ":timestamp",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "@jsoncpp",
    ],
)

cc_test(
    name = "validation_test",
    srcs = ["validation_test.cc"],
    deps = [
        ":validation",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "candles_handler",
    srcs = ["candles_handler.cc"],
    hdrs = ["candles_handler.h"],
    deps = [
        ":timestamp",
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "candles_handler_test",
    srcs = ["candles_handler_test.cc"],
    deps = [
        ":candles_handler",
        ":validation",
        "//data:stock_cc_proto",
        "//services/db/reader:mock_reader_db",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "market_data_handler",
    srcs = ["market_data_handler.cc"],
    hdrs = ["market_data_handler.h"],
    deps = [
        ":timestamp",
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "market_data_handler_test",
    srcs = ["market_data_handler_test.cc"],
    deps = [
        ":market_data_handler",
        ":validation",
        "//data:stock_cc_proto",
        "//services/db/reader:mock_reader_db",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "trades_handler",
    srcs = ["trades_handler.cc"],
    hdrs = ["trades_handler.h"],
    deps = [
        ":timestamp",
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "trades_handler_test",
    srcs = ["trades_handler_test.cc"],
    deps = [
        ":trades_handler",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services/db/reader:mock_reader_db",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "trading_summary_handler",
    srcs = ["trading_summary_handler.cc"],
    hdrs = ["trading_summary_handler.h"],
    deps = [
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "trading_summary_handler_test",
    srcs = ["trading_summary_handler_test.cc"],
    deps = [
        ":trading_summary_handler",
        "//data:stock_cc_proto",
        "//services/db/reader:mock_reader_db",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "symbols_resource_handler",
    srcs = ["symbols_resource_handler.cc"],
    hdrs = ["symbols_resource_handler.h"],
    deps = [
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:resource_handler",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "symbols_resource_handler_test",
    srcs = ["symbols_resource_handler_test.cc"],
    deps = [
        ":symbols_resource_handler",
        "//services/db/reader:mock_reader_db",
        "//services/db/reader:reader_db",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "actions_resource_handler",
    srcs = ["actions_resource_handler.cc"],
    hdrs = ["actions_resource_handler.h"],
    deps = [
        "//services/db/reader:reader_db",
        "//services/mcp:resource_handler",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "actions_resource_handler_test",
    srcs = ["actions_resource_handler_test.cc"],
    deps = [
        ":actions_resource_handler",
        "//services/db/reader:mock_reader_db",
        "//services/db/reader:reader_db",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "schema_resource_handler",
    srcs = ["schema_resource_handler.cc"],
    hdrs = ["schema_resource_handler.h"],
    deps = [
        "//services/db/reader:reader_db",
        "//services/mcp:resource_handler",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "schema_resource_handler_test",
    srcs = ["schema_resource_handler_test.cc"],
    deps = [
        ":schema_resource_handler",
        "//services/db/reader:mock_reader_db",
        "//services/db/reader:reader_db",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)
