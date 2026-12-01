load("@rules_cc//cc:defs.bzl", "cc_library", "cc_test")

cc_library(
    name = "mock_reader_db",
    testonly = True,
    hdrs = ["mock_reader_db.h"],
    deps = [
        ":reader_db",
        "@googletest//:gtest",
    ],
)

cc_library(
    name = "reader_db",
    hdrs = ["reader_db.h"],
    deps = [
        "//containers:resource_pool",
        "//data:stock_cc_proto",
        "//data:trade_cc_proto",
        "//services:service_base",
    ],
)

cc_test(
    name = "reader_db_pool_test",
    size = "small",
    srcs = ["reader_db_pool_test.cc"],
    deps = [
        ":mock_reader_db",
        ":reader_db",
        "@googletest//:gtest_main",
    ],
)
