load("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library", "cc_test")
load("@rules_shell//shell:sh_test.bzl", "sh_test")
load("//infrastructure:containers.bzl", "package_binary")

exports_files(
    ["run_postgres_database_test.sh"],
    visibility = ["//services/db:__subpackages__"],
)

cc_library(
    name = "database_test_interface",
    testonly = True,
    hdrs = ["database_test_interface.h"],
    deps = [
        ":environment",
        "//data:candle_cc_proto",
        "//data:market_cc_proto",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services:database",
        "//services:mock_security",
        "//services/db/schema:market_hours",
        "@googletest//:gtest",
        "@protobuf//:duration_cc_proto",
        "@protobuf//:timestamp_cc_proto",
    ],
)

cc_library(
    name = "environment",
    srcs = ["environment.cc"],
    hdrs = ["environment.h"],
    visibility = ["//visibility:public"],
    deps = ["@abseil-cpp//absl/flags:flag"],
)

cc_library(
    name = "postgres_database",
    srcs = ["postgres_database.cc"],
    hdrs = ["postgres_database.h"],
    visibility = ["//services/db:__subpackages__"],
    deps = [
        ":environment",
        "//data:candle_cc_proto",
        "//data:market_cc_proto",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services:database",
        "//services:security",
        "//services/db/pg:connection",
        "//services/db/pg:connection_options",
        "//services/db/pg:query",
        "//services/db/pg:types",
        "//services/db/schema",
        "//services/db/schema:auth_token",
        "//services/db/schema:market_hours",
        "//time:conversion",
        "@abseil-cpp//absl/log",
        "@postgres//:libpq",
    ],
)

cc_binary(
    name = "postgres_database_test_bin",
    testonly = True,
    srcs = ["postgres_database_test.cc"],
    deps = [
        ":database_test_interface",
        ":environment",
        ":postgres_database",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services:mock_security",
        "//services/db/pg:connection_options",
        "//time:conversion",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/random",
        "@googletest//:gtest",
        "@postgres//:libpq",
        "@protobuf//:duration_cc_proto",
        "@protobuf//:timestamp_cc_proto",
    ],
)

sh_test(
    name = "postgres_database_test",
    srcs = ["run_postgres_database_test.sh"],
    args = ["$(location :postgres_database_test_bin)"],
    data = [":postgres_database_test_bin"],
    tags = [
        "local",
        "no-remote",
        "requires-network",
    ],
)

cc_binary(
    name = "candlestick_query_test_bin",
    testonly = True,
    srcs = ["candlestick_query_test.cc"],
    deps = [
        ":environment",
        ":postgres_database",
        "//data:candle_cc_proto",
        "//data:market_cc_proto",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//environment:runfiles",
        "//files",
        "//services:mock_security",
        "//services/db/pg:connection",
        "//services/db/pg:connection_options",
        "//services/db/pg:query",
        "//strings:json",
        "//time:conversion",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/flags:parse",
        "@abseil-cpp//absl/strings",
        "@googletest//:gtest",
        "@jsoncpp",
        "@protobuf//:duration_cc_proto",
        "@protobuf//:timestamp_cc_proto",
    ],
)

sh_test(
    name = "candlestick_query_test",
    srcs = ["run_postgres_database_test.sh"],
    args = ["$(location :candlestick_query_test_bin)"],
    data = [
        ":candlestick_query_test_bin",
        "//grafana:dashboards",
    ],
    tags = [
        "local",
        "no-remote",
        "requires-network",
    ],
)

cc_library(
    name = "register",
    srcs = ["register.cc"],
    hdrs = ["register.h"],
    visibility = ["//visibility:public"],
    deps = [
        ":environment",
        ":postgres_database",
        ":sqlite_database",
        "//services:database",
        "//services:security",
        "//services/db/pg:connection_options",
        "//services/registry:register_service",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
    ],
)

cc_binary(
    name = "schema_upgrade",
    srcs = ["schema_upgrade.cc"],
    visibility = ["//visibility:public"],
    deps = [
        ":register",
        "//environment:init",
        "//services:database",
        "//services/registry",
        "//services/security:register",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
    ],
)

cc_library(
    name = "sqlite_database",
    srcs = ["sqlite_database.cc"],
    hdrs = ["sqlite_database.h"],
    deps = [
        ":environment",
        "//data:candle_cc_proto",
        "//data:market_cc_proto",
        "//data:stock_cc_proto",
        "//services:database",
        "//services:security",
        "//services/db/schema",
        "//services/db/schema:auth_token",
        "//services/db/schema:market_hours",
        "//strings:format",
        "//strings:parse",
        "//time:conversion",
        "@abseil-cpp//absl/flags:flag",
        "@abseil-cpp//absl/log",
        "@abseil-cpp//absl/strings",
        "@sqlite3",
    ],
)

cc_test(
    name = "sqlite_database_test",
    srcs = ["sqlite_database_test.cc"],
    deps = [
        ":database_test_interface",
        ":environment",
        ":sqlite_database",
        "//data:candle_cc_proto",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services:mock_security",
        "//time:conversion",
        "@abseil-cpp//absl/random",
        "@googletest//:gtest_main",
        "@protobuf//:duration_cc_proto",
        "@protobuf//:timestamp_cc_proto",
        "@sqlite3",
    ],
)

package_binary(
    name = "schema_upgrade_image",
    binary = ":schema_upgrade",
    image_name = "howling-schema-upgrade",
    visibility = ["//infrastructure:visibility"],
)
