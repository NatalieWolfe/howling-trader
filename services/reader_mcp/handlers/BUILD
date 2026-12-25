load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

package(default_visibility = ["//services/reader_mcp:__subpackages__"])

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
    name = "get_candles_handler",
    srcs = ["get_candles_handler.cc"],
    hdrs = ["get_candles_handler.h"],
    deps = [
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:format",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "get_candles_handler_test",
    srcs = ["get_candles_handler_test.cc"],
    deps = [
        ":get_candles_handler",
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
    name = "get_market_data_handler",
    srcs = ["get_market_data_handler.cc"],
    hdrs = ["get_market_data_handler.h"],
    deps = [
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:format",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "get_market_data_handler_test",
    srcs = ["get_market_data_handler_test.cc"],
    deps = [
        ":get_market_data_handler",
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
    name = "get_market_hours_handler",
    srcs = ["get_market_hours_handler.cc"],
    hdrs = ["get_market_hours_handler.h"],
    deps = [
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:format",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "get_market_hours_handler_test",
    srcs = ["get_market_hours_handler_test.cc"],
    deps = [
        ":get_market_hours_handler",
        ":validation",
        "//services/db/reader:mock_reader_db",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@googletest//:gtest_main",
        "@jsoncpp",
    ],
)

cc_library(
    name = "get_trades_handler",
    srcs = ["get_trades_handler.cc"],
    hdrs = ["get_trades_handler.h"],
    deps = [
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:format",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "get_trades_handler_test",
    srcs = ["get_trades_handler_test.cc"],
    deps = [
        ":get_trades_handler",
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
    name = "get_trading_summary_handler",
    srcs = ["get_trading_summary_handler.cc"],
    hdrs = ["get_trading_summary_handler.h"],
    deps = [
        ":validation",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:json",
        "@jsoncpp",
    ],
)

cc_test(
    name = "get_trading_summary_handler_test",
    srcs = ["get_trading_summary_handler_test.cc"],
    deps = [
        ":get_trading_summary_handler",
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
    name = "validation",
    srcs = ["validation.cc"],
    hdrs = ["validation.h"],
    deps = [
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services/db/reader:reader_db",
        "//services/mcp:tool_handler",
        "//strings:format",
        "//strings:parse",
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
